#ifndef _STDLIB_H
#define _STDLIB_H
#include <stddef.h>
#ifndef __noreturn
#ifdef __clang__
#define __noreturn __attribute__((noreturn))
#else
#define __noreturn
#endif
#endif
#define EXIT_SUCCESS 0
#define EXIT_FAILURE 1
#define RAND_MAX 32767
#define MB_CUR_MAX 1
typedef struct { int quot, rem; } div_t;
typedef struct { long quot, rem; } ldiv_t;
double atof(const char *s), strtod(const char *s, char **end);
int atoi(const char *s);
long atol(const char *s), strtol(const char *s, char **end, int base);
unsigned long strtoul(const char *s, char **end, int base);
int rand(void);
void srand(unsigned seed);
void *malloc(size_t n), *calloc(size_t n, size_t size), *realloc(void *p, size_t n);
void free(void *p);
__noreturn void abort(void);
__noreturn void exit(int status);
int atexit(void (*f)(void));
char *getenv(const char *name);
int setenv(const char *name, const char *value, int replace), unsetenv(const char *name);
int system(const char *command);
void *bsearch(const void *key, const void *base, size_t n, size_t size, int (*cmp)(const void *, const void *));
void qsort(void *base, size_t n, size_t size, int (*cmp)(const void *, const void *));
int abs(int v);
long labs(long v);
div_t div(int a, int b);
ldiv_t ldiv(long a, long b);
int mblen(const char *s, size_t n), mbtowc(wchar_t *w, const char *s, size_t n), wctomb(char *s, wchar_t w);
size_t mbstowcs(wchar_t *w, const char *s, size_t n), wcstombs(char *s, const wchar_t *w, size_t n);
#endif
