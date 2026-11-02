/* util.h: small helpers shared by the experiment programs */
#ifndef UTIL_H
#define UTIL_H

#include <stdio.h>
#include "pf.h"

#define ROLL_LEN	8	/* roll numbers are 8 characters, e.g. 95302001, 96D07001 */
#define ROLL_FIELD	1	/* 0 based field number of the roll number */
#define STUDENT_FIELDS	16	/* fields in a valid student line */
#define MAX_REC_LEN	1024	/* longest line we expect in the data file */

/* the student table read from the text file */
typedef struct UTstudents {
	int n;			/* number of records */
	char **recs;		/* record text (no newline) */
	int *lens;		/* record lengths */
} UTstudents;

double UT_Now(void);
void   UT_Seed(unsigned int seed);
unsigned int UT_Rand(void);
int    UT_RandInt(int n);

int    UT_LoadStudents(char *fname, UTstudents *st);
void   UT_FreeStudents(UTstudents *st);
int    UT_GetRoll(char *rec, int len, char *roll);

void   UT_MakeDir(char *dir);
void   UT_Path(char *out, char *dir, char *name);
void   UT_RemoveFile(char *name);
FILE  *UT_OpenResult(char *dir, char *name);

void   UT_StatsSub(PFstats *after, PFstats *before, PFstats *diff);
void   UT_StatsAdd(PFstats *a, PFstats *b);

#endif
