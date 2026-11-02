/* config.c: tiny parser for the KEY = VALUE configuration file */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include "pf.h"
#include "config.h"

#define CF_MAX_ENTRIES	128
#define CF_KEY_LEN	64
#define CF_VAL_LEN	256

static struct {
	char key[CF_KEY_LEN];
	char val[CF_VAL_LEN];
} CFtab[CF_MAX_ENTRIES];
static int CFcount = 0;
static char CFfile[CF_VAL_LEN] = CF_DEFAULT_FILE;

/* remove blanks at both ends, in place */
static char *CFtrim(char *s)
{
	char *e;

	while (isspace((unsigned char)*s))
		s++;
	e = s + strlen(s);
	while (e > s && isspace((unsigned char)e[-1]))
		*--e = '\0';
	return(s);
}

static int CFfind(char *key)
{
	int i;

	for (i = 0; i < CFcount; i++){
		char *a = CFtab[i].key, *b = key;
		while (*a && *b && toupper((unsigned char)*a) == toupper((unsigned char)*b)){
			a++;
			b++;
		}
		if (*a == '\0' && *b == '\0')
			return(i);
	}
	return(-1);
}

/* set (or replace) one value; line is "KEY = VALUE" */
static int CFset(char *line)
{
	char buf[CF_KEY_LEN + CF_VAL_LEN + 8];
	char *eq, *key, *val, *hash;
	int i;

	strncpy(buf, line, sizeof(buf) - 1);
	buf[sizeof(buf) - 1] = '\0';
	if ((hash = strchr(buf, '#')) != NULL)
		*hash = '\0';
	if ((eq = strchr(buf, '=')) == NULL)
		return(-1);
	*eq = '\0';
	key = CFtrim(buf);
	val = CFtrim(eq + 1);
	if (*key == '\0')
		return(-1);

	if ((i = CFfind(key)) < 0){
		if (CFcount == CF_MAX_ENTRIES)
			return(-1);
		i = CFcount++;
	}
	strncpy(CFtab[i].key, key, CF_KEY_LEN - 1);
	strncpy(CFtab[i].val, val, CF_VAL_LEN - 1);
	return(0);
}

int CF_Init(int argc, char **argv)
/****************************************************************************
	Read the config file (toydb.conf, or the one given with -c) and
	then apply the KEY=VALUE overrides of the command line.
	Returns 0, or -1 if the config file could not be read (the
	defaults built into the programs are used then).
*****************************************************************************/
{
	FILE *fp;
	char line[512];
	int i, ret = 0;

	for (i = 1; i < argc; i++)
		if (strcmp(argv[i], "-c") == 0 && i + 1 < argc)
			strncpy(CFfile, argv[i + 1], CF_VAL_LEN - 1);

	if ((fp = fopen(CFfile, "r")) == NULL){
		fprintf(stderr, "warning: cannot read config file %s, using defaults\n", CFfile);
		ret = -1;
	}
	else {
		while (fgets(line, sizeof(line), fp) != NULL)
			CFset(line);
		fclose(fp);
	}

	for (i = 1; i < argc; i++){
		if (strcmp(argv[i], "-c") == 0){
			i++;
			continue;
		}
		if (strchr(argv[i], '=') != NULL)
			CFset(argv[i]);
		else
			fprintf(stderr, "warning: ignoring argument %s\n", argv[i]);
	}
	return(ret);
}

char *CF_GetString(char *key, char *def)
{
	int i = CFfind(key);
	return((i >= 0 && CFtab[i].val[0] != '\0') ? CFtab[i].val : def);
}

int CF_GetInt(char *key, int def)
{
	char *v = CF_GetString(key, NULL);
	return(v ? atoi(v) : def);
}

double CF_GetDouble(char *key, double def)
{
	char *v = CF_GetString(key, NULL);
	return(v ? atof(v) : def);
}

int CF_GetIntList(char *key, int *vals, int maxvals)
/****************************************************************************
	Read a comma separated list of integers. Returns how many were read
	(0 if the key is missing, then *vals is left alone).
*****************************************************************************/
{
	char buf[CF_VAL_LEN];
	char *v, *tok;
	int n = 0;

	if ((v = CF_GetString(key, NULL)) == NULL)
		return(0);
	strncpy(buf, v, sizeof(buf) - 1);
	buf[sizeof(buf) - 1] = '\0';
	for (tok = strtok(buf, ", \t"); tok != NULL && n < maxvals;
			tok = strtok(NULL, ", \t"))
		vals[n++] = atoi(tok);
	return(n);
}

int CF_GetStringList(char *key, char vals[][32], int maxvals)
{
	char buf[CF_VAL_LEN];
	char *v, *tok;
	int n = 0;

	if ((v = CF_GetString(key, NULL)) == NULL)
		return(0);
	strncpy(buf, v, sizeof(buf) - 1);
	buf[sizeof(buf) - 1] = '\0';
	for (tok = strtok(buf, ", \t"); tok != NULL && n < maxvals;
			tok = strtok(NULL, ", \t")){
		strncpy(vals[n], tok, 31);
		vals[n][31] = '\0';
		n++;
	}
	return(n);
}

int CF_GetStrategy(char *key, int def)
/****************************************************************************
	Read a replacement strategy: LRU or MRU.
*****************************************************************************/
{
	char *v = CF_GetString(key, NULL);

	if (v == NULL)
		return(def);
	if (toupper((unsigned char)v[0]) == 'M')
		return(PF_MRU);
	if (toupper((unsigned char)v[0]) == 'L')
		return(PF_LRU);
	fprintf(stderr, "warning: unknown strategy %s for %s, using %s\n",
		v, key, PF_StrategyName(def));
	return(def);
}

void CF_Print(FILE *fp)
{
	int i;

	fprintf(fp, "# configuration (%s + command line)\n", CFfile);
	for (i = 0; i < CFcount; i++)
		fprintf(fp, "#   %s = %s\n", CFtab[i].key, CFtab[i].val);
}
