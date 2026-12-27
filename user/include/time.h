#ifndef _TIME_H
#define _TIME_H
#include <stddef.h>
typedef unsigned long time_t;
typedef unsigned long clock_t;
#define CLOCKS_PER_SEC 1000
struct tm { int tm_sec, tm_min, tm_hour, tm_mday, tm_mon, tm_year, tm_wday, tm_yday, tm_isdst; };
clock_t clock(void);
double difftime(time_t a, time_t b);
time_t mktime(struct tm *t), time(time_t *t);
char *asctime(const struct tm *t), *ctime(const time_t *t);
struct tm *gmtime(const time_t *t), *localtime(const time_t *t);
size_t strftime(char *s, size_t max, const char *fmt, const struct tm *t);
#endif
