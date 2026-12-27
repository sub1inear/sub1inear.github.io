// Most programs in /bin are this one, under different names.
#include <stdarg.h>
#include "tools.h"

const char *tool;
bool line_ended;
static const struct { const char *name; int (*f)(int, char **); const char *args, *help; } tools[] = {
#define T(name, args, help) {#name, t_##name, args, help},
#define C(name, args, help) {#name, NULL, args, help},
#include "tools.def"
};
#define COUNT (int)(sizeof tools / sizeof *tools)

int fail(const char *what) {
    fflush(stdout);
    fprintf(stderr, "%s: %s: %s\n", tool, what, strerror(errno));
    return 1;
}
int failf(const char *fmt, ...) {
    char b[300];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(b, sizeof b, fmt, ap);
    va_end(ap);
    fflush(stdout);
    fprintf(stderr, "%s: %s\n", tool, b);
    return 1;
}
static int find(const char *name) { for (int i = 0; i < COUNT; i++) if (!strcmp(tools[i].name, name)) return i; return -1; }
int usage(void) {
    int i = find(tool);
    fprintf(stderr, "usage: %s %s\n       %s\n", tool, tools[i].args, tools[i].help);
    exit(2);
}
void *need(void *p) { if (!p) failf("out of memory"), exit(1); return p; }
unsigned options(int *argc, char ***argv, const char *known, char **values) {
    unsigned got = 0;
    int i = 1;
    for (; i < *argc && (*argv)[i][0] == '-' && (*argv)[i][1]; i++) {
        if (!strcmp((*argv)[i], "--")) { i++; break; }
        for (char *p = (*argv)[i] + 1; *p; p++) {
            if (isdigit((unsigned char)*p) && strchr(known, 'n') && strstr(known, "n:")) { // head -5
                got |= 1u << ('n' - 'a');
                values['n' - 'a'] = p;
                break;
            }
            const char *k = *p == ':' ? NULL : strchr(known, *p);
            if (!k) usage();
            int bit = tolower((unsigned char)*p) - 'a';
            got |= 1u << bit;
            if (k[1] != ':') continue;
            if (p[1]) values[bit] = p + 1;
            else if (i + 1 < *argc) values[bit] = (*argv)[++i];
            else usage();
            break;
        }
    }
    (*argv)[i - 1] = (*argv)[0];
    *argv += i - 1;
    *argc -= i - 1;
    return got;
}
char *get_line(FILE *f) {
    static char *b;
    static int cap;
    int n = 0, c;
    while ((c = getc(f)) != EOF && c != '\n') {
        if (n + 2 > cap) b = need(realloc(b, cap = cap * 2 + 200));
        b[n++] = c;
    }
    line_ended = c == '\n';
    if (c == EOF && !n) return NULL;
    if (!b) b = need(malloc(cap = 200));
    b[n] = 0;
    return b;
}
int each_file(int argc, char **argv, int (*f)(FILE *in, const char *name)) {
    int r = 0;
    if (argc < 2) return f(stdin, NULL);
    for (int i = 1; i < argc; i++) {
        struct stat st;
        if (!strcmp(argv[i], "-")) { r |= f(stdin, "-"); continue; }
        FILE *in = fopen(argv[i], "r");
        if (in && !fstat(fileno(in), &st) && st.st_isdir) fclose(in), in = NULL, errno = EISDIR;
        if (!in) { r = fail(argv[i]); continue; }
        r |= f(in, argv[i]);
        fclose(in);
    }
    return r;
}
char *read_all(FILE *f, int *len) {
    int cap = 4096, n = 0, k;
    char *b = need(malloc(cap));
    while ((k = fread(b + n, 1, cap - n - 1, f)) > 0)
        if ((n += k) > cap / 2) b = need(realloc(b, cap *= 2));
    b[n] = 0;
    if (len) *len = n;
    return b;
}
int main(int argc, char **argv) {
    char *slash = strrchr(argv[0], '/');
    tool = slash ? slash + 1 : argv[0];
    int i = find(tool);
    if (i < 0 && argc > 1) tool = argv[1], argv++, argc--, i = find(tool);
    if (i < 0) { fprintf(stderr, "tools: no tool called %s\n", tool); return 127; }
    if (argc == 2 && !strcmp(argv[1], "--help")) {
        printf("%s %s\n  %s\n", tool, tools[i].args, tools[i].help);
        return 0;
    }
    argv[0] = (char *)tool;
    int r = tools[i].f ? tools[i].f(argc, argv) : control(argv);
    return fflush(stdout) ? 1 : r;
}
