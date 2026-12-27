// Programs about the system, and small helpers for scripts.
#include <math.h>
#include <time.h>
#include "abi.h"
#include "tools.h"

extern int __syscall(int n, ...);
static int ask(char **argv, char *reply, int cap) {
    int r = __syscall(SYS_control, argv, reply, cap);
    if (r < 0) errno = -r;
    return r;
}
int control(char **argv) {
    static char reply[16384];
    int r = ask(argv, reply, sizeof reply);
    if (r < 0) return fail("request failed");
    if (r) { fprintf(stderr, "%s", reply); return r; }
    fputs(reply, stdout);
    return 0;
}
static char *slurp(const char *path) {
    FILE *f = fopen(path, "r");
    if (!f) { fail(path); exit(1); }
    char *s = read_all(f, NULL);
    fclose(f);
    return s;
}
static unsigned field(const char *text, const char *name) { const char *p = strstr(text, name); return p ? strtoul(p + strlen(name), NULL, 10) : 0; }

int t_clear(int argc, char **argv) { (void)argc, (void)argv; fputs("\033[H\033[2J", stdout); return 0; }
int t_dmesg(int argc, char **argv) { (void)argc, (void)argv; fputs(slurp("/proc/kmsg"), stdout); return 0; }
int t_hostname(int argc, char **argv) { (void)argc, (void)argv; puts("o(n)"); return 0; }
int t_whoami(int argc, char **argv) { (void)argc, (void)argv; puts("sub1inear"); return 0; }
int t_sync(int argc, char **argv) { (void)argc, (void)argv; return sync() ? failf("not everything could be saved") : 0; }
int t_uname(int argc, char **argv) {
    char *v = slurp("/proc/version"); // "sub1inear OS 1.0 i686, built with..."
    v[strcspn(v, ",\n")] = 0;
    if (argc > 1) printf("o(n) %s\n", v);
    else puts("o(n)");
    (void)argv;
    return 0;
}
int t_free(int argc, char **argv) {
    (void)argc, (void)argv;
    char *m = slurp("/proc/meminfo");
    printf("              total       used       free\n");
    printf("kernel:  %7u KiB %6u KiB %6u KiB\n", field(m, "MemTotal:"), field(m, "MemUsed:"), field(m, "MemFree:"));
    printf("programs:%7u KiB %6u KiB %6u KiB\n", field(m, "ProgMem:"), field(m, "ProgMem:") - field(m, "ProgFree:"), field(m, "ProgFree:"));
    return 0;
}
int t_uptime(int argc, char **argv) {
    (void)argc, (void)argv;
    unsigned t = ticks() / 1000;
    printf("up %u:%02u:%02u\n", t / 3600, t / 60 % 60, t % 60);
    return 0;
}
int t_log(int argc, char **argv) {
    (void)argc, (void)argv;
    FILE *f = fopen("/var/log/site.log", "r");
    bool tty = isatty(1);
    if (!f) return fail("/var/log/site.log");
    for (char *l; (l = get_line(f));) {
        int n = strcspn(l, " ");
        printf(tty ? "\033[33m%.*s\033[0m%s\n" : "%.*s%s\n", n, l, l + n);
    }
    return 0;
}
int t_neofetch(int argc, char **argv) {
    (void)argc, (void)argv;
    char info[9][120] = {{0}}, *cpu = slurp("/proc/cpuinfo"), *mem = slurp("/proc/meminfo"), size[60] = "", vendor[20] = "";
    char *display[] = {"display", NULL};
    int rows, cols = 80, up = ticks() / 1000;
    ask(display, size, sizeof size);
    size[strcspn(size, "\n")] = 0;
    sscanf(cpu, "vendor_id : %19s", vendor);
    if (tty_size(1, &rows, &cols)) cols = 80;
#define ROW(i, k, ...) snprintf(info[i] + sprintf(info[i], "\033[97m%-9s\033[0m", k), 80, __VA_ARGS__)
    sprintf(info[0], "\033[1;97msub1inear\033[0m@o(n)");
    sprintf(info[1], "\033[90mBuilding things close to the metal.\033[0m");
    ROW(3, "os", "sub1inear OS");
    ROW(4, "cpu", "%s @ %u MHz", vendor, field(strstr(cpu, "MHz"), "MHz   : "));
    ROW(5, "memory", "%u / %u MiB", (field(mem, "MemUsed:") + field(mem, "ProgMem:") - field(mem, "ProgFree:")) / 1024,
        (field(mem, "MemTotal:") + field(mem, "ProgMem:")) / 1024);
    ROW(6, "display", "%s", size);
    ROW(7, "uptime", "%dm %02ds", up / 60, up % 60);
    ROW(8, "speed", "\033[32mO(log n)\033[0m");
    for (int y = 0; y < 9; y++) { // the growth chart, 24 columns wide
        if (cols >= 68) {
            fputs(" \033[30m│\033[0m", stdout);
            for (int x = 0; x < 24; x++) {
                int lg = 8 - (int)(log(1 + 15 * (x + 1) / 24.0) / log(16) * 4.4), lin = 8 - x * 2 / 3, sq = 8 - x * x / 4;
                fputs(y == lg ? "\033[97m●" : y == lin ? "\033[34m·" : y == sq || (x == 5 && y < 3) ? "\033[31m·" : " ", stdout);
            }
            fputs("\033[0m   ", stdout);
        }
        puts(info[y]);
    }
    if (cols >= 68) puts(" \033[30m└────────────────────────\033[0m");
    return 0;
}

// ---- time --------------------------------------------------------------------------------------------
int t_date(int argc, char **argv) {
    char b[200];
    time_t t = time(NULL);
    if (argc > 1 && *argv[1] != '+') usage();
    strftime(b, sizeof b, argc > 1 ? argv[1] + 1 : "%a %b %e %H:%M:%S %Y", localtime(&t));
    puts(b);
    return 0;
}
int t_cal(int argc, char **argv) {
    time_t now = time(NULL);
    struct tm today = *localtime(&now), t = today;
    char b[40];
    if (argc == 3) t.tm_mon = atoi(argv[1]) - 1, t.tm_year = atoi(argv[2]) - 1900;
    else if (argc != 1) usage();
    if (t.tm_mon < 0 || t.tm_mon > 11 || t.tm_year < 71 || t.tm_year > 205) return failf("that is out of range");
    t.tm_mday = 1;
    t.tm_hour = 12;
    mktime(&t);
    int month = t.tm_mon;
    strftime(b, sizeof b, "%B %Y", &t);
    printf("%*s%s\nSu Mo Tu We Th Fr Sa\n%*s", (int)(20 - strlen(b)) / 2, "", b, t.tm_wday * 3, "");
    while (t.tm_mon == month) {
        bool hot = isatty(1) && t.tm_mday == today.tm_mday && t.tm_mon == today.tm_mon && t.tm_year == today.tm_year;
        printf("%s%2d%s%s", hot ? "\033[7m" : "", t.tm_mday, hot ? "\033[0m" : "", t.tm_wday == 6 ? "\n" : " ");
        t.tm_mday++;
        mktime(&t);
    }
    if (t.tm_wday) putchar('\n');
    return 0;
}
int t_sleep(int argc, char **argv) {
    if (argc < 2) usage();
    return msleep((unsigned)(strtod(argv[1], NULL) * 1000)) ? 1 : 0;
}

// ---- for scripts ------------------------------------------------------------------------------------------
int t_yes(int argc, char **argv) { for (;;) if (puts(argc > 1 ? argv[1] : "y") == EOF) return 1; }
int t_seq(int argc, char **argv) {
    if (argc < 2 || argc > 4) usage();
    double from = argc > 2 ? atof(argv[1]) : 1, by = argc > 3 ? atof(argv[2]) : 1, to = atof(argv[argc - 1]);
    if (!by) return failf("the step cannot be 0");
    for (int i = 0; by > 0 ? from + i * by <= to + 1e-9 : from + i * by >= to - 1e-9; i++) printf("%g\n", from + i * by);
    return 0;
}
int t_env(int argc, char **argv) {
    int i = 1;
    for (; i < argc && strchr(argv[i], '='); i++) { char *eq = strchr(argv[i], '='); *eq = 0; setenv(argv[i], eq + 1, 1); }
    if (i == argc) { for (char **e = environ; *e; e++) puts(*e); return 0; }
    execvp(argv[i], argv + i);
    return fail(argv[i]), 127;
}
int t_which(int argc, char **argv) {
    int r = 0;
    for (int i = 1; i < argc; i++) {
        char b[256];
        struct stat st;
        snprintf(b, sizeof b, "/bin/%s", argv[i]);
        if (stat(b, &st)) r = 1;
        else puts(b);
    }
    return r;
}
int t_expr(int argc, char **argv) {
    if (argc != 4) usage();
    long a = atol(argv[1]), b = atol(argv[3]), v;
    int c = strspn(argv[1], "-0123456789") == strlen(argv[1]) && strspn(argv[3], "-0123456789") == strlen(argv[3]) ? (a > b) - (a < b) : strcmp(argv[1], argv[3]);
    char *o = argv[2];
    if ((*o == '/' || *o == '%') && !b) return failf("division by zero"), 2;
    v = *o == '+' ? a + b : *o == '-' ? a - b : *o == '*' ? a * b : *o == '/' ? a / b : *o == '%' ? a % b : !strcmp(o, "=") ? !c : !strcmp(o, "!=") ? !!c
        : !strcmp(o, "<") ? c < 0 : !strcmp(o, ">") ? c > 0 : !strcmp(o, "<=") ? c <= 0 : !strcmp(o, ">=") ? c >= 0 : (usage(), 0L);
    printf("%ld\n", v);
    return !v;
}
int t_xargs(int argc, char **argv) {
    char *values[26] = {0}, *say[] = {"xargs", "echo", NULL};
    options(&argc, &argv, "n:", values);
    if (argc < 2) argv = say, argc = 2;
    int n, limit = values['n' - 'a'] ? atoi(values['n' - 'a']) : 1000, r = 0, k = argc - 1;
    char *text = read_all(stdin, &n), *p = text;
    char **args = need(malloc((argc + limit + 1) * sizeof *args));
    memcpy(args, argv + 1, k * sizeof *args);
    for (bool more = true; more;) {
        int have = k;
        while (have < k + limit) {
            while (isspace((unsigned char)*p)) p++;
            if (!*p) { more = false; break; }
            char *out = args[have++] = p, quote = 0, *q = p;
            for (; *q && (quote || !isspace((unsigned char)*q)); q++)
                if (quote ? *q == quote : *q == '"' || *q == '\'') quote = quote ? 0 : *q;
                else *out++ = *q;
            p = *q ? q + 1 : q;
            *out = 0;
        }
        if (have == k) break;
        args[have] = NULL;
        fflush(stdout);
        int status, pid = fork();
        if (!pid) { execvp(args[0], args); _exit((fail(args[0]), 127)); }
        while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
        if (status) r = 123;
    }
    return r;
}
