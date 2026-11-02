/* config.h: reading the run time parameters from toydb.conf.

The file has one "KEY = VALUE" per line, '#' starts a comment.
Keys are not case sensitive. Every program also accepts
	-c <file>	use another config file
	KEY=VALUE	override one value from the command line */

#ifndef CONFIG_H
#define CONFIG_H

#include <stdio.h>

#define CF_DEFAULT_FILE	"toydb.conf"
#define CF_MAX_LIST	64	/* max values in a comma separated list */

int    CF_Init(int argc, char **argv);
int    CF_GetInt(char *key, int def);
double CF_GetDouble(char *key, double def);
char  *CF_GetString(char *key, char *def);
int    CF_GetIntList(char *key, int *vals, int maxvals);
int    CF_GetStringList(char *key, char vals[][32], int maxvals);
int    CF_GetStrategy(char *key, int def);
void   CF_Print(FILE *fp);

#endif
