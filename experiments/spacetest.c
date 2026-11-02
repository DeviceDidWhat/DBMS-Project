/* spacetest.c: Objective 2 - slotted pages (variable length records) vs
static (fixed length) record management, on the student table.

For the slotted page file and for a fixed length file for every length
in STATIC_MAX_LENGTHS we:
	1. insert all the student records (in file order)
	2. scan the file and check every record against the input
	3. delete every SP_DELETE_EVERY-th record
	4. insert the deleted records again
and measure the space used after steps 1, 3 and 4.

Space utilization = bytes of record data actually stored
                    / (pages in the file * PF_PAGE_SIZE)

In fixed length files, records longer than the max length get cut,
these are counted as "truncated" and the cut bytes are not counted
as stored data.

Output: results/space_utilization.csv and results/space_utilization.md */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "pf.h"
#include "sp.h"
#include "fixrec.h"
#include "config.h"
#include "util.h"

/* one line of the result table */
typedef struct Result {
	char scheme[32];
	int maxLen;		/* 0 for slotted pages */
	int recsPerPage;	/* fixed: slots per page, slotted: average */
	long numRecs;
	long truncated;		/* records cut short (fixed only) */
	long lostBytes;		/* bytes cut off */
	long dataBytes;		/* record bytes stored */
	long overheadBytes;	/* headers, slot directory / bitmap */
	long wastedBytes;	/* padding, empty slots, free space, holes */
	int pages;		/* after loading */
	double util;
	int pagesDel;		/* after deleting */
	double utilDel;
	int pagesRe;		/* after inserting the deleted records again */
	double utilRe;
	double insertMs, scanMs;
	long scanPagesRead;	/* logical page reads done by the scan */
	int verified;		/* TRUE if every record was read back correctly */
} Result;

static UTstudents st;
static int deleteEvery;
static long totalInputBytes;

static double utilization(long dataBytes, int pages)
{
	return(pages > 0 ? (double)dataBytes / ((double)pages * PF_PAGE_SIZE) : 0.0);
}

/* run the test on a slotted page file */
static void testSlotted(char *workDir, int strategy, Result *r)
{
	char fname[256], rec[SP_MAX_REC_LEN];
	SPrid *rids, rid;
	SPscan scan;
	SPspace sp;
	PFstats ps;
	int fd, i, len, ok, maxSlot;
	int *ridMap;
	long count;
	double t0;

	memset(r, 0, sizeof(Result));
	strcpy(r->scheme, "slotted (variable)");
	rids = (SPrid *)malloc(st.n * sizeof(SPrid));

	UT_Path(fname, workDir, "student_sp.dat");
	UT_RemoveFile(fname);
	if (SP_CreateFile(fname) != SPE_OK || (fd = SP_OpenFile(fname, strategy)) < 0){
		SP_PrintError(fname);
		exit(1);
	}

	/* 1. load */
	t0 = UT_Now();
	for (i = 0; i < st.n; i++)
		if (SP_InsertRec(fd, st.recs[i], st.lens[i], &rids[i]) != SPE_OK){
			SP_PrintError("insert");
			exit(1);
		}
	r->insertMs = (UT_Now() - t0) * 1000.0;

	SP_GetSpaceInfo(fd, &sp);
	r->numRecs = sp.numRecs;
	r->pages = sp.numPages;
	r->dataBytes = sp.dataBytes;
	r->overheadBytes = sp.headerBytes + sp.slotBytes;
	r->wastedBytes = sp.freeBytes + sp.holeBytes;
	r->util = utilization(sp.dataBytes, sp.numPages);
	r->recsPerPage = sp.numPages ? (int)(sp.numRecs / sp.numPages) : 0;

	/* 2. sequential scan. scan order != insert order (first fit),
	so match records using the rid */
	maxSlot = 0;
	for (i = 0; i < st.n; i++)
		if (rids[i].slot > maxSlot)
			maxSlot = rids[i].slot;
	ridMap = (int *)malloc((size_t)sp.numPages * (maxSlot + 1) * sizeof(int));
	for (i = 0; i < sp.numPages * (maxSlot + 1); i++)
		ridMap[i] = -1;
	for (i = 0; i < st.n; i++)
		ridMap[rids[i].pagenum * (maxSlot + 1) + rids[i].slot] = i;

	PF_ResetStats(SP_GetPFfd(fd));
	ok = TRUE;
	count = 0;
	t0 = UT_Now();
	SP_OpenScan(fd, &scan);
	while (SP_ScanNext(&scan, rec, &len, &rid) == SPE_OK){
		i = (rid.pagenum < sp.numPages && rid.slot <= maxSlot) ?
			ridMap[rid.pagenum * (maxSlot + 1) + rid.slot] : -1;
		if (i < 0 || len != st.lens[i] || memcmp(rec, st.recs[i], len) != 0)
			ok = FALSE;
		else	/* each record must come exactly once */
			ridMap[rid.pagenum * (maxSlot + 1) + rid.slot] = -1;
		count++;
	}
	SP_CloseScan(&scan);
	r->scanMs = (UT_Now() - t0) * 1000.0;
	PF_GetStats(SP_GetPFfd(fd), &ps);
	r->scanPagesRead = ps.logicalReads;
	if (count != st.n)
		ok = FALSE;
	free(ridMap);

	/* 3. delete every k-th record */
	for (i = 0; i < st.n; i += deleteEvery)
		if (SP_DeleteRec(fd, rids[i]) != SPE_OK){
			SP_PrintError("delete");
			exit(1);
		}
	SP_GetSpaceInfo(fd, &sp);
	r->pagesDel = sp.numPages;
	r->utilDel = utilization(sp.dataBytes, sp.numPages);

	/* 4. put them back */
	for (i = 0; i < st.n; i += deleteEvery)
		if (SP_InsertRec(fd, st.recs[i], st.lens[i], &rids[i]) != SPE_OK){
			SP_PrintError("re-insert");
			exit(1);
		}
	SP_GetSpaceInfo(fd, &sp);
	r->pagesRe = sp.numPages;
	r->utilRe = utilization(sp.dataBytes, sp.numPages);

	/* every record must be readable through its (possibly new) rid */
	for (i = 0; i < st.n; i++)
		if (SP_GetRec(fd, rids[i], rec, &len) != SPE_OK ||
				len != st.lens[i] || memcmp(rec, st.recs[i], len) != 0)
			ok = FALSE;
	r->verified = ok;

	SP_CloseFile(fd);
	free(rids);
}

/* run the test on a fixed length record file with records of maxLen */
static void testFixed(char *workDir, int strategy, int maxLen, Result *r)
{
	char fname[256], rec[MAX_REC_LEN];
	SPrid *rids, rid;
	FRscan scan;
	FRspace fs;
	PFstats ps;
	int fd, i, len, ok, n, err;
	long count;
	double t0;

	memset(r, 0, sizeof(Result));
	sprintf(r->scheme, "static (fixed)");
	r->maxLen = maxLen;
	rids = (SPrid *)malloc(st.n * sizeof(SPrid));

	sprintf(rec, "student_fixed_%d.dat", maxLen);
	UT_Path(fname, workDir, rec);
	UT_RemoveFile(fname);
	if (FR_CreateFile(fname) != SPE_OK || (fd = FR_OpenFile(fname, maxLen, strategy)) < 0){
		SP_PrintError(fname);
		exit(1);
	}

	t0 = UT_Now();
	for (i = 0; i < st.n; i++){
		err = FR_InsertRec(fd, st.recs[i], st.lens[i], &rids[i]);
		if (err < 0){
			SP_PrintError("insert");
			exit(1);
		}
		if (err == FR_TRUNCATED){
			r->truncated++;
			r->lostBytes += st.lens[i] - maxLen;
		}
	}
	r->insertMs = (UT_Now() - t0) * 1000.0;

	FR_GetSpaceInfo(fd, &fs);
	r->numRecs = fs.numRecs;
	r->pages = fs.numPages;
	r->recsPerPage = fs.recsPerPage;
	r->dataBytes = fs.dataBytes;
	r->overheadBytes = fs.overheadBytes;
	r->wastedBytes = fs.paddingBytes + fs.emptySlotBytes + fs.tailBytes;
	r->util = utilization(fs.dataBytes, fs.numPages);

	/* scan and compare with the (possibly cut) input */
	PF_ResetStats(FR_GetPFfd(fd));
	ok = TRUE;
	count = 0;
	t0 = UT_Now();
	FR_OpenScan(fd, &scan);
	while (FR_ScanNext(&scan, rec, &len, &rid) == SPE_OK){
		if (count >= st.n){
			ok = FALSE;
			break;
		}
		n = st.lens[count] > maxLen ? maxLen : st.lens[count];
		if (len != n || memcmp(rec, st.recs[count], n) != 0)
			ok = FALSE;
		count++;
	}
	FR_CloseScan(&scan);
	r->scanMs = (UT_Now() - t0) * 1000.0;
	PF_GetStats(FR_GetPFfd(fd), &ps);
	r->scanPagesRead = ps.logicalReads;
	if (count != st.n)
		ok = FALSE;

	for (i = 0; i < st.n; i += deleteEvery)
		FR_DeleteRec(fd, rids[i]);
	FR_GetSpaceInfo(fd, &fs);
	r->pagesDel = fs.numPages;
	r->utilDel = utilization(fs.dataBytes, fs.numPages);

	for (i = 0; i < st.n; i += deleteEvery)
		if (FR_InsertRec(fd, st.recs[i], st.lens[i], &rids[i]) < 0){
			SP_PrintError("re-insert");
			exit(1);
		}
	FR_GetSpaceInfo(fd, &fs);
	r->pagesRe = fs.numPages;
	r->utilRe = utilization(fs.dataBytes, fs.numPages);

	for (i = 0; i < st.n; i++){
		n = st.lens[i] > maxLen ? maxLen : st.lens[i];
		if (FR_GetRec(fd, rids[i], rec, &len) != SPE_OK ||
				len != n || memcmp(rec, st.recs[i], n) != 0)
			ok = FALSE;
	}
	r->verified = ok;

	FR_CloseFile(fd);
	free(rids);
}

static void printLenCol(FILE *fp, Result *r)
{
	if (r->maxLen == 0)
		fprintf(fp, "variable");
	else
		fprintf(fp, "%d", r->maxLen);
}

int main(int argc, char **argv)
{
	char *workDir, *resDir, *dataFile;
	int lens[CF_MAX_LIST], numLens, strategy, i, minLen, maxLen, ok;
	Result *res;
	FILE *csv, *md;

	CF_Init(argc, argv);
	workDir = CF_GetString("WORK_DIR", "work");
	resDir = CF_GetString("RESULTS_DIR", "results");
	dataFile = CF_GetString("DATA_FILE", "data/student.txt");
	deleteEvery = CF_GetInt("SP_DELETE_EVERY", 3);
	if (deleteEvery < 1)
		deleteEvery = 1;
	strategy = CF_GetStrategy("SCAN_STRATEGY", PF_MRU);
	if ((numLens = CF_GetIntList("STATIC_MAX_LENGTHS", lens, CF_MAX_LIST)) == 0){
		lens[0] = 64; lens[1] = 100; lens[2] = 108;
		lens[3] = 128; lens[4] = 160; lens[5] = 200; lens[6] = 256;
		numLens = 7;
	}

	PF_Init();
	PF_SetBufPoolSize(CF_GetInt("BUFFER_POOL_SIZE", 20));
	UT_MakeDir(workDir);

	if (UT_LoadStudents(dataFile, &st) <= 0){
		fprintf(stderr, "no student records in %s\n", dataFile);
		return(1);
	}
	minLen = maxLen = st.lens[0];
	for (i = 0; i < st.n; i++){
		totalInputBytes += st.lens[i];
		if (st.lens[i] < minLen) minLen = st.lens[i];
		if (st.lens[i] > maxLen) maxLen = st.lens[i];
	}

	printf("Objective 2: slotted pages vs static record management\n");
	printf("%d student records, length %d..%d bytes (avg %.1f), %ld bytes in total\n",
		st.n, minLen, maxLen, (double)totalInputBytes / st.n, totalInputBytes);
	printf("page size %d, buffer pool %d pages, delete test removes 1 out of every %d records\n\n",
		PF_PAGE_SIZE, PF_GetBufPoolSize(), deleteEvery);

	res = (Result *)calloc(numLens + 1, sizeof(Result));
	testSlotted(workDir, strategy, &res[0]);
	for (i = 0; i < numLens; i++)
		testFixed(workDir, strategy, lens[i], &res[i + 1]);

	/* console table */
	printf("%-19s %8s %6s %6s %6s %10s %7s | %6s %7s | %6s %7s | %s\n",
		"scheme", "max len", "rec/pg", "pages", "trunc", "data bytes",
		"util", "pages", "util", "pages", "util", "check");
	printf("%-19s %8s %6s %6s %6s %10s %7s | %14s | %14s |\n", "", "", "", "",
		"", "", "", "after delete", "after re-ins.");
	for (i = 0; i <= numLens; i++){
		Result *r = &res[i];
		char lenbuf[16];
		if (r->maxLen) sprintf(lenbuf, "%d", r->maxLen); else strcpy(lenbuf, "variable");
		printf("%-19s %8s %6d %6d %6ld %10ld %6.2f%% | %6d %6.2f%% | %6d %6.2f%% | %s\n",
			r->scheme, lenbuf, r->recsPerPage, r->pages, r->truncated,
			r->dataBytes, 100 * r->util, r->pagesDel, 100 * r->utilDel,
			r->pagesRe, 100 * r->utilRe, r->verified ? "ok" : "MISMATCH");
	}

	/* csv */
	if ((csv = UT_OpenResult(resDir, "space_utilization.csv")) == NULL)
		return(1);
	fprintf(csv, "scheme,max_len,records,records_per_page,pages,truncated,lost_bytes,"
		"data_bytes,overhead_bytes,wasted_bytes,utilization,pages_after_delete,"
		"util_after_delete,pages_after_reinsert,util_after_reinsert,"
		"insert_ms,scan_ms,scan_page_reads,verified\n");
	for (i = 0; i <= numLens; i++){
		Result *r = &res[i];
		fprintf(csv, "%s,", r->maxLen ? "static" : "slotted");
		printLenCol(csv, r);
		fprintf(csv, ",%ld,%d,%d,%ld,%ld,%ld,%ld,%ld,%.4f,%d,%.4f,%d,%.4f,%.2f,%.2f,%ld,%s\n",
			r->numRecs, r->recsPerPage, r->pages, r->truncated, r->lostBytes,
			r->dataBytes, r->overheadBytes, r->wastedBytes, r->util,
			r->pagesDel, r->utilDel, r->pagesRe, r->utilRe,
			r->insertMs, r->scanMs, r->scanPagesRead, r->verified ? "yes" : "no");
	}
	fclose(csv);

	/* markdown tables for the report */
	if ((md = UT_OpenResult(resDir, "space_utilization.md")) == NULL)
		return(1);
	fprintf(md, "Student table: %d records, %d to %d bytes long (average %.1f), "
		"%ld bytes of data. Page size %d bytes.\n\n",
		st.n, minLen, maxLen, (double)totalInputBytes / st.n,
		totalInputBytes, PF_PAGE_SIZE);
	fprintf(md, "| Scheme | Max record length | Records / page | Pages | "
		"Truncated records | Bytes lost | Data stored (bytes) | "
		"Overhead (bytes) | Wasted (bytes) | Space utilization |\n");
	fprintf(md, "|---|---|---|---|---|---|---|---|---|---|\n");
	for (i = 0; i <= numLens; i++){
		Result *r = &res[i];
		fprintf(md, "| %s | ", r->scheme);
		printLenCol(md, r);
		fprintf(md, " | %s%d | %d | %ld | %ld | %ld | %ld | %ld | %.2f %% |\n",
			r->maxLen ? "" : "~", r->recsPerPage, r->pages, r->truncated,
			r->lostBytes, r->dataBytes, r->overheadBytes, r->wastedBytes,
			100 * r->util);
	}
	fprintf(md, "\nAfter deleting 1 out of every %d records (records 0, k, 2k, ...) and inserting them again:\n\n",
		deleteEvery);
	fprintf(md, "| Scheme | Max record length | Pages (loaded) | Utilization | "
		"Pages (after delete) | Utilization | Pages (after re-insert) | "
		"Utilization | Insert time (ms) | Scan time (ms) | Pages read by scan |\n");
	fprintf(md, "|---|---|---|---|---|---|---|---|---|---|---|\n");
	for (i = 0; i <= numLens; i++){
		Result *r = &res[i];
		fprintf(md, "| %s | ", r->scheme);
		printLenCol(md, r);
		fprintf(md, " | %d | %.2f %% | %d | %.2f %% | %d | %.2f %% | %.1f | %.1f | %ld |\n",
			r->pages, 100 * r->util, r->pagesDel, 100 * r->utilDel,
			r->pagesRe, 100 * r->utilRe, r->insertMs, r->scanMs, r->scanPagesRead);
	}
	fclose(md);

	printf("\nresults written to %s/space_utilization.csv and %s/space_utilization.md\n",
		resDir, resDir);
	ok = TRUE;
	for (i = 0; i <= numLens; i++)
		if (!res[i].verified)
			ok = FALSE;
	free(res);
	UT_FreeStudents(&st);
	return(ok ? 0 : 1);
}
