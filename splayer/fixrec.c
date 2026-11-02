/* fixrec.c: fixed length record files (static record management).
See fixrec.h for the page layout. The free space handling is the same
idea as in sp.c, except that here we only need to remember how many
free slots each page has. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "pf.h"
#include "sp.h"
#include "fixrec.h"

#define FR_MAX_FILES	SP_MAX_FILES

typedef struct FRftab_ele {
	int inuse;
	int pffd;		/* PF file descriptor */
	int recLen;		/* record length of this file */
	int capacity;		/* slots per page */
	int numPages;
	int mapSize;
	short *freeSlots;	/* # of free slots of every page */
	int lastPage;		/* page used by the last insert */
} FRftab_ele;

static FRftab_ele FRftab[FR_MAX_FILES];

#define FRinvalidFd(fd) ((fd) < 0 || (fd) >= FR_MAX_FILES || !FRftab[fd].inuse)
#define FRreturnErr(code) { SPerrno = (code); return(code); }

/* bitmap helpers */
#define FRbitmap(page)		((unsigned char *)(page) + FR_HDR_SIZE)
#define FRisUsed(page,i)	(FRbitmap(page)[(i) >> 3] & (1 << ((i) & 7)))
#define FRsetUsed(page,i)	(FRbitmap(page)[(i) >> 3] |= (1 << ((i) & 7)))
#define FRsetFree(page,i)	(FRbitmap(page)[(i) >> 3] &= ~(1 << ((i) & 7)))
#define FRbitmapBytes(cap)	(((cap) + 7) / 8)
#define FRslotPtr(page,cap,len,i) \
	((page) + FR_HDR_SIZE + FRbitmapBytes(cap) + (i) * (len))


int FR_Capacity(int recLen)
/****************************************************************************
	Number of records of length recLen that fit on one page.
*****************************************************************************/
{
	int cap;

	if (recLen <= 0)
		return(0);
	cap = ((PF_PAGE_SIZE - FR_HDR_SIZE) * 8) / (8 * recLen + 1);
	while (cap > 0 && FR_HDR_SIZE + FRbitmapBytes(cap) + cap * recLen > PF_PAGE_SIZE)
		cap--;
	return(cap);
}

/* strlen, but never looking past n bytes */
static int FRtextLen(char *s, int n)
{
	int i;

	for (i = 0; i < n && s[i] != '\0'; i++)
		;
	return(i);
}

static void FRinitPage(char *page, int recLen, int capacity)
{
	FRpagehdr *hdr = (FRpagehdr *)page;

	memset(page, 0, PF_PAGE_SIZE);
	hdr->recLen = recLen;
	hdr->capacity = capacity;
	hdr->numRecs = 0;
}

static int FRgrowMap(int fd, int pagenum)
{
	FRftab_ele *f = &FRftab[fd];
	short *newmap;
	int newsize;

	if (pagenum < f->mapSize)
		return(SPE_OK);
	newsize = (f->mapSize == 0) ? 64 : f->mapSize;
	while (newsize <= pagenum)
		newsize *= 2;
	newmap = (short *)realloc(f->freeSlots, newsize * sizeof(short));
	if (newmap == NULL)
		FRreturnErr(SPE_NOMEM);
	memset(newmap + f->mapSize, 0, (newsize - f->mapSize) * sizeof(short));
	f->freeSlots = newmap;
	f->mapSize = newsize;
	return(SPE_OK);
}


int FR_CreateFile(char *fname)
{
	if (PF_CreateFile(fname) != PFE_OK)
		FRreturnErr(SPE_PF);
	return(SPE_OK);
}

int FR_DestroyFile(char *fname)
{
	if (PF_DestroyFile(fname) != PFE_OK)
		FRreturnErr(SPE_PF);
	return(SPE_OK);
}

int FR_OpenFile(char *fname, int recLen, int strategy)
/****************************************************************************
	Open a fixed record file whose records are recLen bytes long.
	For an existing file, recLen must match the one used to create it.
*****************************************************************************/
{
	int fd, pffd, p, error;
	char *buf;
	FRpagehdr *hdr;

	if (recLen <= 0 || FR_Capacity(recLen) == 0)
		FRreturnErr(SPE_RECTOOLONG);

	for (fd = 0; fd < FR_MAX_FILES; fd++)
		if (!FRftab[fd].inuse)
			break;
	if (fd == FR_MAX_FILES)
		FRreturnErr(SPE_FTABFULL);

	if ((pffd = PF_OpenFileStrategy(fname, strategy)) < 0)
		FRreturnErr(SPE_PF);

	FRftab[fd].inuse = TRUE;
	FRftab[fd].pffd = pffd;
	FRftab[fd].recLen = recLen;
	FRftab[fd].capacity = FR_Capacity(recLen);
	FRftab[fd].numPages = PF_GetNumPages(pffd);
	FRftab[fd].mapSize = 0;
	FRftab[fd].freeSlots = NULL;
	FRftab[fd].lastPage = -1;

	if (FRftab[fd].numPages > 0 &&
			FRgrowMap(fd, FRftab[fd].numPages - 1) != SPE_OK){
		FR_CloseFile(fd);
		FRreturnErr(SPE_NOMEM);
	}

	for (p = 0; p < FRftab[fd].numPages; p++){
		error = PF_GetThisPage(pffd, p, &buf);
		if (error == PFE_INVALIDPAGE)
			continue;
		if (error != PFE_OK){
			FR_CloseFile(fd);
			FRreturnErr(SPE_PF);
		}
		hdr = (FRpagehdr *)buf;
		if (hdr->recLen != recLen){
			PF_UnfixPage(pffd, p, FALSE);
			FR_CloseFile(fd);
			FRreturnErr(SPE_BADPAGE);
		}
		FRftab[fd].freeSlots[p] = hdr->capacity - hdr->numRecs;
		PF_UnfixPage(pffd, p, FALSE);
	}
	return(fd);
}

int FR_CloseFile(int fd)
{
	int error;

	if (FRinvalidFd(fd))
		FRreturnErr(SPE_FD);
	error = PF_CloseFile(FRftab[fd].pffd);
	free(FRftab[fd].freeSlots);
	FRftab[fd].freeSlots = NULL;
	FRftab[fd].inuse = FALSE;
	if (error != PFE_OK)
		FRreturnErr(SPE_PF);
	return(SPE_OK);
}

int FR_GetPFfd(int fd)
{
	if (FRinvalidFd(fd))
		FRreturnErr(SPE_FD);
	return(FRftab[fd].pffd);
}

int FR_InsertRec(int fd, char *rec, int len, SPrid *rid)
/****************************************************************************
	Store a record in the first free slot. Returns SPE_OK, or
	FR_TRUNCATED if the record was longer than recLen and got cut.
*****************************************************************************/
{
	FRftab_ele *f;
	FRpagehdr *hdr;
	char *buf;
	int p, i, n;

	if (FRinvalidFd(fd))
		FRreturnErr(SPE_FD);
	f = &FRftab[fd];

	p = -1;
	if (f->lastPage >= 0 && f->freeSlots[f->lastPage] > 0)
		p = f->lastPage;
	else {
		for (p = 0; p < f->numPages; p++)
			if (f->freeSlots[p] > 0)
				break;
		if (p == f->numPages)
			p = -1;
	}

	if (p >= 0){
		if (PF_GetThisPage(f->pffd, p, &buf) != PFE_OK)
			FRreturnErr(SPE_PF);
	}
	else {
		if (PF_AllocPage(f->pffd, &p, &buf) != PFE_OK)
			FRreturnErr(SPE_PF);
		if (FRgrowMap(fd, p) != SPE_OK){
			PF_UnfixPage(f->pffd, p, TRUE);
			FRreturnErr(SPE_NOMEM);
		}
		if (p >= f->numPages)
			f->numPages = p + 1;
		FRinitPage(buf, f->recLen, f->capacity);
	}

	hdr = (FRpagehdr *)buf;
	for (i = 0; i < hdr->capacity; i++)
		if (!FRisUsed(buf, i))
			break;
	if (i == hdr->capacity){
		PF_UnfixPage(f->pffd, p, FALSE);
		FRreturnErr(SPE_BADPAGE);
	}

	/* copy the record and pad it out to recLen */
	n = (len > f->recLen) ? f->recLen : len;
	memcpy(FRslotPtr(buf, hdr->capacity, f->recLen, i), rec, n);
	memset(FRslotPtr(buf, hdr->capacity, f->recLen, i) + n, 0, f->recLen - n);
	FRsetUsed(buf, i);
	hdr->numRecs++;
	f->freeSlots[p] = hdr->capacity - hdr->numRecs;
	f->lastPage = p;

	if (PF_UnfixPage(f->pffd, p, TRUE) != PFE_OK)
		FRreturnErr(SPE_PF);

	rid->pagenum = p;
	rid->slot = i;
	return((len > f->recLen) ? FR_TRUNCATED : SPE_OK);
}

int FR_DeleteRec(int fd, SPrid rid)
{
	FRftab_ele *f;
	FRpagehdr *hdr;
	char *buf;

	if (FRinvalidFd(fd))
		FRreturnErr(SPE_FD);
	f = &FRftab[fd];
	if (rid.pagenum < 0 || rid.pagenum >= f->numPages)
		FRreturnErr(SPE_INVALIDRID);
	if (PF_GetThisPage(f->pffd, rid.pagenum, &buf) != PFE_OK)
		FRreturnErr(SPE_PF);

	hdr = (FRpagehdr *)buf;
	if (rid.slot < 0 || rid.slot >= hdr->capacity || !FRisUsed(buf, rid.slot)){
		PF_UnfixPage(f->pffd, rid.pagenum, FALSE);
		FRreturnErr(SPE_INVALIDRID);
	}
	FRsetFree(buf, rid.slot);
	hdr->numRecs--;
	f->freeSlots[rid.pagenum] = hdr->capacity - hdr->numRecs;

	if (PF_UnfixPage(f->pffd, rid.pagenum, TRUE) != PFE_OK)
		FRreturnErr(SPE_PF);
	return(SPE_OK);
}

int FR_GetRec(int fd, SPrid rid, char *rec, int *len)
/****************************************************************************
	Copy record rid into rec. *len is the length of the text in the
	slot (i.e. without the '\0' padding).
*****************************************************************************/
{
	FRftab_ele *f;
	FRpagehdr *hdr;
	char *buf, *slot;

	if (FRinvalidFd(fd))
		FRreturnErr(SPE_FD);
	f = &FRftab[fd];
	if (rid.pagenum < 0 || rid.pagenum >= f->numPages)
		FRreturnErr(SPE_INVALIDRID);
	if (PF_GetThisPage(f->pffd, rid.pagenum, &buf) != PFE_OK)
		FRreturnErr(SPE_PF);

	hdr = (FRpagehdr *)buf;
	if (rid.slot < 0 || rid.slot >= hdr->capacity || !FRisUsed(buf, rid.slot)){
		PF_UnfixPage(f->pffd, rid.pagenum, FALSE);
		FRreturnErr(SPE_INVALIDRID);
	}
	slot = FRslotPtr(buf, hdr->capacity, f->recLen, rid.slot);
	*len = FRtextLen(slot, f->recLen);
	memcpy(rec, slot, *len);

	if (PF_UnfixPage(f->pffd, rid.pagenum, FALSE) != PFE_OK)
		FRreturnErr(SPE_PF);
	return(SPE_OK);
}

int FR_OpenScan(int fd, FRscan *scan)
{
	if (FRinvalidFd(fd))
		FRreturnErr(SPE_FD);
	scan->frfd = fd;
	scan->pagenum = -1;
	scan->slot = 0;
	return(SPE_OK);
}

int FR_ScanNext(FRscan *scan, char *rec, int *len, SPrid *rid)
{
	FRftab_ele *f;
	FRpagehdr *hdr;
	char *buf, *slot;
	int next, error;

	if (FRinvalidFd(scan->frfd))
		FRreturnErr(SPE_FD);
	f = &FRftab[scan->frfd];

	for (;;){
		if (scan->pagenum >= 0){
			hdr = (FRpagehdr *)scan->page;
			while (scan->slot < hdr->capacity){
				int s = scan->slot++;
				if (!FRisUsed(scan->page, s))
					continue;
				slot = FRslotPtr(scan->page, hdr->capacity, f->recLen, s);
				*len = FRtextLen(slot, f->recLen);
				memcpy(rec, slot, *len);
				rid->pagenum = scan->pagenum;
				rid->slot = s;
				return(SPE_OK);
			}
		}

		next = scan->pagenum + 1;
		if (next >= f->numPages)
			FRreturnErr(SPE_EOF);
		error = PF_GetThisPage(f->pffd, next, &buf);
		if (error == PFE_OK){
			memcpy(scan->page, buf, PF_PAGE_SIZE);
			PF_UnfixPage(f->pffd, next, FALSE);
		}
		else if (error == PFE_INVALIDPAGE)
			FRinitPage(scan->page, f->recLen, 0);
		else
			FRreturnErr(SPE_PF);
		scan->pagenum = next;
		scan->slot = 0;
	}
}

int FR_CloseScan(FRscan *scan)
{
	scan->pagenum = -1;
	scan->frfd = -1;
	return(SPE_OK);
}

int FR_GetSpaceInfo(int fd, FRspace *info)
{
	FRftab_ele *f;
	FRpagehdr *hdr;
	char *buf;
	int p, i, n, error;

	if (FRinvalidFd(fd))
		FRreturnErr(SPE_FD);
	f = &FRftab[fd];
	memset(info, 0, sizeof(FRspace));
	info->recsPerPage = f->capacity;

	for (p = 0; p < f->numPages; p++){
		error = PF_GetThisPage(f->pffd, p, &buf);
		if (error == PFE_INVALIDPAGE)
			continue;
		if (error != PFE_OK)
			FRreturnErr(SPE_PF);
		hdr = (FRpagehdr *)buf;
		info->numPages++;
		info->numRecs += hdr->numRecs;
		for (i = 0; i < hdr->capacity; i++){
			if (!FRisUsed(buf, i))
				continue;
			n = FRtextLen(FRslotPtr(buf, hdr->capacity, f->recLen, i), f->recLen);
			info->dataBytes += n;
			info->paddingBytes += f->recLen - n;
		}
		info->emptySlotBytes += (long)(hdr->capacity - hdr->numRecs) * f->recLen;
		info->overheadBytes += FR_HDR_SIZE + FRbitmapBytes(hdr->capacity);
		info->tailBytes += PF_PAGE_SIZE - FR_HDR_SIZE
			- FRbitmapBytes(hdr->capacity) - hdr->capacity * f->recLen;
		PF_UnfixPage(f->pffd, p, FALSE);
	}
	return(SPE_OK);
}
