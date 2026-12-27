/* What ANSI C promises, checked. Compiled by /bin/cc inside the OS. */
#include <assert.h>
#include <ctype.h>
#include <errno.h>
#include <float.h>
#include <limits.h>
#include <locale.h>
#include <math.h>
#include <setjmp.h>
#include <signal.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static int good, bad;
static void check_(int ok, const char *what, int line) { if (ok) good++; else { bad++; printf("line %d: %s\n", line, what); } }
#define check(e) check_((e) != 0, #e, __LINE__)
#define SAME(a, b) check(strcmp(a, b) == 0)

/* ---- the preprocessor ---- */
#define STR(x) #x
#define XSTR(x) STR(x)
#define CAT(a, b) a ## b
#define XCAT(a, b) CAT(a, b)
#define EMPTY
#define SELF (SELF + 1)
#define T(a, b) [a|b]
#define HASH(x) #x "-" #x
#define NOTHING() 7
#define COMMA ,
#define PAIR(a, b) (a) * 10 + (b)
#define CALL(f, args) f args
#define x3 3
#if defined(EMPTY) && !defined NOPE && (3 > 2 ? 1 : 1 / 0) && -1 < 0 && 0xffffffffU > 0 && 'a' == 97 && (1 || 1 / 0)
#define IF_OK 1
#elif 1
#error wrong branch
#else
#error wrong branch
#endif
#if 0
#if 1
#else
it's skipped, "with quotes
#endif
#elif UNDEFINED_NAME
#else
#define ELSE_OK 1
#endif
#define trigraph "??("
static void preprocessor(void) {
    int SELF_ = 1, line = __LINE__;
    check(IF_OK && ELSE_OK && __STDC__ == 1);
    SAME(XSTR(SELF), "(SELF + 1)");
    SAME(XSTR(T(1, EMPTY 2)), "[1|2]");
    SAME(HASH(a  "b\n" '\\'   c), "a \"b\\n\" '\\\\' c-a \"b\\n\" '\\\\' c");
    SAME(STR(  spaced   out  ), "spaced out");
    check(XCAT(x, 3) == 3 && CAT(1, 2) == 12 && CAT(, 5) == 5 && CAT(6, ) == 6);
    check(NOTHING() == 7 && CALL(PAIR, (4, 2)) == 42 && PAIR((1, 2), 3) == 23);
    check(line + 7 == __LINE__ - 1);
    SAME(trigraph, "[");
    SAME("one " "two" /* gap */ " three", "one two three");
    check(sizeof __DATE__ == 12 && sizeof __TIME__ == 9);
    check(SELF_ \
          == 1);
#line 500 "other.c"
    check(__LINE__ == 500 && strcmp(__FILE__, "other.c") == 0);
#line 78 "lang.c"
}

/* ---- types and conversions ---- */
struct point { int x, y; };
struct mixed { char c; double d; short s; char t; int *p; struct point q[2]; };
struct bits { unsigned a : 3; int b : 5; unsigned : 4; unsigned c : 20; unsigned : 0; unsigned d : 1; };
union any { int i; float f; unsigned char c[8]; double d; };
enum color { RED, GREEN = 5, BLUE, LAST = BLUE + 10 };
typedef int (*binary)(int, int);
typedef struct list { struct list *next; int v; } List;
static int add(int a, int b) { return a + b; }
static int sub(int a, int b) { return a - b; }
static binary pick(int c) { return c == '+' ? add : sub; }
static int (*table[2])(int, int) = {add, sub};
static int (*(*get(void))[2])(int, int) { return &table; }
static void types(void) {
    struct bits b;
    union any u;
    signed char sc = -1;
    unsigned char uc = 255;
    short s = -2;
    unsigned short us = 65535;
    unsigned big = 3000000000U;
    int i = 300, *p = &i;
    char c = i;
    volatile int zero = 0;
    check(sizeof(struct mixed) == 36 && offsetof(struct mixed, d) == 4 && offsetof(struct mixed, q) == 20);
    check(sizeof(struct bits) == 8 && sizeof(union any) == 8 && sizeof(enum color) == 4);
    check(LAST == 16 && sizeof "abc" == 4 && sizeof(int[3][5]) == 60 && sizeof(char *[3]) == 12 && sizeof(long double) == 8);
    check(sc == -1 && uc == 255 && sc != uc && (unsigned char)sc == uc && c == 44);
    check(s < 0 && us > 0 && s + us == 65533 && (short)us == -1);
    check(-1 > 1U && (long)-1 < 1 && big > 0 && big / 2 == 1500000000 && (int)big < 0 && big % 7 == 3000000000U % 7);
    check(-7 / 2 == -3 && -7 % 2 == -1 && -7 >> 1 == -4 && (unsigned)-8 >> 28 == 15);
    check(sizeof(sc + sc) == 4 && sizeof(1.0f) == 4 && sizeof(1.0f + 1) == 4 && sizeof 'a' == 4 && sizeof i++ == 4 && i == 300);
    sc = 127; sc++;
    check(sc == -128);
    uc += 1; us += 2; s *= 3; i <<= 2; i |= 3; i ^= 1; i %= 1000;
    check(uc == 0 && us == 1 && s == -6 && i == 202);
    b.a = 9; b.b = -3; b.c = 0xfffff; b.d = 1;
    check(b.a == 1 && b.b == -3 && b.c == 0xfffff && b.d == 1);
    b.b += 20; check(b.b == -15 && b.a == 1 && b.c == 0xfffff);
    check(b.a++ == 1 && --b.c == 0xffffe && b.a == 2 && (b.b = 7) == 7 && (b.a = 15) == 7);
    check(b.d > -1 && b.c - 0xfffff < 0 && (b.a ? b.a : 0) > -1); /* a small bit-field is an int */
    u.f = 1.0f; check(u.i == 0x3f800000 && u.c[3] == 0x3f);
    check(pick('+')(3, 4) == 7 && (*pick('-'))(3, 4) == -1 && (***table)(1, 2) == 3 && (*get())[1](9, 4) == 5);
    check(*p == 202 && p[0] == 0[p] && &p[2] - p == 2 && (char *)(p + 1) - (char *)p == 4 && p + 1 > p);
    check((zero ? 1 : 2.5) == 2.5 && sizeof(zero ? 1 : 2.5) == 8 && !zero && !!i == 1 && ~zero == -1);
    check((zero && 1 / zero) == 0 && (1 || 1 / zero));
    check(INT_MIN < 0 && INT_MIN == -INT_MAX - 1 && UINT_MAX == ~0U && UCHAR_MAX == (unsigned char)~0);
    check(0777 == 511 && 0xFFu == 255 && '\x41' == 'A' && '\101' == 'A' && '\377' == -1 && L'a' == 97 && sizeof L"ab" == 12);
    check((i = 5, i + 1) == 6);
    { int i = 9; { extern int later; int i = later; check(i == 77); } check(i == 9); }
    check(i == 5);
}
int later = 77;

/* ---- fractions ---- */
static double half(double x) { return x / 2; }
static float third(x) float x; { return x / 3; }
static double sum(int n, ...) {
    va_list ap;
    double r = 0;
    va_start(ap, n);
    while (n--) r += n & 1 ? va_arg(ap, double) : va_arg(ap, int);
    va_end(ap);
    return r;
}
static void fractions(void) {
    double d = 1.5, nan, e[3];
    float f = 0.1f;
    int i = 7;
    unsigned u = 4000000000U;
    volatile double zero = 0;
    char b[64];
    nan = zero / zero;
    check(half(3) == 1.5 && third(1.5) == 0.5f && d * 2 + 1 == 4 && 10 - d * (d - 0.5) == 8.5);
    check((int)2.9 == 2 && (int)-2.9 == -2 && (int)d == 1 && (unsigned)(double)u == u && (double)u == 4e9 && (float)16777217 == 16777216.0f);
    check((d - 1) / (d + 0.5) == 0.25 && (1 + d) * (2 + d) - (3 + d) * (4 + d) == -16);
    check(f != 0.1 && f == 0.1f && f + f == 0.2f && -f < 0 && (double)f > 0.1);
    check(nan != nan && !(nan == nan) && !(nan < 1) && !(nan >= 1) && !(1 <= nan));
    check((nan < 1 ? 1 : 2) == 2 && (nan != 1 ? 1 : 2) == 1);
    if (nan == 1) check(0);
    if (!(nan > 1)) check(1);
    check(zero ? 0 : 1); check(d ? 1 : 0); check(!zero && d && !!d == 1);
    d += i; check(d == 8.5); d -= 0.5; d *= 2; d /= 4; check(d == 4);
    check(d++ == 4 && ++d == 6 && d-- == 6 && d == 5);
    i *= 1.5; check(i == 10); i += 0.9; check(i == 10); i -= 0.5; check(i == 9);
    e[0] = e[1] = e[2] = 0.25; check(e[0] + e[1] + e[2] == 0.75);
    e[i -= 8] += 3; check(e[1] == 3.25 && i == 1);
    check(sum(4, 1.5, 2, 2.25, 4) == 9.75);
    check(DBL_MAX > 1e308 && DBL_EPSILON > 0 && 1 + DBL_EPSILON != 1 && FLT_DIG == 6);
    check(sqrt(2) * sqrt(2) - 2 < 1e-15 && fabs(sin(1) * sin(1) + cos(1) * cos(1) - 1) < 1e-15 && pow(2, 10) == 1024 && floor(-1.5) == -2);
    sprintf(b, "%.3f %g %e %d%% %5.1f|%-6d|%06d|%x|%c|%s", 3.14159, 0.0001, 12345.678, 50, 2.25, 42, -42, 255, 'z', "end");
    SAME(b, "3.142 0.0001 1.234568e+04 50%   2.2|42    |-00042|ff|z|end");
    check(strtod("1e3x", NULL) == 1000 && atof(".5") == 0.5);
}

/* ---- initial values ---- */
static int matrix[][3] = {{1, 2, 3}, {4}, 7, 8, 9};
static struct { char name[4]; struct point p; int v[2]; } records[] = {{"abc", {1, 2}, {3, 4}}, "de", 5, 6, 7, 8, {{'x'}, {9}}};
static char *words[] = {"zero", "one", "two"}, text[] = "hi", four[4] = "four", *second = "xyz" + 1;
static int *into = &matrix[1][0] + 1, count = sizeof matrix / sizeof *matrix;
static const double constants[] = {1, 2.5, -3e2, 1 / 4.0};
static union any first = {42};
static struct bits packed = {5, -1, 1000};
static List three = {NULL, 3}, two = {&three, 2}, one = {&two, 1};
static void (*handlers[])(void) = {types, fractions, 0};
static int zeros[1000];
static void initial(void) {
    int local[5] = {1, 2}, grid[2][2] = {{1}, {2, 3}}, i, total = 0;
    struct point p = {3, 4}, q = p, many[3] = {{1, 2}, {3, 4}, {5, 6}};
    char s[] = "local", padded[10] = "ab";
    int dense[] = {10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20};
    List *l;
    check(count == 3 && matrix[1][0] == 4 && matrix[1][1] == 0 && matrix[2][2] == 9 && *into == 0 && into[2] == 7);
    check(sizeof records / sizeof *records == 3 && records[1].p.y == 6 && records[1].v[1] == 8 && records[2].name[0] == 'x' && records[2].p.x == 9 && records[2].v[1] == 0);
    check(sizeof text == 3 && four[3] == 'r' && *second == 'y' && strcmp(words[2], "two") == 0);
    check(constants[1] == 2.5 && constants[2] == -300 && constants[3] == 0.25 && first.i == 42);
    check(packed.a == 5 && packed.b == -1 && packed.c == 1000 && packed.d == 0);
    for (l = &one; l; l = l->next) total = total * 10 + l->v;
    check(total == 123 && handlers[1] == fractions && !handlers[2] && zeros[999] == 0);
    check(local[1] == 2 && local[4] == 0 && grid[0][1] == 0 && grid[1][1] == 3 && q.y == 4 && many[2].x == 5 && s[4] == 'l' && sizeof s == 6 && padded[9] == 0);
    for (total = i = 0; i < 11; i++) total += dense[i];
    check(total == 165);
    { static int calls = 10; calls++; check(calls == 11); }
}

/* ---- statements and calls ---- */
struct big { int v[20]; char tail; };
static struct big fill(int n) { struct big b; int i; for (i = 0; i < 20; i++) b.v[i] = n + i; b.tail = 't'; return b; }
static int total(struct big b, struct point p, char last) { int i, t = 0; b.v[0] = 1000; for (i = 0; i < 20; i++) t += b.v[i]; return t + p.x * p.y + last; }
static struct point swap(struct point p) { struct point r; r.x = p.y; r.y = p.x; return r; }
static int classify(int n) {
    switch (n) {
    case 1: case 2: return 12;
    case 3: n++; /* falls through */
    case 4: n += 10; break;
    case 5: { int k; for (k = 0; k < 10; k++) { if (k == 3) continue; if (k == 6) break; n += k; } } break;
    case -1000: return 1;
    case 1000000: return 2;
    case INT_MIN: return 3;
    default: return -1;
    case 6: ;
    }
    return n;
}
static int old_style(a, c, s, d) char c, *s; double d; { return a + c + s[1] + (int)d; }
static int fib(int n) { return n < 2 ? n : fib(n - 1) + fib(n - 2); }
static int ackermann(int m, int n) { return !m ? n + 1 : !n ? ackermann(m - 1, 1) : ackermann(m - 1, ackermann(m, n - 1)); }
static int compare(const void *a, const void *b) { return *(const int *)a - *(const int *)b; }
static jmp_buf back;
static void deep(int n) { if (!n) longjmp(back, 42); deep(n - 1); }
static int caught;
static void on_signal(int s) { caught = s; }
static void statements(void) {
    struct big b;
    struct point p;
    int i = 0, j, n = 0, v[100], r;
    div_t d;
    char *w = "walk";
    p.x = 3; p.y = 4;
    b = fill(5);
    check(b.v[19] == 24 && b.tail == 't' && total(b, p, 1) == 1000 + 285 + 12 + 1 && b.v[0] == 5);
    check(swap(p).x == 4 && swap(swap(p)).x == 3 && fill(1).v[2] == 3);
    check(classify(1) == 12 && classify(3) == 14 && classify(4) == 14 && classify(5) == 5 + 0 + 1 + 2 + 4 + 5 && classify(6) == 6 && classify(7) == -1);
    check(classify(-1000) == 1 && classify(1000000) == 2 && classify(INT_MIN) == 3 && classify(0) == -1 && classify(INT_MAX) == -1);
    check(old_style(1, 2, "\3\4", 5.9) == 1 + 2 + 4 + 5);
    do n += i; while (++i < 10);
    check(n == 45 && i == 10);
    while (1) if (!--i) break;
    for (;;) { if (i++ > 5) goto out; }
out:
    check(i == 7);
    for (i = 0, n = 0; i < 10; i++) for (j = i; j < 10; j++) { if ((i + j) % 3) continue; n += i * j; }
    check(n == 405);
    check(fib(20) == 6765 && ackermann(2, 3) == 9);
    for (i = 0; i < 100; i++) v[i] = (i * 37 + 11) % 101;
    qsort(v, 100, sizeof *v, compare);
    for (i = 1; i < 100 && v[i - 1] <= v[i]; i++) ;
    check(i == 100);
    r = setjmp(back);
    if (!r) deep(10);
    check(r == 42);
    d = div(-17, 5); check(d.quot == -3 && d.rem == -2);
    signal(SIGTERM, on_signal); raise(SIGTERM); check(caught == SIGTERM);
    for (n = 0; *w; w++) n = n * 31 + *w;
    check(n == ((('w' * 31) + 'a') * 31 + 'l') * 31 + 'k');
    v[i = 3] = 8; v[i]++; ++v[i]; v[i] -= 4; v[i] *= v[i]; v[i++] <<= 1;
    check(v[3] == 72 && i == 4);
    assert(good > 0);
    check(isalpha('x') && toupper('q') == 'Q' && errno >= 0 && time(NULL) > 0);
    { char *a = "abc", buf[8], *t = buf; while ((*t++ = *a++)) ; SAME(buf, "abc"); }
    { int a = 1, c2 = 2, e = 3, f = 4, g = 5, h = 6; a += c2 * e - f / (g - h); check(a == 11 && (a ^ c2 | e & f) == 9); }
    { unsigned char k[3]; int q = 1; k[q] = 250; k[q] += 10; check(k[1] == 4); k[q]--; check(k[q] == 3 && (k[q] = 300) == 44); }
}
int main(void) {
    preprocessor();
    types();
    fractions();
    initial();
    statements();
    if (!bad) printf("ok %d\n", good);
    return bad != 0;
}
