/* ambulk.h: bulk loading of a B+ tree index from sorted input, plus a
routine that reports how an index file looks (height, leaves, fill).

Usage:
	AM_CreateIndex(name, no, type, len);		-- as usual
	fd = PF_OpenFile("name.no");
	AM_BulkLoadBegin(fd, type, len, fillFactor);
	for every (key, recId) in key order:
		AM_BulkLoadAdd(key, recId);
	AM_BulkLoadEnd();
	... fd is a normal AM index from here on (scans, inserts, deletes)

Include am.h before this file. */

#ifndef AMBULK_H
#define AMBULK_H

/* the AM layer routines are written in old C style, so they are
declared here without prototypes */
extern int AM_CreateIndex(), AM_DestroyIndex();
extern int AM_InsertEntry(), AM_DeleteEntry();
extern int AM_OpenIndexScan(), AM_FindNextEntry(), AM_CloseIndexScan();
extern int AM_Compare(), AM_PrintError();

/* what AM_GetIndexInfo() reports */
typedef struct AMindexInfo {
	int  height;		/* levels, a lone root leaf has height 1 */
	int  totalPages;	/* pages in use (internal + leaf) */
	int  internalPages;
	int  leafPages;
	long numKeys;		/* distinct keys in the leaves */
	long numRecIds;		/* (key, recId) pairs */
	double avgLeafFill;	/* used bytes / page size, averaged over leaves */
	double avgIntFill;	/* numKeys / maxKeys, averaged over internal nodes */
} AMindexInfo;

int AM_BulkLoadBegin(int fileDesc, char attrType, int attrLength, double fillFactor);
int AM_BulkLoadAdd(char *value, int recId);
int AM_BulkLoadEnd(void);
int AM_GetIndexInfo(int fileDesc, AMindexInfo *info);

#endif
