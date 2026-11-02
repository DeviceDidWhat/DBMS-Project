/* buftest.c: Objective 1 - page buffering with LRU / MRU replacement.

A paged file of BUF_FILE_PAGES pages is created. Every page holds its
own page number and a counter. A "query" asks for one page:
	read query : fix the page, check the page number, unfix it clean
	write query: fix the page, increment its counter, PF_MarkDirty(),
	             unfix it
For every pattern, strategy and write % we run BUF_NUM_QUERIES queries
on a cold buffer pool and record the PF statistics. LRU and MRU get the
same page sequence.

Access patterns:
	random     every page equally likely
	hotcold    BUF_HOT_ACCESS_PCT% of the queries go to the first
	           BUF_HOT_PAGES_PCT% of the pages
	sequential pages 0,1,2,...,N-1,0,1,... (repeated file scans)

Output:
	results/buffer_mix.csv       x = write %, for every pattern/strategy
	results/buffer_poolsize.csv  x = pool size, at BUF_SWEEP_WRITE_PCT
At the end all page counters are checked to make sure dirty pages
were written back. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "pf.h"
#include "config.h"
#include "util.h"

#define PAT_RANDOM	0
#define PAT_HOTCOLD	1
#define PAT_SEQUENTIAL	2

static char *patternNames[] = { "random", "hotcold", "sequential" };

/* parameters (from toydb.conf) */
static int numPages, numQueries, hotPagesPct, hotAccessPct;
static unsigned int seed;
static long *expected;		/* expected counter value of every page */

/* hash used to decide whether query i is a write */
static unsigned int mix32(unsigned int x)
{
	x ^= x >> 16;
	x *= 0x7feb352dU;
	x ^= x >> 15;
	x *= 0x846ca68bU;
	x ^= x >> 16;
	return(x);
}

static int patternFromName(char *s)
{
	int i;

	for (i = 0; i < 3; i++)
		if (strcmp(s, patternNames[i]) == 0)
			return(i);
	return(-1);
}

/* page asked for by query i */
static int nextPage(int pattern, int i)
{
	int hot;

	switch (pattern){
	case PAT_SEQUENTIAL:
		return(i % numPages);
	case PAT_HOTCOLD:
		hot = numPages * hotPagesPct / 100;
		if (hot < 1)
			hot = 1;
		if (hot >= numPages || UT_RandInt(100) < hotAccessPct)
			return(UT_RandInt(hot));
		return(hot + UT_RandInt(numPages - hot));
	default:
		return(UT_RandInt(numPages));
	}
}

/* create the test file: numPages pages, page p holds (p, 0) */
static void createTestFile(char *fname)
{
	int fd, i, pagenum;
	char *buf;

	UT_RemoveFile(fname);
	if (PF_CreateFile(fname) != PFE_OK){
		PF_PrintError(fname);
		exit(1);
	}
	if ((fd = PF_OpenFile(fname)) < 0){
		PF_PrintError(fname);
		exit(1);
	}
	for (i = 0; i < numPages; i++){
		if (PF_AllocPage(fd, &pagenum, &buf) != PFE_OK){
			PF_PrintError("alloc");
			exit(1);
		}
		((int *)buf)[0] = pagenum;
		((int *)buf)[1] = 0;
		PF_UnfixPage(fd, pagenum, TRUE);
	}
	PF_CloseFile(fd);
	expected = (long *)calloc(numPages, sizeof(long));
}

/* run one workload, return its statistics and elapsed time */
static void runWorkload(char *fname, int pattern, int strategy,
	int writePct, int poolSize, PFstats *st, double *secs)
{
	int fd, i, p;
	int *buf;
	double t0;

	if (PF_SetBufPoolSize(poolSize) != PFE_OK){
		PF_PrintError("pool size");
		exit(1);
	}
	if ((fd = PF_OpenFileStrategy(fname, strategy)) < 0){
		PF_PrintError(fname);
		exit(1);
	}

	/* same page sequence for LRU and MRU */
	UT_Seed(seed + 7919u * (unsigned int)(pattern + 1));

	t0 = UT_Now();
	for (i = 0; i < numQueries; i++){
		p = nextPage(pattern, i);
		if (PF_GetThisPage(fd, p, (char **)&buf) != PFE_OK){
			PF_PrintError("get page");
			exit(1);
		}
		if (buf[0] != p){
			fprintf(stderr, "page %d has wrong contents (%d)\n", p, buf[0]);
			exit(1);
		}
		if ((int)(mix32(seed ^ (unsigned int)i) % 100) < writePct){
			/* write query */
			buf[1]++;
			expected[p]++;
			if (PF_MarkDirty(fd, p) != PFE_OK){
				PF_PrintError("mark dirty");
				exit(1);
			}
		}
		if (PF_UnfixPage(fd, p, FALSE) != PFE_OK){
			PF_PrintError("unfix");
			exit(1);
		}
	}
	/* closing flushes the dirty pages, they count as physical writes */
	if (PF_CloseFile(fd) != PFE_OK){
		PF_PrintError("close");
		exit(1);
	}
	*secs = UT_Now() - t0;
	PF_GetStats(fd, st);
}

static void csvHeader(FILE *fp)
{
	fprintf(fp, "pattern,strategy,pool_size,write_pct,queries,"
		"logical_reads,logical_writes,physical_reads,physical_writes,"
		"physical_total,hits,misses,hit_ratio,time_ms\n");
}

static void csvRow(FILE *fp, int pattern, int strategy, int pool,
	int writePct, PFstats *st, double secs)
{
	double hr = (st->logicalReads > 0) ?
		(double)st->bufferHits / st->logicalReads : 0.0;

	fprintf(fp, "%s,%s,%d,%d,%d,%ld,%ld,%ld,%ld,%ld,%ld,%ld,%.4f,%.3f\n",
		patternNames[pattern], PF_StrategyName(strategy), pool, writePct,
		numQueries, st->logicalReads, st->logicalWrites,
		st->physicalReads, st->physicalWrites,
		st->physicalReads + st->physicalWrites,
		st->bufferHits, st->bufferMisses, hr, secs * 1000.0);
}

/* read every page and compare its counter with what we wrote */
static int verifyFile(char *fname)
{
	int fd, p, bad = 0;
	int *buf;

	if ((fd = PF_OpenFile(fname)) < 0){
		PF_PrintError(fname);
		exit(1);
	}
	for (p = 0; p < numPages; p++){
		if (PF_GetThisPage(fd, p, (char **)&buf) != PFE_OK){
			PF_PrintError("verify");
			exit(1);
		}
		if (buf[0] != p || buf[1] != expected[p])
			bad++;
		PF_UnfixPage(fd, p, FALSE);
	}
	PF_CloseFile(fd);
	return(bad);
}

int main(int argc, char **argv)
{
	char fname[256], *workDir, *resDir;
	char patNames[8][32];
	int writePcts[CF_MAX_LIST], poolSizes[CF_MAX_LIST], patterns[8];
	int numWrite, numPools, numPat, defPool, sweepWrite;
	int ip, s, iw, pat, bad;
	PFstats st;
	double secs;
	FILE *fp;
	static int strategies[2] = { PF_LRU, PF_MRU };

	CF_Init(argc, argv);
	workDir = CF_GetString("WORK_DIR", "work");
	resDir = CF_GetString("RESULTS_DIR", "results");
	defPool = CF_GetInt("BUFFER_POOL_SIZE", 20);
	seed = (unsigned int)CF_GetInt("RANDOM_SEED", 1097);
	numPages = CF_GetInt("BUF_FILE_PAGES", 100);
	numQueries = CF_GetInt("BUF_NUM_QUERIES", 20000);
	hotPagesPct = CF_GetInt("BUF_HOT_PAGES_PCT", 20);
	hotAccessPct = CF_GetInt("BUF_HOT_ACCESS_PCT", 80);
	sweepWrite = CF_GetInt("BUF_SWEEP_WRITE_PCT", 30);

	if ((numWrite = CF_GetIntList("BUF_WRITE_PCTS", writePcts, CF_MAX_LIST)) == 0){
		for (numWrite = 0; numWrite <= 10; numWrite++)
			writePcts[numWrite] = numWrite * 10;
	}
	if ((numPools = CF_GetIntList("BUF_SWEEP_POOL_SIZES", poolSizes, CF_MAX_LIST)) == 0){
		poolSizes[0] = defPool;
		numPools = 1;
	}
	numPat = CF_GetStringList("BUF_PATTERNS", patNames, 8);
	if (numPat == 0){
		strcpy(patNames[0], "random");
		strcpy(patNames[1], "hotcold");
		strcpy(patNames[2], "sequential");
		numPat = 3;
	}
	for (ip = 0; ip < numPat; ip++)
		if ((patterns[ip] = patternFromName(patNames[ip])) < 0){
			fprintf(stderr, "unknown pattern %s\n", patNames[ip]);
			return(1);
		}

	PF_Init();
	UT_MakeDir(workDir);
	UT_Path(fname, workDir, "buftest.pf");

	printf("Objective 1: buffer manager (LRU vs MRU)\n");
	printf("file of %d pages, %d queries per run, buffer pool of %d pages\n\n",
		numPages, numQueries, defPool);
	createTestFile(fname);

	/* part 1: vary the read/write mixture */
	if ((fp = UT_OpenResult(resDir, "buffer_mix.csv")) == NULL)
		return(1);
	csvHeader(fp);
	for (ip = 0; ip < numPat; ip++){
		pat = patterns[ip];
		printf("pattern: %s\n", patternNames[pat]);
		printf("%-4s %6s %9s %9s %9s %9s %8s\n", "repl", "write%",
			"log.read", "log.write", "phys.read", "phys.wrt", "hit%");
		for (s = 0; s < 2; s++){
			for (iw = 0; iw < numWrite; iw++){
				runWorkload(fname, pat, strategies[s], writePcts[iw],
					defPool, &st, &secs);
				csvRow(fp, pat, strategies[s], defPool, writePcts[iw], &st, secs);
				printf("%-4s %6d %9ld %9ld %9ld %9ld %7.2f%%\n",
					PF_StrategyName(strategies[s]), writePcts[iw],
					st.logicalReads, st.logicalWrites,
					st.physicalReads, st.physicalWrites,
					100.0 * st.bufferHits / st.logicalReads);
			}
		}
		printf("\n");
	}
	fclose(fp);

	/* part 2: vary the size of the buffer pool */
	if ((fp = UT_OpenResult(resDir, "buffer_poolsize.csv")) == NULL)
		return(1);
	csvHeader(fp);
	printf("pool size sweep at %d%% writes (physical I/O = reads + writes)\n",
		sweepWrite);
	printf("%-11s %-4s", "pattern", "repl");
	for (iw = 0; iw < numPools; iw++)
		printf(" %7d", poolSizes[iw]);
	printf("\n");
	for (ip = 0; ip < numPat; ip++){
		pat = patterns[ip];
		for (s = 0; s < 2; s++){
			printf("%-11s %-4s", patternNames[pat], PF_StrategyName(strategies[s]));
			for (iw = 0; iw < numPools; iw++){
				runWorkload(fname, pat, strategies[s], sweepWrite,
					poolSizes[iw], &st, &secs);
				csvRow(fp, pat, strategies[s], poolSizes[iw], sweepWrite, &st, secs);
				printf(" %7ld", st.physicalReads + st.physicalWrites);
			}
			printf("\n");
		}
	}
	fclose(fp);

	PF_SetBufPoolSize(defPool);
	bad = verifyFile(fname);
	printf("\ncheck of page contents after all runs: %s (%d bad pages)\n",
		bad ? "FAILED" : "OK", bad);
	printf("results written to %s/buffer_mix.csv and %s/buffer_poolsize.csv\n",
		resDir, resDir);
	free(expected);
	return(bad ? 1 : 0);
}
