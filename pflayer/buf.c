/* buf.c: buffer management routines. The interface routines are:
PFbufGet(), PFbufUnfix(), PFbufAlloc(), PFbufReleaseFile(), PFbufUsed() and
PFbufPrint()

Changes for assignment 1:
	- pool size can be set at run time (PFbufSetSize)
	- LRU or MRU replacement, chosen per file at open time
	- statistics per file and for the whole layer

Used list: head = most recently used, tail = least recently used.
LRU picks from the tail, MRU from the head (same file only). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "pf.h"
#include "pftypes.h"

static int PFnumbpage = 0;	/* # of buffer pages in memory */
static PFbpage *PFfirstbpage= NULL;	/* ptr to first buffer page, or NULL */
static PFbpage *PFlastbpage = NULL;	/* ptr to last buffer page, or NULL */
static PFbpage *PFfreebpage= NULL;	/* list of free buffer pages */

static int PFmaxbufs = PF_MAX_BUFS;	/* current size of the buffer pool */

static int PFstrategy[PF_FTAB_SIZE];	/* replacement strategy of each fd */

static PFstats PFfilestats[PF_FTAB_SIZE]; /* statistics of each fd */
static PFstats PFtotalstats;		/* statistics of the whole layer */

/* bump one statistics counter of file fd and of the total */
#define PFstatInc(fd,field) { \
	if ((fd) >= 0 && (fd) < PF_FTAB_SIZE) PFfilestats[fd].field++; \
	PFtotalstats.field++; }

static void PFbufInsertFree(bpage)
PFbpage *bpage;
/****************************************************************************
SPECIFICATIONS:
	Insert the buffer page pointed by "bpage" into the free list.

AUTHOR: clc
*****************************************************************************/
{
	bpage->nextpage = PFfreebpage;
	PFfreebpage = bpage;
}


static void PFbufLinkHead(bpage)
PFbpage *bpage;		/* pointer to buffer page to be linked */
/****************************************************************************
SPECIFICATIONS:

	Link the buffer page pointed by "bpage" as the head
	of the used buffer list. No other field of bpage is modified.

AUTHOR: clc

RETURN VALUE:
	none.

GLOBAL VARIABLES MODIFIED:
	PFfirstbpage, PFlastbpage.

*****************************************************************************/
{

	bpage->nextpage = PFfirstbpage;
	bpage->prevpage = NULL;
	if (PFfirstbpage != NULL)
		PFfirstbpage->prevpage = bpage;
	PFfirstbpage = bpage;
	if (PFlastbpage == NULL)
		PFlastbpage = bpage;
}

void PFbufUnlink(bpage)
PFbpage *bpage;		/* buffer page to be unlinked from the used list */
/****************************************************************************
SPECIFICATIONS:
	Unlink the page pointed by bpage from the buffer list. Assume
	that bpage is a valid pointer.  Set the "prevpage" and "nextpage"
	fields to NULL. The caller is responsible to either place
	the unlinked page into the free list, or insert it back
	into the used list.

AUTHOR: clc

RETURN VALUE:
	none

GLOBAL VARIABLES MODIFIED:
	PFfirstbpage,PFlastbpage.
*****************************************************************************/
{

	if (PFfirstbpage == bpage)
		PFfirstbpage = bpage->nextpage;

	if (PFlastbpage == bpage)
		PFlastbpage = bpage->prevpage;

	if (bpage->nextpage != NULL)
		bpage->nextpage->prevpage = bpage->prevpage;

	if (bpage->prevpage != NULL)
		bpage->prevpage->nextpage = bpage->nextpage;

	bpage->prevpage = bpage->nextpage = NULL;

}


static PFbpage *PFbufChooseVictim(fd)
int fd;		/* file that needs a buffer */
/****************************************************************************
SPECIFICATIONS:
	Choose a page to be replaced, according to the replacement
	strategy of file "fd". Only unfixed pages can be chosen.

RETURN VALUE:
	pointer to the victim, or NULL if all the pages are fixed.
*****************************************************************************/
{
PFbpage *tbpage;

	if (fd >= 0 && fd < PF_FTAB_SIZE && PFstrategy[fd] == PF_MRU){
		/* MRU: most recently used unfixed page of the same file,
		so a scan doesn't throw out pages of other files (index) */
		for (tbpage=PFfirstbpage;tbpage!=NULL;tbpage=tbpage->nextpage)
			if (!tbpage->fixed && tbpage->fd == fd)
				return(tbpage);
		/* no page of this file can be replaced: fall back to LRU */
	}

	/* LRU: start from the least recently used end */
	for (tbpage=PFlastbpage;tbpage!=NULL;tbpage=tbpage->prevpage)
		if (!tbpage->fixed)
			return(tbpage);
	return(NULL);
}


static PFbufInternalAlloc(fd,bpage,writefcn)
int fd;			/* file for which the buffer is needed */
PFbpage **bpage;	/* pointer to pointer to buffer bpage to be allocated*/
int (*writefcn)();
/****************************************************************************
SPECIFICATIONS:
	Allocate a buffer page and set *bpage to point to it. *bpage
	is set to NULL if one can not be allocated.
	The "nextpage" and "prevpage" fields of *bpage are linked as
	the head of the list of used buffers.All the other fields are undefined.
	writefcn() is used to write pages. (See PFbufGet()).

ALGORITHM:
	If there is something on the free list, then use it.
	If free list is empty, and there are less than PFmaxbufs
	number of pages allocated, then malloc() one.
	Otherwise, choose a victim to write out (using the replacement
	strategy of file fd), and then use that page as the page to be used.
	If a victim cannot be chosen (because all the pages are fixed),
	then return error.

AUTHOR: clc

RETURN VALUE:

	PFE_OK	if no error.
	PF_NOMEM	if no memory.
	PF_NOBUF	if no buffer space left because all pages are fixed.

GLOBAL VARIABLES MODIFIED:
	PFnumbpage, PFfirstbpage, PFlastbpage, PFfreebpage
*****************************************************************************/
{
PFbpage *tbpage;	/* temporary pointer to buffer page */
int error;		/* error value returned*/

	/* Set *bpage to the buffer page to be returned */
	if (PFfreebpage != NULL){
		/* Free list not empty, use the one from the free list. */
		*bpage = PFfreebpage;
		PFfreebpage = (*bpage)->nextpage;
	}
	else if (PFnumbpage < PFmaxbufs){
		/* We have not reached max buffer limit, so
		malloc() a new one */
		if ((*bpage=(PFbpage *)malloc(sizeof(PFbpage)))==NULL){
			/* no mem */
			*bpage = NULL;
			PFerrno = PFE_NOMEM;
			return(PFerrno);
		}
		/* increment # of pages allocated */
		PFnumbpage++;
	}
	else {
		/* we have reached max buffer limit */
		/* choose a victim from the buffer*/

		*bpage = NULL;		/* set initial return value */

		if ((tbpage = PFbufChooseVictim(fd)) == NULL){
			/* couldn't find a free page */
			PFerrno = PFE_NOBUF;
			return(PFerrno);
		}

		/* write out the dirty page */
		if (tbpage->dirty){
			if ((error=(*writefcn)(tbpage->fd,
				tbpage->page,&tbpage->fpage))!= PFE_OK)
				return(error);
			/* the write is charged to the file that owns the page */
			PFstatInc(tbpage->fd,physicalWrites);
		}
		tbpage->dirty = FALSE;

		/* unlink from hash table */
		if ((error=PFhashDelete(tbpage->fd,tbpage->page))!= PFE_OK)
			return(error);

		/* unlink from buffer list */
		PFbufUnlink(tbpage);

		*bpage = tbpage;

	}

	/* Link the page as the head of the used list */
	PFbufLinkHead(*bpage);
	return(PFE_OK);
}


/************************* Interface to the Outside World ****************/

PFbufGet(fd,pagenum,fpage,readfcn,writefcn)
int fd;	/* file descriptor */
int pagenum;	/* page number */
PFfpage **fpage;	/* pointer to pointer to file page */
int (*readfcn)();	/* function to read a page */
int (*writefcn)();	/* function to write a page */
/****************************************************************************
SPECIFICATIONS:
	Get a page whose number is "pagenum" from the file pointed
	by "fd". Set *fpage to point to the data for that page.
	This function requires two functions:
		readfcn(fd,pagenum,fpage)
		int fd;
		int pagenum;
		PFfpage *fpage;
	which will read one page whose number is "pagenum" from the file "fd"
	into the buffer area pointed by "fpage".
		writefcn(fd,pagenum,fpage)
		int fd;
		in pagenum;
		PFpage *fpage;
	which will write one page into the file.
	It is an error to read a page already fixed in the buffer.

RETURN VALUE:
	PFE_OK	if no error.
	PF error code if error.
	If error code is PFE_PAGEFIXED, *fpage is still set to point to the buffer
	page of the page in memory.

GLOBAL VARIABLES MODIFIED:
*****************************************************************************/
{
PFbpage *bpage;	/* pointer to buffer */
int error;

	if ((bpage=PFhashFind(fd,pagenum)) == NULL){
		/* page not in buffer. */

		/* allocate an empty page */
		if ((error=PFbufInternalAlloc(fd,&bpage,writefcn))!= PFE_OK){
			/* error */
			*fpage = NULL;
			return(error);
		}

		/* read the page */
		if ((error=(*readfcn)(fd,pagenum,&bpage->fpage))!= PFE_OK){
			/* error reading the page. put buffer back into
			the free list, and return gracefully */
			PFbufUnlink(bpage);
			PFbufInsertFree(bpage);
			*fpage = NULL;
			return(error);
		}

		/* insert new page into hash table */
		if ((error=PFhashInsert(fd,pagenum,bpage))!=PFE_OK){
			/* failed to insert into hash table */
			/* put page into free list */
			PFbufUnlink(bpage);
			PFbufInsertFree(bpage);
			return(error);
		}

		/* set the fields for this page*/
		bpage->fd = fd;
		bpage->page = pagenum;
		bpage->dirty = FALSE;

		/* page had to be read from the disk */
		PFstatInc(fd,physicalReads);
		PFstatInc(fd,bufferMisses);
	}
	else if (bpage->fixed){
		/* page already in memory, and is fixed, so we can't
		get it again. */
		*fpage = &bpage->fpage;
		PFerrno = PFE_PAGEFIXED;
		return(PFerrno);
	}
	else {
		/* page was found in the pool */
		PFstatInc(fd,bufferHits);
	}

	/* Fix the page in the buffer then return*/
	bpage->fixed = TRUE;
	bpage->written = FALSE;
	PFstatInc(fd,logicalReads);
	*fpage = &bpage->fpage;
	return(PFE_OK);
}

PFbufUnfix(fd,pagenum,dirty)
int fd;		/* file descriptor */
int pagenum;	/* page number */
int dirty;	/* TRUE if page is dirty */
/****************************************************************************
SPECIFICATIONS:
	Unfix the file page whose number is "pagenum" from the buffer.
	If dirty is TRUE, then mark the buffer as having been modified.
	Otherwise, the dirty flag is left unchanged.

AUTHOR: clc

RETURN VALUE:
	PFE_OK if no error.
	PF error codes if error occurs.

*****************************************************************************/
{
PFbpage *bpage;

	if ((bpage= PFhashFind(fd,pagenum))==NULL){
		/* page not in buffer */
		PFerrno = PFE_PAGENOTINBUF;
		return(PFerrno);
	}

	if (!bpage->fixed){
		/* page already unfixed */
		PFerrno = PFE_PAGEUNFIXED;
		return(PFerrno);
	}

	if (dirty)
		/* mark this page dirty */
		bpage->dirty = TRUE;

	/* count one logical write if the page was changed while fixed */
	if (dirty || bpage->written)
		PFstatInc(fd,logicalWrites);
	bpage->written = FALSE;

	/* unfix the page */
	bpage->fixed = FALSE;

	/* unlink this page */
	PFbufUnlink(bpage);

	/* insert it as head of linked list to make it most recently used*/
	PFbufLinkHead(bpage);

	return(PFE_OK);
}

PFbufAlloc(fd,pagenum,fpage,writefcn)
int fd;		/* file descriptor */
int pagenum;	/* page number */
PFfpage **fpage;	/* pointer to file page */
int (*writefcn)();
/****************************************************************************
SPECIFICATIONS:
	Allocate a buffer and mark it belonging to page "pagenum"
	of file "fd".  Set *fpage to point to the buffer data.
	The function "writefcn" is used to write out pages. (See PFbufGet()).

AUTHOR: clc

RETURN VALUE:
	PFE_OK if successful.
	PF error codes if unsuccessful
*****************************************************************************/
{
PFbpage *bpage;
int error;

	*fpage = NULL;	/* initial value of fpage */

	if ((bpage=PFhashFind(fd,pagenum))!= NULL){
		/* page already in buffer*/
		PFerrno = PFE_PAGEINBUF;
		return(PFerrno);
	}

	if ((error=PFbufInternalAlloc(fd,&bpage,writefcn))!= PFE_OK)
		/* can't get any buffer */
		return(error);

	/* put ourselves into the hash table */
	if ((error=PFhashInsert(fd,pagenum,bpage))!= PFE_OK){
		/* can't insert into the hash table */
		/* unlink bpage, and put it into the free list */
		PFbufUnlink(bpage);
		PFbufInsertFree(bpage);
		return(error);
	}

	/* init the fields of bpage and return */
	bpage->fd = fd;
	bpage->page = pagenum;
	bpage->fixed = TRUE;
	bpage->dirty = FALSE;
	bpage->written = FALSE;
	PFstatInc(fd,pagesAllocated);

	*fpage = &bpage->fpage;
	return(PFE_OK);
}


PFbufReleaseFile(fd,writefcn)
int fd;		/* file descriptor */
int (*writefcn)();	/* function to write a page of file */
/****************************************************************************
SPECIFICATIONS:
	Release all pages of file "fd" from the buffer and
	put them into the free list

AUTHOR: clc

RETURN VALUE:
	PFE_OK if no error.
	PF error code if error.

IMPLEMENTATION NOTES:
	A linear search of the buffer is performed.
	A better method is not needed because # of buffers are small.
*****************************************************************************/
{
PFbpage *bpage;	/* ptr to buffer pages to search */
PFbpage *temppage;
int error;		/* error code */

	/* Do linear scan of the buffer to find pages belonging to the file */
	bpage = PFfirstbpage;
	while (bpage != NULL){
		if (bpage->fd == fd){
			/* The file descriptor matches*/
			if (bpage->fixed){
				PFerrno = PFE_PAGEFIXED;
				return(PFerrno);
			}

			/* write out dirty page */
			if (bpage->dirty){
				if ((error=(*writefcn)(fd,bpage->page,
						&bpage->fpage))!= PFE_OK)
					/* error writing file */
					return(error);
				PFstatInc(fd,physicalWrites);
			}
			bpage->dirty = FALSE;

			/* get rid of it from the hash table */
			if ((error=PFhashDelete(fd,bpage->page))!= PFE_OK){
				/* internal error */
				printf("Internal error:PFbufReleaseFile()\n");
				exit(1);
			}

			/* put the page into free list */
			temppage = bpage;
			bpage = bpage->nextpage;
			PFbufUnlink(temppage);
			PFbufInsertFree(temppage);

		}
		else	bpage = bpage->nextpage;
	}
	return(PFE_OK);
}


PFbufUsed(fd,pagenum)
int fd;		/* file descriptor */
int pagenum;	/* page number */
/****************************************************************************
SPECIFICATIONS:
	Mark page numbered "pagenum" of file descriptor "fd" as used.
	The page must be fixed in the buffer. Make this page most
	recently used.

AUTHOR: clc

RETURN VALUE: PF error codes.

*****************************************************************************/
{
PFbpage *bpage;	/* pointer to the bpage we are looking for */

	/* Find page in the buffer */
	if ((bpage=PFhashFind(fd,pagenum))==NULL){
		/* page not in the buffer */
		PFerrno = PFE_PAGENOTINBUF;
		return(PFerrno);
	}

	if (!(bpage->fixed)){
		/* page not fixed */
		PFerrno = PFE_PAGEUNFIXED;
		return(PFerrno);
	}

	/* mark this page dirty */
	bpage->dirty = TRUE;
	bpage->written = TRUE;

	/* make this page head of the list of buffers*/
	PFbufUnlink(bpage);
	PFbufLinkHead(bpage);

	return(PFE_OK);
}

void PFbufPrint()
/****************************************************************************
SPECIFICATIONS:
	Print the current page buffers.

AUTHOR: clc

*****************************************************************************/
{
PFbpage *bpage;

	printf("buffer content:\n");
	if (PFfirstbpage == NULL)
		printf("empty\n");
	else {
		printf("fd\tpage\tfixed\tdirty\tfpage\n");
		for(bpage = PFfirstbpage; bpage != NULL; bpage= bpage->nextpage)
			printf("%d\t%d\t%d\t%d\t%p\n",
				bpage->fd,bpage->page,(int)bpage->fixed,
				(int)bpage->dirty,(void *)&bpage->fpage);
	}
}


/*************** Replacement strategy, pool size and statistics ***********/

PFbufSetStrategy(fd,strategy)
int fd;		/* file descriptor */
int strategy;	/* PF_LRU or PF_MRU */
/****************************************************************************
SPECIFICATIONS:
	Set the page replacement strategy used when file "fd" needs a
	buffer. Called from PF_OpenFileStrategy().

RETURN VALUE:
	PFE_OK, or PFE_FD / PFE_BADSTRATEGY.
*****************************************************************************/
{
	if (fd < 0 || fd >= PF_FTAB_SIZE){
		PFerrno = PFE_FD;
		return(PFerrno);
	}
	if (strategy != PF_LRU && strategy != PF_MRU){
		PFerrno = PFE_BADSTRATEGY;
		return(PFerrno);
	}
	PFstrategy[fd] = strategy;
	return(PFE_OK);
}

PFbufSetSize(nbufs)
int nbufs;	/* new number of buffer pages */
/****************************************************************************
SPECIFICATIONS:
	Change the size of the buffer pool. Growing the pool is always
	fine. Shrinking is only allowed if the pages that are currently
	on the used list still fit in the smaller pool. Extra buffers
	lying on the free list are given back with free().

RETURN VALUE:
	PFE_OK, or PFE_BUFSIZE.
*****************************************************************************/
{
PFbpage *bpage;
int used;	/* # of buffers on the used list */

	if (nbufs < 1){
		PFerrno = PFE_BUFSIZE;
		return(PFerrno);
	}

	used = 0;
	for (bpage = PFfirstbpage; bpage != NULL; bpage = bpage->nextpage)
		used++;
	if (used > nbufs){
		/* can't throw away pages that are in use */
		PFerrno = PFE_BUFSIZE;
		return(PFerrno);
	}

	/* free unused buffers until PFnumbpage <= nbufs */
	while (PFnumbpage > nbufs && PFfreebpage != NULL){
		bpage = PFfreebpage;
		PFfreebpage = bpage->nextpage;
		free((char *)bpage);
		PFnumbpage--;
	}

	PFmaxbufs = nbufs;
	return(PFE_OK);
}

PFbufGetSize()
/****************************************************************************
SPECIFICATIONS:
	Return the current size of the buffer pool.
*****************************************************************************/
{
	return(PFmaxbufs);
}

PFbufGetStats(fd,stats)
int fd;
PFstats *stats;
/****************************************************************************
SPECIFICATIONS:
	Copy the statistics of file "fd" into *stats. This still works
	right after the file is closed (so the writes done while flushing
	the file are included), until the same fd is handed out again.
*****************************************************************************/
{
	if (fd < 0 || fd >= PF_FTAB_SIZE){
		PFerrno = PFE_FD;
		return(PFerrno);
	}
	*stats = PFfilestats[fd];
	return(PFE_OK);
}

PFbufResetStats(fd)
int fd;
/****************************************************************************
SPECIFICATIONS:
	Set all the statistics of file "fd" to zero.
*****************************************************************************/
{
	if (fd < 0 || fd >= PF_FTAB_SIZE){
		PFerrno = PFE_FD;
		return(PFerrno);
	}
	memset((char *)&PFfilestats[fd],0,sizeof(PFstats));
	return(PFE_OK);
}

void PFbufGetTotalStats(stats)
PFstats *stats;
/****************************************************************************
SPECIFICATIONS:
	Copy the statistics of the whole PF layer into *stats.
*****************************************************************************/
{
	*stats = PFtotalstats;
}

void PFbufResetTotalStats()
/****************************************************************************
SPECIFICATIONS:
	Set the statistics of the whole PF layer to zero.
*****************************************************************************/
{
	memset((char *)&PFtotalstats,0,sizeof(PFstats));
}
