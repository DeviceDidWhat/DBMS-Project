/* util.c: timer, random numbers, reading the student file, paths */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include <sys/stat.h>
#include <unistd.h>
#ifdef _WIN32
#include <direct.h>
#endif
#include "pf.h"
#include "util.h"

/* wall clock time in seconds */
double UT_Now(void)
{
	struct timeval tv;

	gettimeofday(&tv, NULL);
	return(tv.tv_sec + tv.tv_usec / 1e6);
}

/* xorshift32, own generator so results don't change with the libc rand() */
static unsigned int UTstate = 2463534242u;

void UT_Seed(unsigned int seed)
{
	UTstate = seed ? seed : 2463534242u;
}

unsigned int UT_Rand(void)
{
	unsigned int x = UTstate;

	x ^= x << 13;
	x ^= x >> 17;
	x ^= x << 5;
	UTstate = x;
	return(x);
}

/* uniform in 0 .. n-1 */
int UT_RandInt(int n)
{
	return((int)(UT_Rand() % (unsigned int)n));
}

/* number of ';' separated fields in rec */
static int UTcountFields(char *rec, int len)
{
	int i, n = 1;

	for (i = 0; i < len; i++)
		if (rec[i] == ';')
			n++;
	return(n);
}

int UT_LoadStudents(char *fname, UTstudents *st)
/****************************************************************************
	Read the student table. The first line of the file ("Database
	dummy - table student") and empty lines are skipped; in general
	every line that does not have STUDENT_FIELDS fields is skipped.
	Returns the number of records, or -1 if the file can't be read.
*****************************************************************************/
{
	FILE *fp;
	char line[MAX_REC_LEN + 2];
	int len, cap = 1024;

	memset(st, 0, sizeof(UTstudents));
	if ((fp = fopen(fname, "r")) == NULL){
		perror(fname);
		return(-1);
	}
	st->recs = (char **)malloc(cap * sizeof(char *));
	st->lens = (int *)malloc(cap * sizeof(int));

	while (fgets(line, sizeof(line), fp) != NULL){
		len = (int)strlen(line);
		while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r'))
			line[--len] = '\0';
		if (len == 0 || UTcountFields(line, len) != STUDENT_FIELDS)
			continue;
		if (st->n == cap){
			cap *= 2;
			st->recs = (char **)realloc(st->recs, cap * sizeof(char *));
			st->lens = (int *)realloc(st->lens, cap * sizeof(int));
		}
		st->recs[st->n] = (char *)malloc(len + 1);
		memcpy(st->recs[st->n], line, len + 1);
		st->lens[st->n] = len;
		st->n++;
	}
	fclose(fp);
	return(st->n);
}

void UT_FreeStudents(UTstudents *st)
{
	int i;

	for (i = 0; i < st->n; i++)
		free(st->recs[i]);
	free(st->recs);
	free(st->lens);
	memset(st, 0, sizeof(UTstudents));
}

int UT_GetRoll(char *rec, int len, char *roll)
/****************************************************************************
	Copy the roll number (field ROLL_FIELD) of a record into roll,
	as exactly ROLL_LEN characters (blank padded, no '\0').
	Returns 0, or -1 if the record has too few fields.
*****************************************************************************/
{
	int i, f = 0, n = 0;

	for (i = 0; i < len && f < ROLL_FIELD; i++)
		if (rec[i] == ';')
			f++;
	if (f < ROLL_FIELD)
		return(-1);
	for (; i < len && rec[i] != ';' && n < ROLL_LEN; i++)
		roll[n++] = rec[i];
	while (n < ROLL_LEN)
		roll[n++] = ' ';
	return(0);
}

void UT_MakeDir(char *dir)
{
#ifdef _WIN32
	_mkdir(dir);
#else
	mkdir(dir, 0755);
#endif
}

void UT_Path(char *out, char *dir, char *name)
{
	if (dir == NULL || dir[0] == '\0')
		strcpy(out, name);
	else
		sprintf(out, "%s/%s", dir, name);
}

/* remove a file left over from an earlier run (PF_CreateFile fails if
the file is already there) */
void UT_RemoveFile(char *name)
{
	unlink(name);
}

FILE *UT_OpenResult(char *dir, char *name)
{
	char path[512];
	FILE *fp;

	UT_MakeDir(dir);
	UT_Path(path, dir, name);
	if ((fp = fopen(path, "w")) == NULL)
		perror(path);
	return(fp);
}

void UT_StatsSub(PFstats *after, PFstats *before, PFstats *diff)
{
	diff->logicalReads = after->logicalReads - before->logicalReads;
	diff->logicalWrites = after->logicalWrites - before->logicalWrites;
	diff->physicalReads = after->physicalReads - before->physicalReads;
	diff->physicalWrites = after->physicalWrites - before->physicalWrites;
	diff->bufferHits = after->bufferHits - before->bufferHits;
	diff->bufferMisses = after->bufferMisses - before->bufferMisses;
	diff->pagesAllocated = after->pagesAllocated - before->pagesAllocated;
}

void UT_StatsAdd(PFstats *a, PFstats *b)
{
	a->logicalReads += b->logicalReads;
	a->logicalWrites += b->logicalWrites;
	a->physicalReads += b->physicalReads;
	a->physicalWrites += b->physicalWrites;
	a->bufferHits += b->bufferHits;
	a->bufferMisses += b->bufferMisses;
	a->pagesAllocated += b->pagesAllocated;
}
