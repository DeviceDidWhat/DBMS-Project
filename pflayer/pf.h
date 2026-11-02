/* pf.h: externs and error codes for Paged File Interface*/
#ifndef PF_H
#define PF_H

#ifndef TRUE
#define TRUE 1
#endif
#ifndef FALSE
#define FALSE 0
#endif

/************** Error Codes *********************************/
#define PFE_OK		0	/* OK */
#define PFE_NOMEM	-1	/* no memory */
#define PFE_NOBUF	-2	/* no buffer space */
#define PFE_PAGEFIXED 	-3	/* page already fixed in buffer */
#define PFE_PAGENOTINBUF -4	/* page to be unfixed is not in the buffer */
#define PFE_UNIX	-5	/* unix error */
#define PFE_INCOMPLETEREAD -6	/* incomplete read of page from file */
#define PFE_INCOMPLETEWRITE -7	/* incomplete write of page to file */
#define PFE_HDRREAD	-8	/* incomplete read of header from file */
#define PFE_HDRWRITE	-9	/* incomplte write of header to file */
#define PFE_INVALIDPAGE -10	/* invalid page number */
#define PFE_FILEOPEN	-11	/* file already open */
#define	PFE_FTABFULL	-12	/* file table is full */
#define PFE_FD		-13	/* invalid file descriptor */
#define PFE_EOF		-14	/* end of file */
#define PFE_PAGEFREE	-15	/* page already free */
#define PFE_PAGEUNFIXED	-16	/* page already unfixed */

/* Internal error: please report to the TA */
#define PFE_PAGEINBUF	-17	/* new page to be allocated already in buffer */
#define PFE_HASHNOTFOUND -18	/* hash table entry not found */
#define PFE_HASHPAGEEXIST -19	/* page already exist in hash table */

/* added for the buffer manager changes (assignment 1) */
#define PFE_BADSTRATEGY	-20	/* unknown page replacement strategy */
#define PFE_BUFSIZE	-21	/* invalid buffer pool size, or pool in use */


/* page size */
#define PF_PAGE_SIZE	4096

/* page replacement strategies, given per file at open time
(PF_OpenFile uses the default one, see PF_SetDefaultStrategy) */
#define PF_LRU		0	/* evict least recently used unfixed page */
#define PF_MRU		1	/* evict most recently used unfixed page */

/* buffer statistics, kept per open file and for the whole layer */
typedef struct PFstats {
	long logicalReads;	/* page fixes */
	long logicalWrites;	/* unfixes of modified pages */
	long physicalReads;	/* pages read from the file */
	long physicalWrites;	/* pages written to the file */
	long bufferHits;	/* page was in the pool */
	long bufferMisses;	/* page had to be read */
	long pagesAllocated;	/* PF_AllocPage calls */
} PFstats;

/* externs from the PF layer */
extern int PFerrno;		/* error number of last error */
extern void PF_Init();
extern void PF_PrintError();
extern int PF_CreateFile(), PF_DestroyFile(), PF_OpenFile(), PF_CloseFile();
extern int PF_GetFirstPage(), PF_GetNextPage(), PF_GetThisPage();
extern int PF_AllocPage(), PF_DisposePage(), PF_UnfixPage();

/* new interface routines for buffering and statistics */
extern int PF_OpenFileStrategy(char *fname, int strategy);
extern int PF_SetDefaultStrategy(int strategy);
extern int PF_SetBufPoolSize(int nbufs);
extern int PF_GetBufPoolSize(void);
extern int PF_MarkDirty(int fd, int pagenum);
extern int PF_GetNumPages(int fd);
extern int PF_GetStats(int fd, PFstats *stats);
extern int PF_ResetStats(int fd);
extern void PF_GetTotalStats(PFstats *stats);
extern void PF_ResetTotalStats(void);
extern char *PF_StrategyName(int strategy);

#endif
