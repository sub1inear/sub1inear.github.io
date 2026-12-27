// The command line, messages, and memory.
#include "cc.h"
#include <unistd.h>

int nerrors, no_warnings, strict;
static int color;

// ---- memory and text ------------------------------------------------------------------------
void *alloc(int n) {
    static char *at;
    static int left;
    n = (n + 7) & ~7;
    if (n > left) {
        int size = MAX(n, 1 << 18);
        char *p = calloc(1, size);
        if (!p) fail("out of memory");
        if (size > 1 << 18) return p;
        at = p;
        left = size;
    }
    char *r = at;
    at += n;
    left -= n;
    return r;
}
char *copy_text(const char *s, int n) { char *d = alloc(n + 1); memcpy(d, s, n); return d; }
char *format(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(NULL, 0, fmt, ap);
    va_end(ap);
    char *s = alloc(n + 1);
    va_start(ap, fmt);
    vsnprintf(s, n + 1, fmt, ap);
    va_end(ap);
    return s;
}
void put(struct buf *b, const void *p, int n) {
    if (b->n + n > b->cap) {
        b->cap = (b->n + n) * 2 + 256;
        b->p = realloc(b->p, b->cap);
        if (!b->p) fail("out of memory");
    }
    if (n) memcpy(b->p + b->n, p, n);
    b->n += n;
}
char *read_file(const char *path, int *size) {
    FILE *f = fopen(path, "rb");
    struct buf b;
    char part[4096];
    size_t n;
    if (!f) return NULL;
    memset(&b, 0, sizeof b);
    while ((n = fread(part, 1, sizeof part, f)) > 0) put(&b, part, n);
    int bad = ferror(f);
    fclose(f);
    if (bad) return NULL; // a folder, for one
    if (size) *size = b.n;
    put(&b, "\0", 2); // the text may grow by a newline
    return (char *)b.p;
}

// ---- messages -----------------------------------------------------------------------------------
static void message(Tok *t, const char *kind, const char *paint, const char *fmt, va_list ap) {
    const char *bold = color ? "\033[1m" : "", *off = color ? "\033[0m" : "";
    fflush(stdout);
    t = t ? t->at : NULL;
    if (t) {
        const char *line = t->s;
        int inside = t->text && t->s >= t->text;
        while (inside && line > t->text && line[-1] != '\n') line--;
        fprintf(stderr, "%s%s:%d:%d: ", bold, t->file, t->line, inside ? (int)(t->s - line) + 1 : 1);
        fprintf(stderr, "%s%s: %s%s", color ? paint : "", kind, off, bold);
        vfprintf(stderr, fmt, ap);
        fprintf(stderr, "%s\n", off);
        if (!inside || t->kind == T_EOF) return;
        fprintf(stderr, "    %.*s\n    ", (int)strcspn(line, "\n"), line);
        for (; line < t->s; line++) fputc(*line == '\t' ? '\t' : ' ', stderr);
        fprintf(stderr, "%s^", color ? paint : "");
        for (int i = 1; i < t->len && t->s[i] != '\n'; i++) fputc('~', stderr);
        fprintf(stderr, "%s\n", off);
        return;
    }
    fprintf(stderr, "%scc: %s%s: %s", bold, color ? paint : "", kind, off);
    vfprintf(stderr, fmt, ap);
    fputc('\n', stderr);
}
void error_at(Tok *t, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    message(t, "error", "\033[31m", fmt, ap);
    va_end(ap);
    if (++nerrors >= 20) fail("too many errors");
}
void warn_at(Tok *t, const char *fmt, ...) {
    va_list ap;
    if (no_warnings) return;
    va_start(ap, fmt);
    message(t, "warning", "\033[33m", fmt, ap);
    va_end(ap);
}
static const char *program; // to delete if something goes wrong
void fail(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    message(NULL, "error", "\033[31m", fmt, ap);
    va_end(ap);
    if (program) remove(program);
    exit(1);
}

// ---- command line --------------------------------------------------------------------------------------
static const char usage[] =
    "usage: cc [options] file.c ...\n"
    "  -o NAME     name of the program (a.out)\n"
    "  -run        run the program right away; what follows the file is for it\n"
    "  -c          only make object files (.o)\n"
    "  -E          only run the preprocessor\n"
    "  -I DIR      look for #include files there too\n"
    "  -D NAME=V   define a macro; -U NAME removes one\n"
    "  -l NAME     use the library /usr/lib/libNAME.a\n"
    "  -ansi       nothing but ANSI C: no // comments, no declarations in for\n"
    "  -w          no warnings\n";
static int ends(const char *s, const char *end) { int n = strlen(s), k = strlen(end); return n > k && !strcmp(s + n - k, end); }
int main(int argc, char **argv) {
    const char *out = NULL, *files[256], *libs[32], *macros[128];
    char undefine[128];
    int nmacros = 0, compiled = 0, nfiles = 0, nlibs = 0, only_objects = 0, only_text = 0, run = 0, rest = argc;
    color = isatty(2);
    for (int i = 1; i < argc; i++) {
        char *a = argv[i], *value = NULL;
        if (a[0] != '-' || !a[1]) {
            if (nfiles == LEN(files)) fail("too many files");
            files[nfiles++] = a;
            if (run) { rest = i + 1; break; }
            continue;
        }
        if (strchr("oIDUl", a[1])) {
            value = a[2] ? a + 2 : i + 1 < argc ? argv[++i] : NULL;
            if (!value) fail("%s needs a value", a);
        }
        if (a[1] == 'o') out = value;
        else if (a[1] == 'I') pp_include_dir(value);
        else if (a[1] == 'D' || a[1] == 'U') { if (nmacros == LEN(macros)) fail("too many macros"); undefine[nmacros] = a[1] == 'U'; macros[nmacros++] = value; }
        else if (a[1] == 'l') { if (strcmp(value, "m") && strcmp(value, "c") && nlibs < LEN(libs)) libs[nlibs++] = value; }
        else if (!strcmp(a, "-c")) only_objects = 1;
        else if (!strcmp(a, "-E")) only_text = 1;
        else if (!strcmp(a, "-run")) run = 1;
        else if (!strcmp(a, "-w")) no_warnings = 1;
        else if (!strcmp(a, "-ansi")) strict = 1;
        else if (!strcmp(a, "-h") || !strcmp(a, "--help")) { fputs(usage, stdout); return 0; }
        else if (a[1] != 'O' && a[1] != 'W' && a[1] != 'g' && a[1] != 's' && strcmp(a, "-pedantic")) fail("there is no option %s; see cc -h", a);
    }
    if (!nfiles) { fputs(usage, stderr); return 1; }
    if (only_objects && out && nfiles > 1) fail("-c with -o takes one file");
    pp_include_dir("/usr/include");
    for (int i = 0; i < nfiles; i++) {
        const char *path = files[i];
        if (ends(path, ".o")) {
            int size;
            char *data = read_file(path, &size);
            if (!data) fail("cannot read %s", path);
            link_object(data, size, path);
            continue;
        }
        if (ends(path, ".a")) { link_archive(path); continue; }
        if (compiled++) pp_reset();
        else pp_init();
        for (int k = 0; k < nmacros; k++) if (undefine[k]) pp_undef(macros[k]); else pp_define(macros[k]);
        Tok *t = preprocess(path);
        if (only_text) { print_tokens(t, stdout); continue; }
        if (nerrors) continue;
        struct buf object;
        memset(&object, 0, sizeof object);
        obj_reset();
        parse(t);
        if (!nerrors) obj_write(&object, path);
        if (nerrors) continue;
        if (!only_objects) { link_object((char *)object.p, object.n, path); continue; }
        const char *slash = strrchr(path, '/'), *name = slash ? slash + 1 : path;
        char *to = out ? (char *)out : format("%.*s.o", ends(name, ".c") ? (int)strlen(name) - 2 : (int)strlen(name), name);
        FILE *f = fopen(to, "wb");
        if (!f || fwrite(object.p, 1, object.n, f) != (size_t)object.n || fclose(f)) fail("cannot write %s", to);
    }
    if (nerrors) return 1;
    if (only_objects || only_text) return 0;
    for (int i = 0; i < nlibs; i++) link_archive(format("/usr/lib/lib%s.a", libs[i]));
    link_archive("/usr/lib/libc.a");
    if (!run) { program = out ? out : "a.out"; link_program(program); return nerrors != 0; }
    char *temp = format("/tmp/cc-run-%d", getpid()), **args = alloc((argc - rest + 2) * sizeof *args);
    link_program(temp);
    if (nerrors) return 1;
    args[0] = (char *)files[0];
    for (int i = rest; i < argc; i++) args[i - rest + 1] = argv[i];
    int status, pid = fork();
    if (!pid) { execve(temp, args, environ); _exit(127); }
    while (waitpid(pid, &status, 0) == pid && WIFSTOPPED(status)) ;
    remove(temp);
    return WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
}
