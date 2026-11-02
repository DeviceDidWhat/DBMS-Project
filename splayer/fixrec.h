/* fixrec.h: files of fixed length records ("static" record management),
built on the PF layer. Used to compare against the slotted page files.

Every record takes exactly recLen bytes, whatever its real length.
Shorter records are padded with '\0', longer ones are cut to recLen
(the insert reports this). Page layout:

	+-----------+--------+--------+--------+-----+--------+--------+
	| FRpagehdr | bitmap | rec 0  | rec 1  | ... | rec n-1| unused |
	+-----------+--------+--------+--------+-----+--------+--------+

bit i of the bitmap tells whether slot i holds a record. The number of
slots per page n is the largest value with
	HDR + ceil(n/8) + n*recLen <= PF_PAGE_SIZE

Record ids and error codes are the same as in the slotted page layer. */

#ifndef FIXREC_H
#define FIXREC_H

#include "pf.h"
#include "sp.h"

#define FR_TRUNCATED	1	/* insert ok, but the record was cut */

typedef struct FRpagehdr {
	short recLen;		/* length of every record */
	short capacity;		/* # of record slots on the page */
	short numRecs;		/* # of slots in use */
	short unused;
} FRpagehdr;

#define FR_HDR_SIZE	((int)sizeof(FRpagehdr))

typedef struct FRscan {
	int frfd;
	int pagenum;
	int slot;
	char page[PF_PAGE_SIZE];
} FRscan;

typedef struct FRspace {
	int  numPages;		/* pages in the file */
	int  recsPerPage;	/* slots per page */
	long numRecs;		/* live records */
	long dataBytes;		/* useful bytes (record text without padding) */
	long paddingBytes;	/* bytes of padding inside used slots */
	long emptySlotBytes;	/* bytes of slots that are not in use */
	long overheadBytes;	/* page headers and bitmaps */
	long tailBytes;		/* bytes at the end of pages too small for a slot */
} FRspace;

int FR_Capacity(int recLen);
int FR_CreateFile(char *fname);
int FR_DestroyFile(char *fname);
int FR_OpenFile(char *fname, int recLen, int strategy);
int FR_CloseFile(int frfd);
int FR_GetPFfd(int frfd);
int FR_InsertRec(int frfd, char *rec, int len, SPrid *rid);
int FR_DeleteRec(int frfd, SPrid rid);
int FR_GetRec(int frfd, SPrid rid, char *buf, int *len);
int FR_OpenScan(int frfd, FRscan *scan);
int FR_ScanNext(FRscan *scan, char *buf, int *len, SPrid *rid);
int FR_CloseScan(FRscan *scan);
int FR_GetSpaceInfo(int frfd, FRspace *info);

#endif
