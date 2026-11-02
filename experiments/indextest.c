/* indextest.c: Objective 3 - building a B+ tree index on roll no.

Records are in slotted page files (splayer), index is an AM B+ tree
with 8 char keys, recId = packed (page,slot).

Method 1 "existing file": load data file, then scan it and insert
	every key with AM_InsertEntry.
Method 2 "incremental": insert each record and then its key, one by one.
Method 3 "bulk load": sort the data file on roll no. (new file), then
	build the tree with AM_BulkLoad* (ambulk.c). Sort timed separately.

For each method we measure time and PF stats of index and data file.
Then the same queries are run on every index (cold buffer):
	point: INDEX_POINT_QUERIES lookups, INDEX_MISSING_PCT % of them
	       for keys not in the table
	range: INDEX_RANGE_QUERIES "roll >= x" scans of INDEX_RANGE_SIZE
	       records
All answers are checked.

Output: results/index_build.csv, results/index_query.csv,
        results/index_results.md */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "pf.h"
#include "am.h"
#include "ambulk.h"
#include "sp.h"
#include "config.h"
#include "util.h"

#define NUM_METHODS	3
static char *methodNames[NUM_METHODS] = {
	"existing file + inserts", "incremental (empty file)", "bulk load (pre-sorted)"
};
static char *methodShort[NUM_METHODS] = { "existing", "incremental", "bulkload" };

/* cost of one phase */
typedef struct Cost {
	double ms;
	PFstats idx;		/* index file */
	PFstats data;		/* data file */
} Cost;

typedef struct MethodResult {
	char dataFile[256];	/* data file the index points into */
	Cost build;
	AMindexInfo info;
	Cost point, range;
	long pointRecs, rangeRecs;
	int verified;
} MethodResult;

static UTstudents st;
static char *sortedKeys;	/* all roll numbers, sorted (for checking) */
static int idxStrategy, scanStrategy;
static double fillFactor;

static void die(char *msg)
{
	fprintf(stderr, "%s\n", msg);
	if (AM_Errno == AME_PF || SPerrno == SPE_PF)
		PF_PrintError("PF");
	exit(1);
}

static void indexName(char *out, char *dataFile)
{
	snprintf(out, 300, "%.290s.0", dataFile);
}

static int cmpKey(const void *a, const void *b)
{
	return(memcmp(a, b, ROLL_LEN));
}

/* number of keys in sortedKeys that are < key (lower bound) */
static int lowerBound(char *key)
{
	int lo = 0, hi = st.n, mid;

	while (lo < hi){
		mid = (lo + hi) / 2;
		if (memcmp(sortedKeys + (size_t)mid * ROLL_LEN, key, ROLL_LEN) < 0)
			lo = mid + 1;
		else
			hi = mid;
	}
	return(lo);
}

/* number of keys equal to key */
static int keyCount(char *key)
{
	int i = lowerBound(key), n = 0;

	while (i + n < st.n &&
			memcmp(sortedKeys + (size_t)(i + n) * ROLL_LEN, key, ROLL_LEN) == 0)
		n++;
	return(n);
}

/* open an index and its data file, with fresh statistics */
static void openPair(char *dataFile, int dataStrategy, int *idxfd, int *datafd)
{
	char iname[300];

	indexName(iname, dataFile);
	if ((*idxfd = PF_OpenFileStrategy(iname, idxStrategy)) < 0)
		die("cannot open index");
	if ((*datafd = SP_OpenFile(dataFile, dataStrategy)) < 0)
		die("cannot open data file");
	/* don't count the pages SP_OpenFile reads for its free map */
	PF_ResetStats(*idxfd);
	PF_ResetStats(SP_GetPFfd(*datafd));
}

/* close both and collect their statistics */
static void closePair(int idxfd, int datafd, Cost *c, double t0)
{
	int pffd = SP_GetPFfd(datafd);

	if (PF_CloseFile(idxfd) != PFE_OK)
		die("close index");
	if (SP_CloseFile(datafd) != SPE_OK)
		die("close data file");
	c->ms = (UT_Now() - t0) * 1000.0;
	PF_GetStats(idxfd, &c->idx);
	PF_GetStats(pffd, &c->data);
}

/* fresh data file with all the records in input order (setup for
method 1, not measured) */
static void loadDataFile(char *dataFile)
{
	int fd, i;
	SPrid rid;

	UT_RemoveFile(dataFile);
	if (SP_CreateFile(dataFile) != SPE_OK || (fd = SP_OpenFile(dataFile, PF_LRU)) < 0)
		die("cannot create data file");
	for (i = 0; i < st.n; i++)
		if (SP_InsertRec(fd, st.recs[i], st.lens[i], &rid) != SPE_OK)
			die("data insert");
	SP_CloseFile(fd);
}

static void newIndex(char *dataFile)
{
	char iname[300];

	indexName(iname, dataFile);
	UT_RemoveFile(iname);
	if (AM_CreateIndex(dataFile, 0, 'c', ROLL_LEN) != AME_OK)
		die("AM_CreateIndex failed");
}

/* method 1: index an existing file in one operation */
static void buildFromExisting(MethodResult *m)
{
	int idxfd, datafd, len, err;
	char rec[SP_MAX_REC_LEN], roll[ROLL_LEN];
	SPrid rid;
	SPscan scan;
	double t0;

	newIndex(m->dataFile);
	openPair(m->dataFile, scanStrategy, &idxfd, &datafd);

	t0 = UT_Now();
	SP_OpenScan(datafd, &scan);
	while ((err = SP_ScanNext(&scan, rec, &len, &rid)) == SPE_OK){
		UT_GetRoll(rec, len, roll);
		if (AM_InsertEntry(idxfd, 'c', ROLL_LEN, roll, SP_RidToInt(rid)) != AME_OK)
			die("AM_InsertEntry failed");
	}
	SP_CloseScan(&scan);
	if (err != SPE_EOF)
		die("scan failed");
	closePair(idxfd, datafd, &m->build, t0);
}

/* method 2: empty file, insert record then index entry */
static void buildIncremental(MethodResult *m)
{
	int idxfd, datafd, i;
	char roll[ROLL_LEN];
	SPrid rid;
	double t0;

	UT_RemoveFile(m->dataFile);
	if (SP_CreateFile(m->dataFile) != SPE_OK)
		die("cannot create data file");
	newIndex(m->dataFile);
	openPair(m->dataFile, PF_LRU, &idxfd, &datafd);

	t0 = UT_Now();
	for (i = 0; i < st.n; i++){
		if (SP_InsertRec(datafd, st.recs[i], st.lens[i], &rid) != SPE_OK)
			die("data insert");
		UT_GetRoll(st.recs[i], st.lens[i], roll);
		if (AM_InsertEntry(idxfd, 'c', ROLL_LEN, roll, SP_RidToInt(rid)) != AME_OK)
			die("AM_InsertEntry failed");
	}
	closePair(idxfd, datafd, &m->build, t0);
}

/* in-memory sort entry */
typedef struct SortRec {
	char key[ROLL_LEN];
	int len;
	char *rec;
} SortRec;

static int cmpSortRec(const void *a, const void *b)
{
	const SortRec *x = (const SortRec *)a, *y = (const SortRec *)b;
	int c = memcmp(x->key, y->key, ROLL_LEN);

	if (c != 0)
		return(c);
	/* keep equal keys in their original order */
	return(x->rec < y->rec ? -1 : (x->rec > y->rec ? 1 : 0));
}

/* method 3, step 1: write a copy of srcFile sorted on roll number.
table is small (~1.7 MB) so it is sorted in memory */
static void sortDataFile(char *srcFile, char *dstFile, Cost *c)
{
	int srcfd, dstfd, len, n = 0, i;
	char rec[SP_MAX_REC_LEN];
	SortRec *arr;
	char *pool, *p;
	SPrid rid;
	SPscan scan;
	double t0;

	UT_RemoveFile(dstFile);
	if (SP_CreateFile(dstFile) != SPE_OK)
		die("cannot create sorted file");
	if ((srcfd = SP_OpenFile(srcFile, scanStrategy)) < 0 ||
			(dstfd = SP_OpenFile(dstFile, PF_LRU)) < 0)
		die("open for sort");
	PF_ResetStats(SP_GetPFfd(srcfd));
	PF_ResetStats(SP_GetPFfd(dstfd));

	/* room for all the record text */
	for (i = 0, len = 0; i < st.n; i++)
		len += st.lens[i];
	arr = (SortRec *)malloc(st.n * sizeof(SortRec));
	pool = p = (char *)malloc((size_t)len + SP_MAX_REC_LEN);

	t0 = UT_Now();
	SP_OpenScan(srcfd, &scan);
	while (SP_ScanNext(&scan, rec, &len, &rid) == SPE_OK && n < st.n){
		memcpy(p, rec, len);
		arr[n].rec = p;
		arr[n].len = len;
		UT_GetRoll(rec, len, arr[n].key);
		p += len;
		n++;
	}
	SP_CloseScan(&scan);
	qsort(arr, n, sizeof(SortRec), cmpSortRec);
	/* append, so the file really is in key order on disk */
	for (i = 0; i < n; i++)
		if (SP_AppendRec(dstfd, arr[i].rec, arr[i].len, &rid) != SPE_OK)
			die("sorted insert");

	{
		int s = SP_GetPFfd(srcfd), d = SP_GetPFfd(dstfd);
		SP_CloseFile(srcfd);
		SP_CloseFile(dstfd);
		c->ms = (UT_Now() - t0) * 1000.0;
		PF_GetStats(s, &c->data);	/* reading the old file */
		PF_GetStats(d, &c->idx);	/* writing the sorted file */
	}
	free(arr);
	free(pool);
}

/* method 3, step 2: bulk load from the sorted file */
static void buildBulk(MethodResult *m)
{
	int idxfd, datafd, len, err;
	char rec[SP_MAX_REC_LEN], roll[ROLL_LEN];
	SPrid rid;
	SPscan scan;
	double t0;

	newIndex(m->dataFile);
	openPair(m->dataFile, scanStrategy, &idxfd, &datafd);

	t0 = UT_Now();
	if (AM_BulkLoadBegin(idxfd, 'c', ROLL_LEN, fillFactor) != AME_OK)
		die("AM_BulkLoadBegin failed");
	SP_OpenScan(datafd, &scan);
	while ((err = SP_ScanNext(&scan, rec, &len, &rid)) == SPE_OK){
		UT_GetRoll(rec, len, roll);
		if (AM_BulkLoadAdd(roll, SP_RidToInt(rid)) != AME_OK){
			AM_PrintError("AM_BulkLoadAdd: ");
			exit(1);
		}
	}
	SP_CloseScan(&scan);
	if (err != SPE_EOF)
		die("scan failed");
	if (AM_BulkLoadEnd() != AME_OK)
		die("AM_BulkLoadEnd failed");
	closePair(idxfd, datafd, &m->build, t0);
}

static void describeIndex(MethodResult *m)
{
	char iname[300];
	int fd;

	indexName(iname, m->dataFile);
	if ((fd = PF_OpenFile(iname)) < 0)
		die("open index");
	if (AM_GetIndexInfo(fd, &m->info) != AME_OK)
		die("AM_GetIndexInfo failed");
	PF_CloseFile(fd);
}

/* fetch the record with packed id r and copy its roll number */
static int fetchRoll(int datafd, int r, char *roll)
{
	SPrid rid;
	char rec[SP_MAX_REC_LEN];
	int len;

	rid.pagenum = SP_IntToPage(r);
	rid.slot = SP_IntToSlot(r);
	if (SP_GetRec(datafd, rid, rec, &len) != SPE_OK)
		return(-1);
	return(UT_GetRoll(rec, len, roll));
}

/* run the query workload on one index; returns FALSE on a wrong answer */
static int runQueries(MethodResult *m, char *pointKeys, int numPoint,
	char *rangeKeys, int numRange, int rangeSize)
{
	int idxfd, datafd, q, sd, r, got, want, ok = TRUE;
	char roll[ROLL_LEN], prev[ROLL_LEN];
	char *key;
	double t0;
	PFstats a, b;

	openPair(m->dataFile, PF_LRU, &idxfd, &datafd);

	/* point queries */
	t0 = UT_Now();
	for (q = 0; q < numPoint; q++){
		key = pointKeys + (size_t)q * ROLL_LEN;
		sd = AM_OpenIndexScan(idxfd, 'c', ROLL_LEN, EQUAL, key);
		if (sd < 0)
			die("AM_OpenIndexScan failed");
		got = 0;
		while ((r = AM_FindNextEntry(sd)) >= 0){
			if (fetchRoll(datafd, r, roll) != 0 || memcmp(roll, key, ROLL_LEN) != 0)
				ok = FALSE;
			got++;
		}
		AM_CloseIndexScan(sd);
		if (got != keyCount(key))
			ok = FALSE;
		m->pointRecs += got;
	}
	m->point.ms = (UT_Now() - t0) * 1000.0;
	PF_GetStats(idxfd, &m->point.idx);
	PF_GetStats(SP_GetPFfd(datafd), &m->point.data);

	/* range queries: roll >= key, first rangeSize records */
	t0 = UT_Now();
	for (q = 0; q < numRange; q++){
		key = rangeKeys + (size_t)q * ROLL_LEN;
		sd = AM_OpenIndexScan(idxfd, 'c', ROLL_LEN, GREATER_THAN_EQUAL, key);
		if (sd < 0)
			die("AM_OpenIndexScan failed");
		memcpy(prev, key, ROLL_LEN);
		got = 0;
		while (got < rangeSize && (r = AM_FindNextEntry(sd)) >= 0){
			if (fetchRoll(datafd, r, roll) != 0 || memcmp(roll, prev, ROLL_LEN) < 0)
				ok = FALSE;
			memcpy(prev, roll, ROLL_LEN);
			got++;
		}
		AM_CloseIndexScan(sd);
		want = st.n - lowerBound(key);
		if (want > rangeSize)
			want = rangeSize;
		if (got != want)
			ok = FALSE;
		m->rangeRecs += got;
	}
	m->range.ms = (UT_Now() - t0) * 1000.0;
	PF_GetStats(idxfd, &a);
	PF_GetStats(SP_GetPFfd(datafd), &b);
	UT_StatsSub(&a, &m->point.idx, &m->range.idx);
	UT_StatsSub(&b, &m->point.data, &m->range.data);

	/* the full scan must return every record exactly once */
	sd = AM_OpenIndexScan(idxfd, 'c', ROLL_LEN, EQUAL, NULL);
	got = 0;
	while (AM_FindNextEntry(sd) >= 0)
		got++;
	AM_CloseIndexScan(sd);
	if (got != st.n)
		ok = FALSE;

	PF_CloseFile(idxfd);
	SP_CloseFile(datafd);
	return(ok);
}

int main(int argc, char **argv)
{
	char *workDir, *resDir, *dataFile;
	char sortedFile[256];
	MethodResult res[NUM_METHODS];
	Cost sortCost;
	int numPoint, numRange, rangeSize, missingPct, i, j;
	char *pointKeys, *rangeKeys;
	FILE *fp;

	CF_Init(argc, argv);
	workDir = CF_GetString("WORK_DIR", "work");
	resDir = CF_GetString("RESULTS_DIR", "results");
	dataFile = CF_GetString("DATA_FILE", "data/student.txt");
	fillFactor = CF_GetDouble("INDEX_FILL_FACTOR", 1.0);
	numPoint = CF_GetInt("INDEX_POINT_QUERIES", 2000);
	numRange = CF_GetInt("INDEX_RANGE_QUERIES", 200);
	missingPct = CF_GetInt("INDEX_MISSING_PCT", 10);
	rangeSize = CF_GetInt("INDEX_RANGE_SIZE", 100);
	idxStrategy = CF_GetStrategy("INDEX_STRATEGY", PF_LRU);
	scanStrategy = CF_GetStrategy("SCAN_STRATEGY", PF_MRU);
	UT_Seed((unsigned int)CF_GetInt("RANDOM_SEED", 1097));

	PF_Init();
	PF_SetBufPoolSize(CF_GetInt("BUFFER_POOL_SIZE", 20));
	PF_SetDefaultStrategy(CF_GetStrategy("DEFAULT_STRATEGY", PF_LRU));
	UT_MakeDir(workDir);

	if (UT_LoadStudents(dataFile, &st) <= 0){
		fprintf(stderr, "no student records in %s\n", dataFile);
		return(1);
	}

	/* sorted list of all keys, used to check the answers */
	sortedKeys = (char *)malloc((size_t)st.n * ROLL_LEN);
	for (i = 0; i < st.n; i++)
		UT_GetRoll(st.recs[i], st.lens[i], sortedKeys + (size_t)i * ROLL_LEN);
	qsort(sortedKeys, st.n, ROLL_LEN, cmpKey);

	/* the query keys: roll numbers of randomly chosen students */
	pointKeys = (char *)malloc((size_t)(numPoint + 1) * ROLL_LEN);
	rangeKeys = (char *)malloc((size_t)(numRange + 1) * ROLL_LEN);
	for (i = 0; i < numPoint; i++){
		j = UT_RandInt(st.n);
		UT_GetRoll(st.recs[j], st.lens[j], pointKeys + (size_t)i * ROLL_LEN);
		/* a roll number that does not exist: no real one ends in 'X' */
		if (UT_RandInt(100) < missingPct)
			pointKeys[(size_t)i * ROLL_LEN + ROLL_LEN - 1] = 'X';
	}
	for (i = 0; i < numRange; i++){
		j = UT_RandInt(st.n);
		UT_GetRoll(st.recs[j], st.lens[j], rangeKeys + (size_t)i * ROLL_LEN);
	}

	printf("Objective 3: building an index on roll number of the student file\n");
	printf("%d records, key = %d chars, buffer pool %d pages, index files %s, "
		"scans %s, bulk load fill factor %.2f\n\n", st.n, ROLL_LEN,
		PF_GetBufPoolSize(), PF_StrategyName(idxStrategy),
		PF_StrategyName(scanStrategy), fillFactor);

	memset(res, 0, sizeof(res));
	UT_Path(res[0].dataFile, workDir, "student.dat");
	UT_Path(res[1].dataFile, workDir, "student_inc.dat");
	UT_Path(res[2].dataFile, workDir, "student_sorted.dat");

	/* method 1 */
	loadDataFile(res[0].dataFile);
	buildFromExisting(&res[0]);

	/* method 2 */
	buildIncremental(&res[1]);

	/* method 3 */
	strcpy(sortedFile, res[2].dataFile);
	sortDataFile(res[0].dataFile, sortedFile, &sortCost);
	buildBulk(&res[2]);

	for (i = 0; i < NUM_METHODS; i++)
		describeIndex(&res[i]);
	for (i = 0; i < NUM_METHODS; i++)
		res[i].verified = runQueries(&res[i], pointKeys, numPoint,
			rangeKeys, numRange, rangeSize);

	/* ---- console output ---- */
	printf("Index construction (index file numbers, data file in brackets)\n");
	printf("%-25s %9s %9s %9s %9s %9s %12s\n", "method", "time ms", "log.read",
		"log.write", "phys.read", "phys.wrt", "data log.rd");
	for (i = 0; i < NUM_METHODS; i++){
		Cost *c = &res[i].build;
		printf("%-25s %9.1f %9ld %9ld %9ld %9ld %12ld\n", methodNames[i], c->ms,
			c->idx.logicalReads, c->idx.logicalWrites,
			c->idx.physicalReads, c->idx.physicalWrites, c->data.logicalReads);
	}
	printf("%-25s %9.1f  (read %ld + wrote %ld data pages)\n", "  + sorting the file",
		sortCost.ms, sortCost.data.logicalReads, sortCost.idx.pagesAllocated);

	printf("\nResulting index\n");
	printf("%-25s %6s %6s %6s %8s %10s %10s\n", "method", "height", "pages",
		"leaves", "internal", "leaf fill", "keys");
	for (i = 0; i < NUM_METHODS; i++){
		AMindexInfo *f = &res[i].info;
		printf("%-25s %6d %6d %6d %8d %9.1f%% %10ld\n", methodNames[i], f->height,
			f->totalPages, f->leafPages, f->internalPages, 100 * f->avgLeafFill,
			f->numKeys);
	}

	printf("\nQueries: %d point (%d%% for missing keys), %d range (%d records each)\n",
		numPoint, missingPct, numRange, rangeSize);
	printf("%-25s %9s %9s %9s %9s | %9s %9s %9s %9s | %s\n", "index built by",
		"pt ms", "idx log", "idx phys", "data phys", "rg ms", "idx log",
		"idx phys", "data phys", "answers");
	for (i = 0; i < NUM_METHODS; i++){
		MethodResult *m = &res[i];
		printf("%-25s %9.1f %9ld %9ld %9ld | %9.1f %9ld %9ld %9ld | %s\n",
			methodNames[i], m->point.ms, m->point.idx.logicalReads,
			m->point.idx.physicalReads, m->point.data.physicalReads,
			m->range.ms, m->range.idx.logicalReads, m->range.idx.physicalReads,
			m->range.data.physicalReads, m->verified ? "ok" : "WRONG");
	}

	/* ---- csv files ---- */
	if ((fp = UT_OpenResult(resDir, "index_build.csv")) == NULL)
		return(1);
	fprintf(fp, "method,time_ms,idx_logical_reads,idx_logical_writes,idx_physical_reads,"
		"idx_physical_writes,data_logical_reads,data_logical_writes,data_physical_reads,"
		"data_physical_writes,height,index_pages,leaf_pages,internal_pages,"
		"avg_leaf_fill,keys,recids\n");
	for (i = 0; i < NUM_METHODS; i++){
		MethodResult *m = &res[i];
		fprintf(fp, "%s,%.2f,%ld,%ld,%ld,%ld,%ld,%ld,%ld,%ld,%d,%d,%d,%d,%.4f,%ld,%ld\n",
			methodShort[i], m->build.ms, m->build.idx.logicalReads,
			m->build.idx.logicalWrites, m->build.idx.physicalReads,
			m->build.idx.physicalWrites, m->build.data.logicalReads,
			m->build.data.logicalWrites, m->build.data.physicalReads,
			m->build.data.physicalWrites, m->info.height, m->info.totalPages,
			m->info.leafPages, m->info.internalPages, m->info.avgLeafFill,
			m->info.numKeys, m->info.numRecIds);
	}
	fprintf(fp, "sort_step,%.2f,0,0,0,0,%ld,%ld,%ld,%ld,,,,,,,\n", sortCost.ms,
		sortCost.data.logicalReads + sortCost.idx.logicalReads,
		sortCost.idx.logicalWrites,
		sortCost.data.physicalReads + sortCost.idx.physicalReads,
		sortCost.idx.physicalWrites);
	fclose(fp);

	if ((fp = UT_OpenResult(resDir, "index_query.csv")) == NULL)
		return(1);
	fprintf(fp, "method,query,queries,records,time_ms,idx_logical_reads,"
		"idx_physical_reads,data_logical_reads,data_physical_reads,correct\n");
	for (i = 0; i < NUM_METHODS; i++){
		MethodResult *m = &res[i];
		fprintf(fp, "%s,point,%d,%ld,%.2f,%ld,%ld,%ld,%ld,%s\n", methodShort[i],
			numPoint, m->pointRecs, m->point.ms, m->point.idx.logicalReads,
			m->point.idx.physicalReads, m->point.data.logicalReads,
			m->point.data.physicalReads, m->verified ? "yes" : "no");
		fprintf(fp, "%s,range,%d,%ld,%.2f,%ld,%ld,%ld,%ld,%s\n", methodShort[i],
			numRange, m->rangeRecs, m->range.ms, m->range.idx.logicalReads,
			m->range.idx.physicalReads, m->range.data.logicalReads,
			m->range.data.physicalReads, m->verified ? "yes" : "no");
	}
	fclose(fp);

	/* ---- markdown tables for the report ---- */
	if ((fp = UT_OpenResult(resDir, "index_results.md")) == NULL)
		return(1);
	fprintf(fp, "%d student records, key = roll number (%d chars), buffer pool of %d pages, "
		"index files use %s, sequential scans of the data file use %s, "
		"bulk load fill factor %.2f.\n\n", st.n, ROLL_LEN, PF_GetBufPoolSize(),
		PF_StrategyName(idxStrategy), PF_StrategyName(scanStrategy), fillFactor);

	fprintf(fp, "**Index construction** (page counts are for the index file; "
		"the data file is shown separately)\n\n");
	fprintf(fp, "| Method | Time (ms) | Index pages accessed (logical R + W) | "
		"Logical reads | Logical writes | Physical reads | Physical writes | "
		"Data file pages accessed |\n|---|---|---|---|---|---|---|---|\n");
	for (i = 0; i < NUM_METHODS; i++){
		Cost *c = &res[i].build;
		fprintf(fp, "| %s | %.1f | %ld | %ld | %ld | %ld | %ld | %ld |\n",
			methodNames[i], c->ms, c->idx.logicalReads + c->idx.logicalWrites,
			c->idx.logicalReads, c->idx.logicalWrites, c->idx.physicalReads,
			c->idx.physicalWrites, c->data.logicalReads + c->data.logicalWrites);
	}
	fprintf(fp, "| (bulk load) sorting the data file first | %.1f | - | - | - | - | - | %ld |\n\n",
		sortCost.ms, sortCost.data.logicalReads + sortCost.idx.logicalReads
		+ sortCost.idx.logicalWrites);

	fprintf(fp, "**Shape of the resulting index**\n\n");
	fprintf(fp, "| Method | Height | Index pages | Leaf pages | Internal pages | "
		"Avg. leaf fill | Keys | Record ids |\n|---|---|---|---|---|---|---|---|\n");
	for (i = 0; i < NUM_METHODS; i++){
		AMindexInfo *f = &res[i].info;
		fprintf(fp, "| %s | %d | %d | %d | %d | %.1f %% | %ld | %ld |\n",
			methodNames[i], f->height, f->totalPages, f->leafPages,
			f->internalPages, 100 * f->avgLeafFill, f->numKeys, f->numRecIds);
	}

	fprintf(fp, "\n**Queries on the resulting index** (%d point queries, %d %% of them "
		"for roll numbers that do not exist; %d range queries of %d records each; "
		"cold buffer pool)\n\n", numPoint, missingPct, numRange, rangeSize);
	fprintf(fp, "| Index built by | Query | Time (ms) | Index pages accessed | "
		"Index pages / query | Index physical reads | Data pages accessed | "
		"Data physical reads | Answers checked |\n|---|---|---|---|---|---|---|---|---|\n");
	for (i = 0; i < NUM_METHODS; i++){
		MethodResult *m = &res[i];
		fprintf(fp, "| %s | point | %.1f | %ld | %.2f | %ld | %ld | %ld | %s |\n",
			methodNames[i], m->point.ms, m->point.idx.logicalReads,
			(double)m->point.idx.logicalReads / numPoint, m->point.idx.physicalReads,
			m->point.data.logicalReads, m->point.data.physicalReads,
			m->verified ? "ok" : "WRONG");
		fprintf(fp, "| %s | range | %.1f | %ld | %.2f | %ld | %ld | %ld | %s |\n",
			methodNames[i], m->range.ms, m->range.idx.logicalReads,
			(double)m->range.idx.logicalReads / numRange, m->range.idx.physicalReads,
			m->range.data.logicalReads, m->range.data.physicalReads,
			m->verified ? "ok" : "WRONG");
	}
	fclose(fp);

	printf("\nresults written to %s/index_build.csv, %s/index_query.csv, %s/index_results.md\n",
		resDir, resDir, resDir);
	free(pointKeys);
	free(rangeKeys);
	free(sortedKeys);
	UT_FreeStudents(&st);
	for (i = 0; i < NUM_METHODS; i++)
		if (!res[i].verified)
			return(1);
	return(0);
}
