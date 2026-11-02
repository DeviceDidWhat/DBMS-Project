/* ambulk.c: bottom up bulk loading of a B+ tree, for sorted input.

Leaves are filled left to right and linked, then the (first key, page)
of every leaf is used to build the level above, and so on up to the root.
Page formats are the same as in aminsert.c so the normal AM routines
work on the tree afterwards.

Root must be page 0 (AM_Search starts there) and GetLeftPageNum() in
amscan.c expects the leftmost leaf at page 2, so page 1 is kept free
during the load and given back at the end.

Duplicate keys go into one leaf entry with a recId list. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "pf.h"
#include "am.h"
#include "ambulk.h"

#define AMB_NODE_SIZE	(AM_si + AM_ss)	/* recId list node: recId, next */

/* state of the bulk load in progress */
static struct {
	int active;		/* TRUE between Begin and End */
	int fileDesc;
	char attrType;
	int attrLength;
	short maxKeys;		/* value stored in page headers */
	int leafLimit;		/* max keys we put in one leaf */
	int intLimit;		/* max keys we put in one internal node */

	/* leaf being filled */
	int leafPage;		/* page number, or -1 before the first leaf */
	char *leafBuf;
	AM_LEAFHEADER leafHdr;

	/* entries with the same key, waiting to be written */
	int haveGroup;
	char groupKey[AM_MAXATTRLENGTH];
	int *groupRids;
	int groupCount, groupMax;

	/* (first key, page) of every node of the level being built */
	char *levelKeys;
	int *levelPages;
	int levelCount, levelMax;
} AMB;


/* add (key, page) to the list of nodes of the current level */
static int AMBaddToLevel(char *key, int page)
{
	if (AMB.levelCount == AMB.levelMax){
		int newmax = (AMB.levelMax == 0) ? 256 : 2 * AMB.levelMax;
		char *k = realloc(AMB.levelKeys, (size_t)newmax * AMB.attrLength);
		int *p = realloc(AMB.levelPages, newmax * sizeof(int));
		if (k == NULL || p == NULL){
			if (k != NULL) AMB.levelKeys = k;
			if (p != NULL) AMB.levelPages = p;
			return(AME_INTERROR);
		}
		AMB.levelKeys = k;
		AMB.levelPages = p;
		AMB.levelMax = newmax;
	}
	memcpy(AMB.levelKeys + (size_t)AMB.levelCount * AMB.attrLength,
		key, AMB.attrLength);
	AMB.levelPages[AMB.levelCount++] = page;
	return(AME_OK);
}

/* allocate a new leaf page, set up its header in AMB.leafHdr */
static int AMBnewLeaf(char *firstKey)
{
	int errVal;

	errVal = PF_AllocPage(AMB.fileDesc, &AMB.leafPage, &AMB.leafBuf);
	AM_Check;

	AMB.leafHdr.pageType = 'l';
	AMB.leafHdr.nextLeafPage = AM_NULL_PAGE;
	AMB.leafHdr.recIdPtr = PF_PAGE_SIZE;
	AMB.leafHdr.keyPtr = AM_sl;
	AMB.leafHdr.freeListPtr = AM_NULL;
	AMB.leafHdr.numinfreeList = 0;
	AMB.leafHdr.attrLength = AMB.attrLength;
	AMB.leafHdr.numKeys = 0;
	AMB.leafHdr.maxKeys = AMB.maxKeys;

	return(AMBaddToLevel(firstKey, AMB.leafPage));
}

/* write the header of the current leaf and unfix it */
static int AMBcloseLeaf(int nextPage)
{
	int errVal;

	AMB.leafHdr.nextLeafPage = nextPage;
	memcpy(AMB.leafBuf, &AMB.leafHdr, AM_sl);
	errVal = PF_UnfixPage(AMB.fileDesc, AMB.leafPage, TRUE);
	AM_Check;
	return(AME_OK);
}

/* write the pending group of equal keys into the current leaf,
starting a new leaf if it does not fit */
static int AMBflushGroup(void)
{
	int recSize = AMB.attrLength + AM_ss;
	int need = recSize + AMB.groupCount * AMB_NODE_SIZE;
	int oldPage, err, j;
	short next, ptr;

	if (need > PF_PAGE_SIZE - (int)AM_sl)
		return(AME_TOOMANYDUPS);

	if (AMB.leafPage < 0){
		/* very first leaf */
		if ((err = AMBnewLeaf(AMB.groupKey)) != AME_OK)
			return(err);
	}
	else if (AMB.leafHdr.numKeys >= AMB.leafLimit ||
		 AMB.leafHdr.recIdPtr - AMB.leafHdr.keyPtr < need){
		/* leaf is full (or filled up to the fill factor) */
		oldPage = AMB.leafPage;
		{
			/* old leaf still fixed, link it to the new one */
			char *oldBuf = AMB.leafBuf;
			AM_LEAFHEADER oldHdr = AMB.leafHdr;

			if ((err = AMBnewLeaf(AMB.groupKey)) != AME_OK)
				return(err);
			oldHdr.nextLeafPage = AMB.leafPage;
			memcpy(oldBuf, &oldHdr, AM_sl);
			if (PF_UnfixPage(AMB.fileDesc, oldPage, TRUE) != PFE_OK){
				AM_Errno = AME_PF;
				return(AME_PF);
			}
		}
	}

	/* recId list grows from the end of the page (as in aminsert.c),
	written backwards so each node points to the next one */
	next = AM_NULL;
	for (j = AMB.groupCount - 1; j >= 0; j--){
		AMB.leafHdr.recIdPtr -= AMB_NODE_SIZE;
		ptr = AMB.leafHdr.recIdPtr;
		memcpy(AMB.leafBuf + ptr, &AMB.groupRids[j], AM_si);
		memcpy(AMB.leafBuf + ptr + AM_si, &next, AM_ss);
		next = ptr;
	}

	/* key followed by the head of its recId list */
	memcpy(AMB.leafBuf + AMB.leafHdr.keyPtr, AMB.groupKey, AMB.attrLength);
	memcpy(AMB.leafBuf + AMB.leafHdr.keyPtr + AMB.attrLength, &next, AM_ss);
	AMB.leafHdr.keyPtr += recSize;
	AMB.leafHdr.numKeys++;

	AMB.groupCount = 0;
	AMB.haveGroup = FALSE;
	return(AME_OK);
}

/* fill an internal node page from children first .. first+n-1 */
static void AMBfillIntNode(char *pageBuf, int first, int n)
{
	AM_INTHEADER head;
	int recSize = AMB.attrLength + AM_si;
	int j;

	memset(pageBuf, 0, PF_PAGE_SIZE);
	head.pageType = 'i';
	head.numKeys = n - 1;
	head.maxKeys = AMB.maxKeys;
	head.attrLength = AMB.attrLength;
	memcpy(pageBuf, &head, AM_sint);

	/* child0, key1, child1, key2, child2, ... */
	memcpy(pageBuf + AM_sint, &AMB.levelPages[first], AM_si);
	for (j = 1; j < n; j++){
		memcpy(pageBuf + AM_sint + AM_si + (j - 1) * recSize,
			AMB.levelKeys + (size_t)(first + j) * AMB.attrLength,
			AMB.attrLength);
		memcpy(pageBuf + AM_sint + j * recSize,
			&AMB.levelPages[first + j], AM_si);
	}
}

/* copy page "from" into page 0 (the root) */
static int AMBcopyToRoot(int from)
{
	char temp[PF_PAGE_SIZE];
	char *pageBuf;
	int errVal;

	errVal = PF_GetThisPage(AMB.fileDesc, from, &pageBuf);
	AM_Check;
	memcpy(temp, pageBuf, PF_PAGE_SIZE);
	errVal = PF_UnfixPage(AMB.fileDesc, from, FALSE);
	AM_Check;

	errVal = PF_GetThisPage(AMB.fileDesc, 0, &pageBuf);
	AM_Check;
	memcpy(pageBuf, temp, PF_PAGE_SIZE);
	errVal = PF_UnfixPage(AMB.fileDesc, 0, TRUE);
	AM_Check;
	return(AME_OK);
}

static void AMBcleanup(void)
{
	free(AMB.groupRids);
	free(AMB.levelKeys);
	free(AMB.levelPages);
	memset(&AMB, 0, sizeof(AMB));
}


int AM_BulkLoadBegin(int fileDesc, char attrType, int attrLength, double fillFactor)
/****************************************************************************
	Start bulk loading the index open as "fileDesc". The index must
	have just been created by AM_CreateIndex (one empty root page).
	fillFactor (0..1] is how full leaves and internal nodes are made;
	1.0 packs them completely.
*****************************************************************************/
{
	int maxKeys, leafCap, errVal, pagenum;
	char *pageBuf;

	if (AMB.active){
		AM_Errno = AME_BULKSTATE;
		return(AME_BULKSTATE);
	}
	if (attrType != 'c' && attrType != 'i' && attrType != 'f'){
		AM_Errno = AME_INVALIDATTRTYPE;
		return(AME_INVALIDATTRTYPE);
	}
	if (attrLength < 1 || attrLength > 255 ||
			(attrType != 'c' && attrLength != 4)){
		AM_Errno = AME_INVALIDATTRLENGTH;
		return(AME_INVALIDATTRLENGTH);
	}
	if (PF_GetNumPages(fileDesc) != 1){
		AM_Errno = AME_NOTEMPTY;
		return(AME_NOTEMPTY);
	}
	if (fillFactor <= 0.0 || fillFactor > 1.0)
		fillFactor = 1.0;

	memset(&AMB, 0, sizeof(AMB));
	AMB.fileDesc = fileDesc;
	AMB.attrType = attrType;
	AMB.attrLength = attrLength;
	AMB.leafPage = -1;

	/* same maxKeys as AM_CreateIndex: what fits in an internal node,
	rounded down to an even number */
	maxKeys = (PF_PAGE_SIZE - AM_sint - AM_si) / (AM_si + attrLength);
	if (maxKeys % 2 != 0)
		maxKeys--;
	AMB.maxKeys = maxKeys;

	/* keys with one recId each that fit in a leaf */
	leafCap = (PF_PAGE_SIZE - AM_sl) / (attrLength + AM_ss + AMB_NODE_SIZE);
	AMB.leafLimit = (int)(leafCap * fillFactor);
	if (AMB.leafLimit < 1)
		AMB.leafLimit = 1;
	AMB.intLimit = (int)(maxKeys * fillFactor);
	if (AMB.intLimit < 2)
		AMB.intLimit = 2;
	if (AMB.intLimit > maxKeys)
		AMB.intLimit = maxKeys;

	AMB.groupMax = 16;
	AMB.groupRids = (int *)malloc(AMB.groupMax * sizeof(int));
	if (AMB.groupRids == NULL){
		AMBcleanup();
		AM_Errno = AME_INTERROR;
		return(AME_INTERROR);
	}

	/* reserve page 1 so that the first leaf becomes page 2 */
	errVal = PF_AllocPage(fileDesc, &pagenum, &pageBuf);
	if (errVal != PFE_OK){
		AMBcleanup();
		AM_Errno = AME_PF;
		return(AME_PF);
	}
	errVal = PF_UnfixPage(fileDesc, pagenum, TRUE);
	AM_Check;

	AMB.active = TRUE;
	return(AME_OK);
}


int AM_BulkLoadAdd(char *value, int recId)
/****************************************************************************
	Add one (key, recId) pair. Keys must come in non-decreasing order.
*****************************************************************************/
{
	int cmp, err;

	if (!AMB.active){
		AM_Errno = AME_BULKSTATE;
		return(AME_BULKSTATE);
	}
	if (value == NULL){
		AM_Errno = AME_INVALIDVALUE;
		return(AME_INVALIDVALUE);
	}

	if (AMB.haveGroup){
		/* AM_Compare gives the sign of (value - groupKey) */
		cmp = AM_Compare(AMB.groupKey, AMB.attrType, AMB.attrLength, value);
		if (cmp < 0){
			AM_Errno = AME_NOTSORTED;
			return(AME_NOTSORTED);
		}
		if (cmp > 0 && (err = AMBflushGroup()) != AME_OK){
			AM_Errno = err;
			return(err);
		}
	}

	if (!AMB.haveGroup){
		memcpy(AMB.groupKey, value, AMB.attrLength);
		AMB.haveGroup = TRUE;
		AMB.groupCount = 0;
	}

	if (AMB.groupCount == AMB.groupMax){
		int *g = realloc(AMB.groupRids, 2 * AMB.groupMax * sizeof(int));
		if (g == NULL){
			AM_Errno = AME_INTERROR;
			return(AME_INTERROR);
		}
		AMB.groupRids = g;
		AMB.groupMax *= 2;
	}
	AMB.groupRids[AMB.groupCount++] = recId;
	return(AME_OK);
}


int AM_BulkLoadEnd(void)
/****************************************************************************
	Write the last leaf and build the internal levels on top of the
	leaves. The file stays open.
*****************************************************************************/
{
	int err, errVal, count, nodes, base, extra, i, first, n, pagenum;
	char *pageBuf;
	char *newKeys;
	int *newPages;

	if (!AMB.active){
		AM_Errno = AME_BULKSTATE;
		return(AME_BULKSTATE);
	}

	if (AMB.haveGroup && (err = AMBflushGroup()) != AME_OK){
		AMBcleanup();
		AM_Errno = err;
		return(err);
	}

	if (AMB.leafPage < 0){
		/* nothing was added: the empty root leaf stays as it is */
		PF_DisposePage(AMB.fileDesc, 1);
		AMBcleanup();
		return(AME_OK);
	}

	if ((err = AMBcloseLeaf(AM_NULL_PAGE)) != AME_OK){
		AMBcleanup();
		return(err);
	}

	if (AMB.levelCount == 1){
		/* everything fit in one leaf: it becomes the root */
		if ((err = AMBcopyToRoot(AMB.leafPage)) != AME_OK){
			AMBcleanup();
			return(err);
		}
		PF_DisposePage(AMB.fileDesc, AMB.leafPage);
		PF_DisposePage(AMB.fileDesc, 1);
		AMBcleanup();
		AM_RootPageNum = 0;
		return(AME_OK);
	}

	/* build the internal levels, one at a time */
	count = AMB.levelCount;
	for (;;){
		nodes = (count + AMB.intLimit) / (AMB.intLimit + 1);

		if (nodes == 1){
			/* last level: the root goes into page 0 */
			errVal = PF_GetThisPage(AMB.fileDesc, 0, &pageBuf);
			if (errVal != PFE_OK){
				AMBcleanup();
				AM_Errno = AME_PF;
				return(AME_PF);
			}
			AMBfillIntNode(pageBuf, 0, count);
			errVal = PF_UnfixPage(AMB.fileDesc, 0, TRUE);
			if (errVal != PFE_OK){
				AMBcleanup();
				AM_Errno = AME_PF;
				return(AME_PF);
			}
			break;
		}

		/* spread the children evenly so that no node ends up with
		a single child */
		newKeys = malloc((size_t)nodes * AMB.attrLength);
		newPages = malloc(nodes * sizeof(int));
		if (newKeys == NULL || newPages == NULL){
			free(newKeys);
			free(newPages);
			AMBcleanup();
			AM_Errno = AME_INTERROR;
			return(AME_INTERROR);
		}
		base = count / nodes;
		extra = count % nodes;
		first = 0;
		for (i = 0; i < nodes; i++){
			n = base + (i < extra ? 1 : 0);
			errVal = PF_AllocPage(AMB.fileDesc, &pagenum, &pageBuf);
			if (errVal != PFE_OK){
				free(newKeys);
				free(newPages);
				AMBcleanup();
				AM_Errno = AME_PF;
				return(AME_PF);
			}
			AMBfillIntNode(pageBuf, first, n);
			PF_UnfixPage(AMB.fileDesc, pagenum, TRUE);

			/* the smallest key below this node is the first key
			of its first child */
			memcpy(newKeys + (size_t)i * AMB.attrLength,
				AMB.levelKeys + (size_t)first * AMB.attrLength,
				AMB.attrLength);
			newPages[i] = pagenum;
			first += n;
		}

		free(AMB.levelKeys);
		free(AMB.levelPages);
		AMB.levelKeys = newKeys;
		AMB.levelPages = newPages;
		AMB.levelCount = AMB.levelMax = count = nodes;
	}

	/* page 1 was only a place holder */
	PF_DisposePage(AMB.fileDesc, 1);

	AMBcleanup();
	AM_RootPageNum = 0;
	return(AME_OK);
}


int AM_GetIndexInfo(int fileDesc, AMindexInfo *info)
/****************************************************************************
	Look at every page of the index file and report its shape. Used
	only to describe the indexes in the experiments.
*****************************************************************************/
{
	AM_LEAFHEADER lhead;
	AM_INTHEADER ihead;
	char *pageBuf;
	int pagenum, errVal, child, k, recSize;
	short next;
	long nodes;
	double leafFill = 0.0, intFill = 0.0;

	memset(info, 0, sizeof(AMindexInfo));

	/* every used page: leaf or internal node */
	errVal = PF_GetFirstPage(fileDesc, &pagenum, &pageBuf);
	while (errVal == PFE_OK){
		if (*pageBuf == 'l'){
			memcpy(&lhead, pageBuf, AM_sl);
			recSize = lhead.attrLength + AM_ss;
			nodes = 0;
			for (k = 0; k < lhead.numKeys; k++){
				memcpy(&next, pageBuf + AM_sl + k * recSize
					+ lhead.attrLength, AM_ss);
				while (next != AM_NULL){
					nodes++;
					memcpy(&next, pageBuf + next + AM_si, AM_ss);
				}
			}
			info->leafPages++;
			info->numKeys += lhead.numKeys;
			info->numRecIds += nodes;
			leafFill += (double)(AM_sl + lhead.numKeys * recSize
				+ nodes * AMB_NODE_SIZE) / PF_PAGE_SIZE;
		}
		else {
			memcpy(&ihead, pageBuf, AM_sint);
			info->internalPages++;
			if (ihead.maxKeys > 0)
				intFill += (double)ihead.numKeys / ihead.maxKeys;
		}
		PF_UnfixPage(fileDesc, pagenum, FALSE);
		errVal = PF_GetNextPage(fileDesc, &pagenum, &pageBuf);
	}
	if (errVal != PFE_EOF){
		AM_Errno = AME_PF;
		return(AME_PF);
	}

	info->totalPages = info->leafPages + info->internalPages;
	if (info->leafPages > 0)
		info->avgLeafFill = leafFill / info->leafPages;
	if (info->internalPages > 0)
		info->avgIntFill = intFill / info->internalPages;

	/* height: follow the leftmost child pointers from the root */
	pagenum = 0;
	for (;;){
		errVal = PF_GetThisPage(fileDesc, pagenum, &pageBuf);
		AM_Check;
		info->height++;
		if (*pageBuf == 'l'){
			PF_UnfixPage(fileDesc, pagenum, FALSE);
			break;
		}
		memcpy(&child, pageBuf + AM_sint, AM_si);
		PF_UnfixPage(fileDesc, pagenum, FALSE);
		pagenum = child;
	}
	return(AME_OK);
}
