#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <locale.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "decimal.h"

// ---- numbers ------------------------------------------------------------------------
static unsigned long number(const char *s, char **end, int base, int *neg, int *over) {
    const char *start = s;
    unsigned long v = 0;
    int any = 0;
    while (isspace((unsigned char)*s)) s++;
    *neg = *s == '-';
    if (*s == '-' || *s == '+') s++;
    if ((base == 0 || base == 16) && *s == '0' && (s[1] | 32) == 'x' && isxdigit((unsigned char)s[2])) s += 2, base = 16;
    else if (!base) base = *s == '0' ? 8 : 10;
    for (;; s++) {
        int c = (unsigned char)*s, d = isdigit(c) ? c - '0' : isalpha(c) ? tolower(c) - 'a' + 10 : 99;
        if (d >= base) break;
        any = 1;
        if (v > (ULONG_MAX - d) / base) *over = 1;
        else v = v * base + d;
    }
    if (end) *end = (char *)(any ? s : start);
    return v;
}
long strtol(const char *s, char **end, int base) {
    int neg, over = 0;
    unsigned long v = number(s, end, base, &neg, &over);
    if (over || v > (unsigned long)LONG_MAX + neg) {
        errno = ERANGE;
        return neg ? LONG_MIN : LONG_MAX;
    }
    return neg ? -v : v;
}
unsigned long strtoul(const char *s, char **end, int base) {
    int neg, over = 0;
    unsigned long v = number(s, end, base, &neg, &over);
    if (over) { errno = ERANGE; return ULONG_MAX; }
    return neg ? -v : v;
}
double strtod(const char *s, char **end) {
    const char *start = s;
    char digits[DIGITS_MAX];
    int n = 0, any = 0, exponent = 0, range = 0;
    while (isspace((unsigned char)*s)) s++;
    int neg = *s == '-';
    if (*s == '-' || *s == '+') s++;
    for (int point = 0;; s++) {
        if (*s == '.' && !point) { point = 1; continue; }
        if (!isdigit((unsigned char)*s)) break;
        any = 1;
        if (!n && *s == '0') { exponent -= point; continue; }
        if (n < DIGITS_MAX - 1) digits[n++] = *s;
        else if (*s != '0') digits[n - 1] = '1'; // only that it is not zero matters
        exponent += !point;
    }
    if (!any) {
        if (end) *end = (char *)start;
        return 0;
    }
    if ((*s | 32) == 'e') {
        const char *p = s + 1;
        int down = *p == '-', e = 0;
        if (*p == '-' || *p == '+') p++;
        if (isdigit((unsigned char)*p)) {
            for (; isdigit((unsigned char)*p); p++) e = e < 100000 ? e * 10 + *p - '0' : e;
            exponent += down ? -e : e;
            s = p;
        }
    }
    if (end) *end = (char *)s;
    double v = __from_digits(digits, n, exponent, &range);
    if (range) errno = ERANGE;
    return neg ? -v : v;
}
double atof(const char *s) { return strtod(s, NULL); }
int atoi(const char *s) { return strtol(s, NULL, 10); }
long atol(const char *s) { return strtol(s, NULL, 10); }
int abs(int v) { return v < 0 ? -v : v; }
long labs(long v) { return v < 0 ? -v : v; }
div_t div(int a, int b) { return (div_t){a / b, a % b}; }
ldiv_t ldiv(long a, long b) { return (ldiv_t){a / b, a % b}; }

static unsigned long seed = 1;
void srand(unsigned s) { seed = s; }
int rand(void) {
    seed = seed * 1103515245 + 12345;
    return seed >> 16 & RAND_MAX;
}

// ---- searching and sorting --------------------------------------------------------------
void *bsearch(const void *key, const void *base, size_t n, size_t size, int (*cmp)(const void *, const void *)) {
    const char *lo = base;
    while (n) {
        const char *mid = lo + n / 2 * size;
        int c = cmp(key, mid);
        if (!c) return (void *)mid;
        if (c > 0) lo = mid + size, n -= n / 2 + 1;
        else n /= 2;
    }
    return NULL;
}
static void swap(char *a, char *b, size_t n) {
    while (n--) { char t = *a; *a++ = *b; *b++ = t; }
}
void qsort(void *base, size_t n, size_t size, int (*cmp)(const void *, const void *)) { // heapsort: never quadratic
    char *b = base;
    for (size_t start = n / 2, end = n; end > 1;) {
        if (start) start--;
        else swap(b, b + --end * size, size);
        for (size_t root = start, kid; (kid = root * 2 + 1) < end; root = kid) {
            if (kid + 1 < end && cmp(b + kid * size, b + (kid + 1) * size) < 0) kid++;
            if (cmp(b + root * size, b + kid * size) >= 0) break;
            swap(b + root * size, b + kid * size, size);
        }
    }
}

// ---- memory -----------------------------------------------------------------------------
// Blocks carry their size at both ends, so that a freed block merges with its
// neighbours at once. Free blocks form a list.
struct block { size_t size; struct block *next, *prev; }; // size counts the whole block; bit 0: in use
#define MIN_BLOCK 16
static struct block *free_list;
static char *heap_end;
#define FOOT(b, n) (*(size_t *)((char *)(b) + (n) - 4))

static void unlink_block(struct block *b) {
    if (b->prev) b->prev->next = b->next;
    else free_list = b->next;
    if (b->next) b->next->prev = b->prev;
}
static void add_block(struct block *b, size_t n) {
    b->size = FOOT(b, n) = n;
    b->prev = NULL;
    b->next = free_list;
    if (free_list) free_list->prev = b;
    free_list = b;
}
static void release(struct block *b, size_t n) {
    struct block *after = (struct block *)((char *)b + n);
    size_t before = ((size_t *)b)[-1];
    if (!(after->size & 1)) unlink_block(after), n += after->size;
    if (!(before & 1)) b = (struct block *)((char *)b - before), unlink_block(b), n += before;
    add_block(b, n);
}
static int more(size_t n) {
    n = (n + 16 + 65535) & ~65535u;
    char *p = sbrk(n);
    if (p == (char *)-1) return 0;
    if (p != heap_end) { // first time: a used mark in front
        *(size_t *)(p + 4) = 1;
        *(size_t *)(p + n - 8) = 1; // and one behind
        *(size_t *)(p + n - 4) = 0;
        heap_end = p + n;
        struct block *b = (struct block *)(p + 8);
        add_block(b, n - 16);
        return 1;
    }
    *(size_t *)(p + n - 8) = 1;
    heap_end = p + n;
    release((struct block *)(p - 8), n);
    return 1;
}
void *malloc(size_t n) {
    if (n > 0x7ffffff0) { errno = ENOMEM; return NULL; }
    n = (n + 8 + 7) & ~7u;
    if (n < MIN_BLOCK) n = MIN_BLOCK;
    do
        for (struct block *b = free_list; b; b = b->next) {
            if (b->size < n) continue;
            size_t left = b->size - n;
            unlink_block(b);
            if (left >= MIN_BLOCK) add_block((struct block *)((char *)b + n), left);
            else n += left;
            b->size = n | 1;
            FOOT(b, n) = n | 1;
            return (char *)b + 4;
        }
    while (more(n));
    errno = ENOMEM;
    return NULL;
}
void free(void *p) {
    if (!p) return;
    struct block *b = (struct block *)((char *)p - 4);
    if (!(b->size & 1)) { // freed twice, or not ours
        fputs("free: bad pointer\n", stderr);
        abort();
    }
    release(b, b->size & ~1u);
}
void *calloc(size_t n, size_t size) {
    if (size && n > 0x7ffffff0 / size) { errno = ENOMEM; return NULL; }
    void *p = malloc(n * size);
    return p ? memset(p, 0, n * size) : NULL;
}
void *realloc(void *p, size_t n) {
    if (!p) return malloc(n);
    if (!n) { free(p); return NULL; }
    size_t old = (((size_t *)p)[-1] & ~1u) - 8;
    if (n <= old) return p;
    void *q = malloc(n);
    if (!q) return NULL;
    memcpy(q, p, old);
    free(p);
    return q;
}

// ---- the program and its surroundings -------------------------------------------------------
static void (*at_exit[32])(void);
static int exits;
int atexit(void (*f)(void)) {
    if (exits == 32) return -1;
    at_exit[exits++] = f;
    return 0;
}
void exit(int status) {
    while (exits) at_exit[--exits]();
    fflush(NULL);
    _exit(status);
}
void abort(void) {
    raise(SIGABRT);
    signal(SIGABRT, SIG_DFL);
    raise(SIGABRT);
    _exit(127);
}
void __assert(const char *what, const char *file, int line) {
    fprintf(stderr, "%s:%d: assertion failed: %s\n", file, line, what);
    abort();
}
static int env_find(const char *name, size_t n) {
    int i = 0;
    while (environ[i] && (strncmp(environ[i], name, n) || environ[i][n] != '=')) i++;
    return i;
}
char *getenv(const char *name) {
    size_t n = strlen(name);
    char *e = environ[env_find(name, n)];
    return e ? e + n + 1 : NULL;
}
int setenv(const char *name, const char *value, int replace) {
    static char **mine; // once it changes, the list lives on the heap
    size_t n = strlen(name);
    int at = env_find(name, n), count = at;
    if (environ[at] && !replace) return 0;
    char *e = malloc(n + strlen(value) + 2);
    if (!e) return -1;
    sprintf(e, "%s=%s", name, value);
    if (!environ[at]) {
        char **list = malloc((count + 2) * sizeof *list);
        if (!list) { free(e); return -1; }
        memcpy(list, environ, count * sizeof *list);
        list[count + 1] = NULL;
        if (environ == mine) free(mine);
        environ = mine = list;
    }
    environ[at] = e;
    return 0;
}
int unsetenv(const char *name) {
    for (int i = env_find(name, strlen(name)); environ[i]; i++) environ[i] = environ[i + 1];
    return 0;
}
int system(const char *command) {
    struct stat st;
    if (!command) return !stat("/bin/sh", &st);
    int status, pid = fork();
    if (pid < 0) return -1;
    if (!pid) {
        char *argv[] = {"sh", "-c", (char *)command, NULL};
        execve("/bin/sh", argv, environ);
        _exit(127);
    }
    while (waitpid(pid, &status, 0) < 0)
        if (errno != EINTR) return -1;
    return status;
}

// ---- one byte is one character ------------------------------------------------------------------
int mblen(const char *s, size_t n) { return mbtowc(NULL, s, n); }
int mbtowc(wchar_t *w, const char *s, size_t n) {
    if (!s) return 0;
    if (!n) return -1;
    if (w) *w = (unsigned char)*s;
    return *s != 0;
}
int wctomb(char *s, wchar_t w) {
    if (!s) return 0;
    if (w < 0 || w > 255) return -1;
    *s = w;
    return 1;
}
size_t mbstowcs(wchar_t *w, const char *s, size_t n) {
    size_t i = 0;
    for (; i < n; i++)
        if (!(w[i] = (unsigned char)s[i])) break;
    return i;
}
size_t wcstombs(char *s, const wchar_t *w, size_t n) {
    size_t i = 0;
    for (; i < n; i++) {
        if (w[i] < 0 || w[i] > 255) return (size_t)-1;
        if (!(s[i] = w[i])) break;
    }
    return i;
}
char *setlocale(int category, const char *locale) {
    (void)category;
    return !locale || !*locale || !strcmp(locale, "C") ? "C" : NULL;
}
struct lconv *localeconv(void) {
    static struct lconv c = {".", "", "", "", "", "", "", "", "", "", CHAR_MAX, CHAR_MAX, CHAR_MAX, CHAR_MAX,
                             CHAR_MAX, CHAR_MAX, CHAR_MAX, CHAR_MAX};
    return &c;
}
