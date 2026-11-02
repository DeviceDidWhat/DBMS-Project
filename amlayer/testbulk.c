/* testbulk.c: tests the bulk loader (ambulk.c).
Bulk loads the even numbers 0,2,..,2N-2 with full leaves, then inserts
some odd numbers with AM_InsertEntry (this forces leaf splits on the bulk
loaded tree), and checks with equality scans that every number is found
exactly when it should be, and that a full scan returns everything in
order. */
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include "pf.h"
#include "am.h"
#include "ambulk.h"

#define N	20000	/* keys bulk loaded */
#define NINS	5000	/* keys inserted afterwards */
#define FNAME	"testbulk"

/* the i-th inserted key; i*7919 mod N is a permutation, so no repeats */
#define insKey(i)	(2 * (((i) * 7919) % N) + 1)

int main(void)
{
	int fd, i, k, sd, r, cnt, bad = 0;
	char *inserted;
	AMindexInfo info;

	PF_Init();
	unlink(FNAME ".0");
	if (AM_CreateIndex(FNAME, 0, 'i', sizeof(int)) != AME_OK ||
			(fd = PF_OpenFile(FNAME ".0")) < 0){
		printf("cannot create index\n");
		return(1);
	}

	printf("bulk loading %d keys\n", N);
	if (AM_BulkLoadBegin(fd, 'i', sizeof(int), 1.0) != AME_OK){
		AM_PrintError("begin: ");
		return(1);
	}
	for (i = 0; i < N; i++){
		k = 2 * i;
		if (AM_BulkLoadAdd((char *)&k, k) != AME_OK){
			AM_PrintError("add: ");
			return(1);
		}
	}
	if (AM_BulkLoadEnd() != AME_OK){
		AM_PrintError("end: ");
		return(1);
	}
	AM_GetIndexInfo(fd, &info);
	printf("height %d, %d leaves, leaf fill %.1f%%\n", info.height,
		info.leafPages, 100 * info.avgLeafFill);

	printf("inserting %d more keys\n", NINS);
	inserted = (char *)calloc(2 * N, 1);
	for (i = 0; i < NINS; i++){
		k = insKey(i);
		inserted[k] = 1;
		if (AM_InsertEntry(fd, 'i', sizeof(int), (char *)&k, k) != AME_OK){
			AM_PrintError("insert: ");
			return(1);
		}
	}
	AM_GetIndexInfo(fd, &info);
	printf("height %d, %d leaves, %ld keys\n", info.height, info.leafPages,
		info.numKeys);

	/* every number 0..2N-1: found iff even or inserted */
	for (i = 0; i < 2 * N; i++){
		sd = AM_OpenIndexScan(fd, 'i', sizeof(int), EQUAL, (char *)&i);
		if (sd < 0){
			AM_PrintError("open scan: ");
			return(1);
		}
		cnt = 0;
		while ((r = AM_FindNextEntry(sd)) >= 0){
			if (r != i)
				bad++;
			cnt++;
		}
		AM_CloseIndexScan(sd);
		if (cnt != ((i % 2 == 0 || inserted[i]) ? 1 : 0))
			bad++;
	}

	/* full scan, must be in increasing order */
	sd = AM_OpenIndexScan(fd, 'i', sizeof(int), EQUAL, NULL);
	cnt = 0;
	k = -1;
	while ((r = AM_FindNextEntry(sd)) >= 0){
		if (r <= k)
			bad++;
		k = r;
		cnt++;
	}
	AM_CloseIndexScan(sd);
	if (cnt != N + NINS)
		bad++;
	printf("full scan returned %d entries (expected %d)\n", cnt, N + NINS);

	PF_CloseFile(fd);
	AM_DestroyIndex(FNAME, 0);
	free(inserted);
	printf("testbulk %s (%d problems)\n", bad ? "FAILED" : "done!", bad);
	return(bad ? 1 : 0);
}
