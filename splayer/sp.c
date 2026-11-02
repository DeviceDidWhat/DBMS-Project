/* sp.c: slotted page file layer (variable length records) on top of PF.
See sp.h for the page layout.

Free space: an in-memory map of free bytes per page (built at open).
Insert tries the last used page, then first fit, then a new page. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "pf.h"
#include "sp.h"

int SPerrno = SPE_OK;	/* last error in the SP layer */

/* open SP file table */
typedef struct SPftab_ele {
	int inuse;		/* TRUE if this entry is used */
	int pffd;		/* PF file descriptor */
	int numPages;		/* # of pages in the file */
	int mapSize;		/* # of entries allocated in freeMap */
	short *freeMap;		/* reclaimable bytes of every page */
	int lastPage;		/* page used by the last insert, or -1 */
} SPftab_ele;

static SPftab_ele SPftab[SP_MAX_FILES];

#define SPinvalidFd(fd) ((fd) < 0 || (fd) >= SP_MAX_FILES || !SPftab[fd].inuse)

/* slot directory of a page */
#define SPslots(page)	((SPslot *)((page) + SP_HDR_SIZE))

/* set SPerrno and return it */
#define SPreturnErr(code) { SPerrno = (code); return(code); }


/****************** page level routines (no I/O) ***************************/

/* initialise an empty slotted page */
static void SPinitPage(char *page)
{
	SPpagehdr *hdr = (SPpagehdr *)page;

	hdr->numSlots = 0;
	hdr->numRecs = 0;
	hdr->freeEnd = PF_PAGE_SIZE;
	hdr->holeBytes = 0;
}

/* contiguous free bytes between the slot directory and the records */
static int SPcontigFree(char *page)
{
	SPpagehdr *hdr = (SPpagehdr *)page;

	return(hdr->freeEnd - (SP_HDR_SIZE + hdr->numSlots * SP_SLOT_SIZE));
}

/* bytes that the page can still give after a compaction */
static int SPpageFree(char *page)
{
	return(SPcontigFree(page) + ((SPpagehdr *)page)->holeBytes);
}

/* Move all live records to the end of the page so that the holes left
by deleted records become one contiguous free area. Slot numbers do
not change, only the offsets stored in the slots. */
static void SPcompactPage(char *page)
{
	SPpagehdr *hdr = (SPpagehdr *)page;
	SPslot *slot = SPslots(page);
	char temp[PF_PAGE_SIZE];
	int end = PF_PAGE_SIZE;
	int i;

	for (i = 0; i < hdr->numSlots; i++){
		if (slot[i].offset == SP_EMPTY_SLOT)
			continue;
		end -= slot[i].length;
		memcpy(temp + end, page + slot[i].offset, slot[i].length);
		slot[i].offset = end;
	}
	memcpy(page + end, temp + end, PF_PAGE_SIZE - end);
	hdr->freeEnd = end;
	hdr->holeBytes = 0;
}

/* Put a record on the page. Returns the slot number, or -1 if the
record does not fit even after compacting the page. */
static int SPinsertIntoPage(char *page, char *rec, int len)
{
	SPpagehdr *hdr = (SPpagehdr *)page;
	SPslot *slot = SPslots(page);
	int s, need;

	/* reuse an empty slot if there is one */
	for (s = 0; s < hdr->numSlots; s++)
		if (slot[s].offset == SP_EMPTY_SLOT)
			break;

	need = len;
	if (s == hdr->numSlots)
		need += SP_SLOT_SIZE;	/* directory has to grow */

	if (SPcontigFree(page) < need){
		if (SPpageFree(page) < need)
			return(-1);
		SPcompactPage(page);
	}

	if (s == hdr->numSlots)
		hdr->numSlots++;

	hdr->freeEnd -= len;
	memcpy(page + hdr->freeEnd, rec, len);
	slot[s].offset = hdr->freeEnd;
	slot[s].length = len;
	hdr->numRecs++;
	return(s);
}

/* make sure freeMap of file fd has room for page number pagenum */
static int SPgrowMap(int fd, int pagenum)
{
	SPftab_ele *f = &SPftab[fd];
	short *newmap;
	int newsize;

	if (pagenum < f->mapSize)
		return(SPE_OK);
	newsize = (f->mapSize == 0) ? 64 : f->mapSize;
	while (newsize <= pagenum)
		newsize *= 2;
	newmap = (short *)realloc(f->freeMap, newsize * sizeof(short));
	if (newmap == NULL)
		SPreturnErr(SPE_NOMEM);
	memset(newmap + f->mapSize, 0, (newsize - f->mapSize) * sizeof(short));
	f->freeMap = newmap;
	f->mapSize = newsize;
	return(SPE_OK);
}


/************************* interface routines ******************************/

int SP_CreateFile(char *fname)
/****************************************************************************
	Create an (empty) slotted page file. It is just an empty PF file,
	pages are formatted when they are allocated.
*****************************************************************************/
{
	if (PF_CreateFile(fname) != PFE_OK)
		SPreturnErr(SPE_PF);
	return(SPE_OK);
}

int SP_DestroyFile(char *fname)
{
	if (PF_DestroyFile(fname) != PFE_OK)
		SPreturnErr(SPE_PF);
	return(SPE_OK);
}

int SP_OpenFile(char *fname, int strategy)
/****************************************************************************
	Open a slotted page file. "strategy" is the PF page replacement
	strategy for this file (PF_LRU / PF_MRU). Every page is read once
	to build the free space map.

	Returns the SP file descriptor (>= 0) or an SP error code.
*****************************************************************************/
{
	int fd, pffd, p, error;
	char *buf;

	for (fd = 0; fd < SP_MAX_FILES; fd++)
		if (!SPftab[fd].inuse)
			break;
	if (fd == SP_MAX_FILES)
		SPreturnErr(SPE_FTABFULL);

	if ((pffd = PF_OpenFileStrategy(fname, strategy)) < 0)
		SPreturnErr(SPE_PF);

	SPftab[fd].inuse = TRUE;
	SPftab[fd].pffd = pffd;
	SPftab[fd].numPages = PF_GetNumPages(pffd);
	SPftab[fd].mapSize = 0;
	SPftab[fd].freeMap = NULL;
	SPftab[fd].lastPage = -1;

	if (SPftab[fd].numPages > 0 &&
			SPgrowMap(fd, SPftab[fd].numPages - 1) != SPE_OK){
		SP_CloseFile(fd);
		SPreturnErr(SPE_NOMEM);
	}

	/* read every page once to find out how much room it has */
	for (p = 0; p < SPftab[fd].numPages; p++){
		error = PF_GetThisPage(pffd, p, &buf);
		if (error == PFE_INVALIDPAGE){
			/* page is on the PF free list, nothing to use */
			SPftab[fd].freeMap[p] = 0;
			continue;
		}
		if (error != PFE_OK){
			SP_CloseFile(fd);
			SPreturnErr(SPE_PF);
		}
		SPftab[fd].freeMap[p] = SPpageFree(buf);
		PF_UnfixPage(pffd, p, FALSE);
	}

	return(fd);
}

int SP_CloseFile(int fd)
{
	int error;

	if (SPinvalidFd(fd))
		SPreturnErr(SPE_FD);

	error = PF_CloseFile(SPftab[fd].pffd);
	free(SPftab[fd].freeMap);
	SPftab[fd].freeMap = NULL;
	SPftab[fd].inuse = FALSE;
	if (error != PFE_OK)
		SPreturnErr(SPE_PF);
	return(SPE_OK);
}

int SP_GetPFfd(int fd)
/****************************************************************************
	PF file descriptor of an open SP file (to read its PF statistics).
*****************************************************************************/
{
	if (SPinvalidFd(fd))
		SPreturnErr(SPE_FD);
	return(SPftab[fd].pffd);
}

int SP_InsertRec(int fd, char *rec, int len, SPrid *rid)
/****************************************************************************
	Insert a record of "len" bytes. The record id is returned in *rid.
*****************************************************************************/
{
	SPftab_ele *f;
	char *buf;
	int p, s, need;

	if (SPinvalidFd(fd))
		SPreturnErr(SPE_FD);
	if (len < 0 || len > SP_MAX_REC_LEN)
		SPreturnErr(SPE_RECTOOLONG);

	f = &SPftab[fd];
	need = len + SP_SLOT_SIZE;	/* to be safe, assume a new slot */

	/* pick a page: the last one used if it still has room, else the
	first page with enough room */
	p = -1;
	if (f->lastPage >= 0 && f->freeMap[f->lastPage] >= need)
		p = f->lastPage;
	else {
		for (p = 0; p < f->numPages; p++)
			if (f->freeMap[p] >= need)
				break;
		if (p == f->numPages)
			p = -1;
	}

	if (p >= 0){
		if (PF_GetThisPage(f->pffd, p, &buf) != PFE_OK)
			SPreturnErr(SPE_PF);
		s = SPinsertIntoPage(buf, rec, len);
		if (s < 0){
			/* should not happen since the map said there was room */
			PF_UnfixPage(f->pffd, p, FALSE);
			SPreturnErr(SPE_BADPAGE);
		}
	}
	else {
		/* no page has room: add a new one to the file */
		if (PF_AllocPage(f->pffd, &p, &buf) != PFE_OK)
			SPreturnErr(SPE_PF);
		if (SPgrowMap(fd, p) != SPE_OK){
			PF_UnfixPage(f->pffd, p, TRUE);
			SPreturnErr(SPE_NOMEM);
		}
		if (p >= f->numPages)
			f->numPages = p + 1;
		SPinitPage(buf);
		s = SPinsertIntoPage(buf, rec, len);
	}

	f->freeMap[p] = SPpageFree(buf);
	f->lastPage = p;

	if (PF_UnfixPage(f->pffd, p, TRUE) != PFE_OK)
		SPreturnErr(SPE_PF);

	rid->pagenum = p;
	rid->slot = s;
	return(SPE_OK);
}

int SP_AppendRec(int fd, char *rec, int len, SPrid *rid)
/****************************************************************************
	Like SP_InsertRec but always uses the last page (or a new one),
	so scan order = insert order. Used for writing the sorted file.
*****************************************************************************/
{
	SPftab_ele *f;
	char *buf;
	int p, s;

	if (SPinvalidFd(fd))
		SPreturnErr(SPE_FD);
	if (len < 0 || len > SP_MAX_REC_LEN)
		SPreturnErr(SPE_RECTOOLONG);
	f = &SPftab[fd];

	p = f->numPages - 1;
	if (p >= 0 && f->freeMap[p] >= len + SP_SLOT_SIZE){
		if (PF_GetThisPage(f->pffd, p, &buf) != PFE_OK)
			SPreturnErr(SPE_PF);
		if ((s = SPinsertIntoPage(buf, rec, len)) < 0){
			PF_UnfixPage(f->pffd, p, FALSE);
			SPreturnErr(SPE_BADPAGE);
		}
	}
	else {
		if (PF_AllocPage(f->pffd, &p, &buf) != PFE_OK)
			SPreturnErr(SPE_PF);
		if (SPgrowMap(fd, p) != SPE_OK){
			PF_UnfixPage(f->pffd, p, TRUE);
			SPreturnErr(SPE_NOMEM);
		}
		if (p >= f->numPages)
			f->numPages = p + 1;
		SPinitPage(buf);
		s = SPinsertIntoPage(buf, rec, len);
	}

	f->freeMap[p] = SPpageFree(buf);
	f->lastPage = p;
	if (PF_UnfixPage(f->pffd, p, TRUE) != PFE_OK)
		SPreturnErr(SPE_PF);

	rid->pagenum = p;
	rid->slot = s;
	return(SPE_OK);
}

int SP_DeleteRec(int fd, SPrid rid)
/****************************************************************************
	Delete the record with id "rid". The slot is marked empty and the
	bytes become a hole that is reclaimed by the next compaction.
*****************************************************************************/
{
	SPftab_ele *f;
	SPpagehdr *hdr;
	SPslot *slot;
	char *buf;

	if (SPinvalidFd(fd))
		SPreturnErr(SPE_FD);
	f = &SPftab[fd];
	if (rid.pagenum < 0 || rid.pagenum >= f->numPages)
		SPreturnErr(SPE_INVALIDRID);

	if (PF_GetThisPage(f->pffd, rid.pagenum, &buf) != PFE_OK)
		SPreturnErr(SPE_PF);

	hdr = (SPpagehdr *)buf;
	slot = SPslots(buf);
	if (rid.slot < 0 || rid.slot >= hdr->numSlots ||
			slot[rid.slot].offset == SP_EMPTY_SLOT){
		PF_UnfixPage(f->pffd, rid.pagenum, FALSE);
		SPreturnErr(SPE_INVALIDRID);
	}

	hdr->holeBytes += slot[rid.slot].length;
	slot[rid.slot].offset = SP_EMPTY_SLOT;
	slot[rid.slot].length = 0;
	hdr->numRecs--;

	/* empty slots at the end of the directory can be dropped */
	while (hdr->numSlots > 0 && slot[hdr->numSlots - 1].offset == SP_EMPTY_SLOT)
		hdr->numSlots--;

	/* page became empty: start it afresh */
	if (hdr->numRecs == 0)
		SPinitPage(buf);

	f->freeMap[rid.pagenum] = SPpageFree(buf);

	if (PF_UnfixPage(f->pffd, rid.pagenum, TRUE) != PFE_OK)
		SPreturnErr(SPE_PF);
	return(SPE_OK);
}

int SP_GetRec(int fd, SPrid rid, char *rec, int *len)
/****************************************************************************
	Copy the record with id "rid" into rec (which must have room for
	SP_MAX_REC_LEN bytes) and its length into *len.
*****************************************************************************/
{
	SPftab_ele *f;
	SPpagehdr *hdr;
	SPslot *slot;
	char *buf;

	if (SPinvalidFd(fd))
		SPreturnErr(SPE_FD);
	f = &SPftab[fd];
	if (rid.pagenum < 0 || rid.pagenum >= f->numPages)
		SPreturnErr(SPE_INVALIDRID);

	if (PF_GetThisPage(f->pffd, rid.pagenum, &buf) != PFE_OK)
		SPreturnErr(SPE_PF);

	hdr = (SPpagehdr *)buf;
	slot = SPslots(buf);
	if (rid.slot < 0 || rid.slot >= hdr->numSlots ||
			slot[rid.slot].offset == SP_EMPTY_SLOT){
		PF_UnfixPage(f->pffd, rid.pagenum, FALSE);
		SPreturnErr(SPE_INVALIDRID);
	}

	*len = slot[rid.slot].length;
	memcpy(rec, buf + slot[rid.slot].offset, *len);

	if (PF_UnfixPage(f->pffd, rid.pagenum, FALSE) != PFE_OK)
		SPreturnErr(SPE_PF);
	return(SPE_OK);
}

int SP_OpenScan(int fd, SPscan *scan)
/****************************************************************************
	Start a sequential scan over all the records of the file.
*****************************************************************************/
{
	if (SPinvalidFd(fd))
		SPreturnErr(SPE_FD);
	scan->spfd = fd;
	scan->pagenum = -1;
	scan->slot = 0;
	return(SPE_OK);
}

int SP_ScanNext(SPscan *scan, char *rec, int *len, SPrid *rid)
/****************************************************************************
	Return the next record of the scan (in page/slot order).
	Returns SPE_EOF when there are no more records.
	Each page is fixed only once: it is copied into the scan structure
	and unfixed right away.
*****************************************************************************/
{
	SPftab_ele *f;
	SPpagehdr *hdr;
	SPslot *slot;
	char *buf;
	int next, error;

	if (SPinvalidFd(scan->spfd))
		SPreturnErr(SPE_FD);
	f = &SPftab[scan->spfd];

	for (;;){
		if (scan->pagenum >= 0){
			hdr = (SPpagehdr *)scan->page;
			slot = SPslots(scan->page);
			while (scan->slot < hdr->numSlots){
				int s = scan->slot++;
				if (slot[s].offset == SP_EMPTY_SLOT)
					continue;
				*len = slot[s].length;
				memcpy(rec, scan->page + slot[s].offset, *len);
				rid->pagenum = scan->pagenum;
				rid->slot = s;
				return(SPE_OK);
			}
		}

		/* this page is done, go to the next one */
		next = scan->pagenum + 1;
		if (next >= f->numPages)
			SPreturnErr(SPE_EOF);

		error = PF_GetThisPage(f->pffd, next, &buf);
		if (error == PFE_OK){
			memcpy(scan->page, buf, PF_PAGE_SIZE);
			PF_UnfixPage(f->pffd, next, FALSE);
		}
		else if (error == PFE_INVALIDPAGE)
			SPinitPage(scan->page);	/* free PF page, skip it */
		else
			SPreturnErr(SPE_PF);
		scan->pagenum = next;
		scan->slot = 0;
	}
}

int SP_CloseScan(SPscan *scan)
{
	scan->pagenum = -1;
	scan->spfd = -1;
	return(SPE_OK);
}

int SP_GetSpaceInfo(int fd, SPspace *info)
/****************************************************************************
	Walk over all pages and add up how the space is used.
*****************************************************************************/
{
	SPftab_ele *f;
	SPpagehdr *hdr;
	SPslot *slot;
	char *buf;
	int p, s, error;

	if (SPinvalidFd(fd))
		SPreturnErr(SPE_FD);
	f = &SPftab[fd];
	memset(info, 0, sizeof(SPspace));

	for (p = 0; p < f->numPages; p++){
		error = PF_GetThisPage(f->pffd, p, &buf);
		if (error == PFE_INVALIDPAGE)
			continue;
		if (error != PFE_OK)
			SPreturnErr(SPE_PF);
		hdr = (SPpagehdr *)buf;
		slot = SPslots(buf);
		info->numPages++;
		info->numRecs += hdr->numRecs;
		for (s = 0; s < hdr->numSlots; s++)
			if (slot[s].offset != SP_EMPTY_SLOT)
				info->dataBytes += slot[s].length;
		info->slotBytes += hdr->numSlots * SP_SLOT_SIZE;
		info->headerBytes += SP_HDR_SIZE;
		info->holeBytes += hdr->holeBytes;
		info->freeBytes += SPcontigFree(buf);
		PF_UnfixPage(f->pffd, p, FALSE);
	}
	return(SPE_OK);
}

/* error messages */
static char *SPerrormsg[] = {
	"no error",
	"PF layer error",
	"no memory",
	"SP file table full",
	"invalid SP file descriptor",
	"record too long for a page",
	"invalid record id",
	"end of scan",
	"corrupted slotted page"
};

void SP_PrintError(char *s)
{
	fprintf(stderr, "%s: %s\n", s, SPerrormsg[-SPerrno]);
	if (SPerrno == SPE_PF)
		PF_PrintError("  PF");
}
