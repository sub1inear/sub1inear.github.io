#pragma once
#include <ctype.h>
#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

extern const char *tool; // name we were called by
int fail(const char *what);                    // prints "tool: what: reason", returns 1
int failf(const char *fmt, ...);
unsigned options(int *argc, char ***argv, const char *known, char **values); // bit per letter; "n:" takes a value
int usage(void);
void *need(void *p);
char *get_line(FILE *f); // without the newline, valid until the next call; NULL at the end
extern bool line_ended;  // the last line had a newline
int each_file(int argc, char **argv, int (*f)(FILE *in, const char *name)); // files, or standard input
char *read_all(FILE *f, int *len);
int control(char **argv); // asks the desktop, prints the answer

struct regex;
struct regex *regex_new(const char *pattern, bool fold); // NULL if it makes no sense
bool regex_find(struct regex *r, const char *line, int from, int caps[20]); // start and end of the match and its groups
#define T(name, args, help) int t_##name(int argc, char **argv);
#define C(name, args, help)
#include "tools.def"
#undef T
#undef C
