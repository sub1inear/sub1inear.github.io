/* Checks the C library against what the standard promises. */
#include <assert.h>
#include <ctype.h>
#include <errno.h>
#include <float.h>
#include <limits.h>
#include <locale.h>
#include <math.h>
#include <setjmp.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static int failures;
static void is(const char *got, const char *want, const char *what) {
    if (!strcmp(got, want)) return;
    failures++;
    printf("FAILED: %s: got \"%s\", want \"%s\"\n", what, got, want);
}
static void yes(int ok, const char *what) { if (!ok) failures++, printf("FAILED: %s\n", what); }
#define YES(e) yes(e, #e)
#define FMT(want, ...) do { char b_[2000]; sprintf(b_, __VA_ARGS__); is(b_, want, #__VA_ARGS__); } while (0)
static int near(double a, double b) { return fabs(a - b) <= 4e-16 * fabs(b); }
static int by_int(const void *a, const void *b) { int x = *(const int *)a, y = *(const int *)b; return (x > y) - (x < y); }
static jmp_buf env;
static void thrower(int n) { if (n) thrower(n - 1); longjmp(env, 7); }
static volatile sig_atomic_t caught;
static void on_signal(int s) { caught = s; }
static void at_end(void) { puts("bye"); }

int main(int argc, char **argv) {
    char b[300], *end;
    int i, n, v[1000];
    (void)argv;
    if (argc > 1) { atexit(at_end); printf("hi "); return 3; }

    FMT("42|   42|42   |00042|+42|-42", "%d|%5d|%-5d|%05d|%+d|%d", 42, 42, 42, 42, 42, -42);
    FMT("2a|0X2A|052|4294967295|-2147483648", "%x|%#X|%#o|%u|%d", 42, 42, 42, UINT_MAX, INT_MIN);
    FMT("  007||0|abc|  ab|%|x", "%5.3d|%.0d|%d|%s|%4.2s|%%|%c", 7, 0, 0, "abc", "abc", 'x');
    FMT("   7|7   |-1", "%*d|%-*d|%hd", 4, 7, 4, 7, 65535);
    FMT("3.141593|3.14|3|3.|-0.000000", "%f|%.2f|%.0f|%#.0f|%f", 3.14159265, 3.14159, 3.0, 3.0, -0.0);
    FMT("0|2|2|4|0.1|0.3", "%.0f|%.0f|%.0f|%.0f|%.1f|%.1f", 0.5, 1.5, 2.5, 3.5, 0.05000001, 0.25000001);
    FMT("1.000000e+00|1.23E-05|0e+00|9.99e+99", "%e|%.2E|%.0e|%.2e", 1.0, 1.234e-5, 0.0, 9.99e99);
    FMT("100000|1e+06|0.0001|1e-05|1.5|100.000", "%g|%g|%g|%g|%g|%#g", 1e5, 1e6, 1e-4, 1e-5, 1.5, 100.0);
    FMT("0.1000000000000000055511151231257827021181583404541015625", "%.55f", 0.1);
    FMT("1.7976931348623157e+308 4.9406564584124654e-324", "%.17g %.17g", DBL_MAX, 4.9406564584124654e-324);
    FMT("inf -inf   nan", "%f %g %5.1f", HUGE_VAL, -HUGE_VAL, HUGE_VAL - HUGE_VAL);
    FMT("  1.50|1.50  |001.50|10|9.9999", "%6.2f|%-6.2f|%06.2f|%.0f|%.5g", 1.5, 1.5, 1.5, 9.99, 9.9999);
    FMT("100000000000000000000", "%.0f", 1e20);
    YES(snprintf(b, 4, "%s", "abcdef") == 6 && !strcmp(b, "abc"));
    sprintf(b, "%.0f", DBL_MAX);
    YES(strlen(b) == 309 && !strncmp(b, "179769313486231570814527423731704356798070", 42));

    YES(strtod("0x", &end) == 0 && *end == 'x');
    YES(strtod(" -12.5e-1z", &end) == -1.25 && *end == 'z');
    YES(strtod("1e", &end) == 1 && *end == 'e');
    YES(strtod("2.2250738585072011e-308", NULL) < DBL_MIN);
    YES(strtod("9007199254740993", NULL) == 9007199254740992.0 && strtod("9007199254740993.0000001", NULL) == 9007199254740994.0);
    errno = 0;
    YES(strtod("1e400", NULL) == HUGE_VAL && errno == ERANGE);
    YES(strtod("4.9406564584124654e-324", NULL) > 0 && strtod("1e-400", NULL) == 0);
    srand(1);
    for (i = 0; i < 300; i++) { /* printing 17 digits and reading them back changes nothing */
        double d = ldexp(rand() + rand() / 32768.0 + rand() / 1073741824.0, rand() % 1900 - 950);
        sprintf(b, "%.17g", d);
        if (strtod(b, NULL) != d) yes(0, b);
    }
    YES(strtol("-0x1fz", &end, 0) == -31 && *end == 'z' && strtol("077", NULL, 0) == 63 && strtol("zz", NULL, 36) == 1295);
    errno = 0;
    YES(strtol("99999999999", NULL, 10) == LONG_MAX && errno == ERANGE && strtol("-2147483648", NULL, 10) == LONG_MIN);
    YES(strtol("abc", &end, 10) == 0 && *end == 'a' && strtoul("4294967295", NULL, 10) == ULONG_MAX);

    {
        int a, c; char w[20], x[20]; double d; float f; unsigned u; char ch;
        YES(sscanf(" 12 0x1f 077 hello,world 2.5e3 1.5", "%d %x %i %[a-z],%s %lf %f", &a, &u, &c, w, x, &d, &f) == 7);
        YES(a == 12 && u == 31 && c == 63 && !strcmp(w, "hello") && !strcmp(x, "world") && d == 2500 && f == 1.5f);
        YES(sscanf("123456", "%3d%*1d%c%n", &a, &ch, &c) == 2 && a == 123 && ch == '5' && c == 5);
        YES(sscanf("", "%d", &a) == EOF && sscanf("x", "%d", &a) == 0 && sscanf("5%", "%d%%%n", &a, &c) == 1);
        YES(sscanf("0 7", "%i %i", &a, &c) == 2 && a == 0 && c == 7);
    }
    YES(near(sin(1), 0.8414709848078965) && near(cos(1), 0.5403023058681398) && near(tan(1), 1.5574077246549023));
    YES(near(exp(1), 2.718281828459045) && near(exp(-20.5), 1.2501528663867426e-09) && near(exp(700.25), 1.3022997366991783e+304));
    YES(near(log(10), 2.302585092994046) && near(log(1e-300), -690.7755278982137));
    YES(log10(1000) == 3 && log10(0.01) == -2);
    YES(pow(3, 4) == 81 && pow(2, -2) == 0.25 && pow(-2, 3) == -8 && pow(10, 22) == 1e22);
    YES(near(pow(2, 0.5), 1.4142135623730951));
    YES(near(pow(1.0001, 12345.5), 3.4366194721201766));
    YES(near(pow(123.456, 100.5), 1.5738968406240058e+210));
    YES(near(asin(1), 1.5707963267948966) && near(atan2(1, -1), 2.356194490192345) && near(acos(-1), 3.141592653589793));
    YES(near(sinh(1), 1.1752011936438014) && near(cosh(1), 1.5430806348152437) && near(tanh(0.1), 0.09966799462495582));
    YES(floor(-1.5) == -2 && ceil(-1.5) == -1 && fmod(-7, 3) == -1 && fmod(1e300, 7) >= 0 && sqrt(144) == 12);
    { double w; YES(modf(-3.25, &w) == -0.25 && w == -3); YES(frexp(12, &n) == 0.75 && n == 4 && ldexp(0.75, 4) == 12); }
    errno = 0;
    YES(sqrt(-1) != 0 && errno == EDOM);

    for (i = 0; i < 1000; i++) v[i] = i * 7919 % 1000;
    qsort(v, 1000, sizeof *v, by_int);
    for (i = 0; i < 1000; i++) if (v[i] != i) { yes(0, "qsort"); break; }
    i = 567;
    YES(bsearch(&i, v, 1000, sizeof *v, by_int) == &v[567]);
    i = 1000;
    YES(bsearch(&i, v, 1000, sizeof *v, by_int) == NULL);

    strcpy(b, "a,b;;c");
    YES(!strcmp(strtok(b, ",;"), "a") && !strcmp(strtok(NULL, ",;"), "b") && !strcmp(strtok(NULL, ",;"), "c") && !strtok(NULL, ",;"));
    YES(strstr("hello", "ll") && !strstr("hello", "lo!") && strstr("x", "") && strrchr("abca", 'a')[1] == 0 && strcspn("abc", "c") == 2);
    strcpy(b, "0123456789");
    memmove(b + 2, b, 5);
    is(b, "0101234789", "memmove");
    YES(isalpha('q') && !isalpha('1') && ispunct('!') && toupper('a') == 'A' && isspace('\v') && !isprint(127));
    YES(div(-7, 2).quot == -3 && div(-7, 2).rem == -1 && !strcmp(setlocale(LC_ALL, ""), "C") && *localeconv()->decimal_point == '.');

    { /* a workout for malloc: contents must survive their neighbours */
        static unsigned char *p[200]; static int len[200];
        for (n = 0; n < 6000; n++) {
            i = rand() % 200;
            if (p[i]) {
                int k;
                for (k = 0; k < len[i]; k++) if (p[i][k] != (unsigned char)(i + k)) { yes(0, "malloc: contents changed"); n = 6000; break; }
                if (rand() % 3) { free(p[i]); p[i] = NULL; continue; }
            }
            { int k, old = p[i] ? len[i] : 0; len[i] = rand() % 3000 + 1; if (old > len[i]) old = len[i];
              p[i] = realloc(p[i], len[i]); for (k = old; k < len[i]; k++) p[i][k] = i + k; }
        }
        for (i = 0; i < 200; i++) free(p[i]);
        YES(malloc(0x7fffffff) == NULL && calloc(100000, 100000) == NULL);
    }

    {
        FILE *f = fopen("/tmp/ct", "w+");
        for (i = 0; i < 3000; i++) fprintf(f, "line %d\n", i);
        YES(ftell(f) == 28890);
        rewind(f);
        YES(fgets(b, 100, f) && !strcmp(b, "line 0\n") && fscanf(f, "line %d", &n) == 1 && n == 1);
        YES(fgetc(f) == '\n' && ungetc('Q', f) == 'Q' && fgetc(f) == 'Q');
        YES(!fseek(f, -10, SEEK_END) && fgets(b, 100, f) && !strcmp(b, "line 2999\n") && fgetc(f) == EOF && feof(f));
        YES(!fseek(f, 5, SEEK_SET) && fputc('X', f) == 'X' && !fseek(f, 0, SEEK_SET) && fgets(b, 100, f) && !strcmp(b, "line X\n"));
        fclose(f);
        f = fopen("/tmp/ct", "a");
        fputs("end", f);
        fclose(f);
        f = fopen("/tmp/ct", "r");
        YES(fread(b, 1, 8, f) == 8 && fputc('x', f) == EOF && ferror(f));
        YES(fseek(f, 28890, SEEK_SET) == 0 && fread(b, 1, 100, f) == 3);
        fclose(f);
        YES(!rename("/tmp/ct", "/tmp/cu") && !fopen("/tmp/ct", "r") && errno == ENOENT && !remove("/tmp/cu"));
        f = tmpfile();
        YES(f && fputs("abc", f) >= 0 && !fseek(f, 1, SEEK_SET) && getc(f) == 'b');
        fclose(f);
    }
    n = setjmp(env);
    if (!n) thrower(3);
    YES(n == 7);
    signal(SIGINT, on_signal);
    raise(SIGINT);
    YES(caught == SIGINT && signal(SIGINT, SIG_DFL) == on_signal);
    {
        struct tm t = {0}, *p; time_t s;
        t.tm_year = 124; t.tm_mon = 1; t.tm_mday = 30; t.tm_hour = 13; t.tm_min = 5; /* the 30th of February */
        s = mktime(&t);
        YES(t.tm_mon == 2 && t.tm_mday == 1 && t.tm_wday == 5 && t.tm_yday == 60);
        strftime(b, sizeof b, "%Y-%m-%d %I:%M %p %a %B %j %%", &t);
        is(b, "2024-03-01 01:05 PM Fri March 061 %", "strftime");
        p = localtime(&s);
        YES(p->tm_hour == 13 && !strcmp(asctime(p), "Fri Mar  1 13:05:00 2024\n"));
        s = 951782400;
        YES(gmtime(&s)->tm_mday == 29 && time(NULL) > 1700000000u);
    }
    { /* exit runs handlers and flushes */
        int fd[2], st;
        pipe(fd);
        fflush(stdout);
        if (!fork()) { char *a[] = {"ctest", "x", NULL}; dup2(fd[1], 1); close(fd[0]); close(fd[1]); execvp("ctest", a); _exit(9); }
        close(fd[1]);
        wait(&st);
        n = read(fd[0], b, 99);
        b[n < 0 ? 0 : n] = 0;
        YES(WIFEXITED(st) && WEXITSTATUS(st) == 3);
        is(b, "hi bye\n", "output of a child");
    }
    YES(setenv("LGN", "1", 1) == 0 && !strcmp(getenv("LGN"), "1") && !unsetenv("LGN") && !getenv("LGN"));
    if (!failures) puts("ok");
    return failures != 0;
}
