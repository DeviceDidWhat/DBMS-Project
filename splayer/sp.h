/* sp.h: slotted page files for variable length records, built on the
PF layer.

Page layout (inside the PF_PAGE_SIZE bytes that the PF layer gives us):

	+----------+---------+---------+-----+------------------------+
	| SPpagehdr| slot 0  | slot 1  | ... |  free  |  records ...  |
	+----------+---------+---------+-----+------------------------+
	0          8                         ^        ^               4096
	                                     |        freeEnd
	                     HDR + numSlots*sizeof(SPslot)

Slot directory grows from the front, records from the end of the page.
Record id = (page, slot). Delete just marks the slot empty, the space
is reclaimed by compaction when an insert needs it. */

#ifndef SP_H
#define SP_H

#include "pf.h"

/************** Error Codes *********************************/
#define SPE_OK		0
#define SPE_PF		-1	/* error in the PF layer, see PFerrno */
#define SPE_NOMEM	-2	/* malloc failed */
#define SPE_FTABFULL	-3	/* too many open SP files */
#define SPE_FD		-4	/* invalid SP file descriptor */
#define SPE_RECTOOLONG	-5	/* record does not fit in an empty page */
#define SPE_INVALIDRID	-6	/* no record with this record id */
#define SPE_EOF		-7	/* end of scan */
#define SPE_BADPAGE	-8	/* page contents do not look like a slotted page */

#define SP_MAX_FILES	20	/* max # of open SP files */
#define SP_EMPTY_SLOT	-1	/* offset of an unused slot */

/* page header, at the start of every page */
typedef struct SPpagehdr {
	short numSlots;		/* # of entries in the slot directory */
	short numRecs;		/* # of live records on the page */
	short freeEnd;		/* start of the record area */
	short holeBytes;	/* bytes of deleted records inside the
				record area, reclaimed by compaction */
} SPpagehdr;

/* slot directory entry */
typedef struct SPslot {
	short offset;		/* where the record starts, or SP_EMPTY_SLOT */
	short length;		/* record length in bytes */
} SPslot;

#define SP_HDR_SIZE	((int)sizeof(SPpagehdr))
#define SP_SLOT_SIZE	((int)sizeof(SPslot))

/* biggest record that can be stored (one record on an empty page) */
#define SP_MAX_REC_LEN	(PF_PAGE_SIZE - SP_HDR_SIZE - SP_SLOT_SIZE)

/* record id */
typedef struct SPrid {
	int pagenum;
	int slot;
} SPrid;

/* The AM layer stores record ids as an int, so we pack (page,slot)
into one int: 12 bits are enough for the slot number since a page can
never hold more than PF_PAGE_SIZE/SP_SLOT_SIZE slots. */
#define SP_SLOT_BITS	12
#define SP_RidToInt(rid)	(((rid).pagenum << SP_SLOT_BITS) | (rid).slot)
#define SP_IntToPage(i)		((i) >> SP_SLOT_BITS)
#define SP_IntToSlot(i)		((i) & ((1 << SP_SLOT_BITS) - 1))

/* state of a sequential scan. The scan works on a private copy of the
current page, so records can be deleted while scanning. */
typedef struct SPscan {
	int spfd;		/* SP file being scanned */
	int pagenum;		/* page currently copied in "page" */
	int slot;		/* next slot to look at */
	char page[PF_PAGE_SIZE];
} SPscan;

/* space usage of a file, see SP_GetSpaceInfo() */
typedef struct SPspace {
	int  numPages;		/* pages in the file */
	long numRecs;		/* live records */
	long dataBytes;		/* bytes of live records */
	long slotBytes;		/* bytes used by the slot directories */
	long headerBytes;	/* bytes used by page headers */
	long holeBytes;		/* bytes of deleted records not yet reclaimed */
	long freeBytes;		/* contiguous free bytes */
} SPspace;

extern int SPerrno;

int  SP_CreateFile(char *fname);
int  SP_DestroyFile(char *fname);
int  SP_OpenFile(char *fname, int strategy);
int  SP_CloseFile(int spfd);
int  SP_GetPFfd(int spfd);
int  SP_InsertRec(int spfd, char *rec, int len, SPrid *rid);
int  SP_AppendRec(int spfd, char *rec, int len, SPrid *rid);
int  SP_DeleteRec(int spfd, SPrid rid);
int  SP_GetRec(int spfd, SPrid rid, char *buf, int *len);
int  SP_OpenScan(int spfd, SPscan *scan);
int  SP_ScanNext(SPscan *scan, char *buf, int *len, SPrid *rid);
int  SP_CloseScan(SPscan *scan);
int  SP_GetSpaceInfo(int spfd, SPspace *info);
void SP_PrintError(char *s);

#endif
