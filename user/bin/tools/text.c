// Programs that read text and write text.
#include "tools.h"

#define BIT(c) (1u << ((c) - 'a'))
static unsigned flags;
static int count = 10, number;
static bool tty;

static int cat(FILE *f, const char *name) {
    (void)name;
    char b[4096];
    if (flags) {
        for (char *l; (l = get_line(f));) printf("%6d  %s%s", ++number, l, line_ended ? "\n" : "");
        return 0;
    }
    for (int n; (n = fread(b, 1, sizeof b, f)) > 0;) if (fwrite(b, 1, n, stdout) != (size_t)n) return 1;
    return ferror(f);
}
int t_cat(int argc, char **argv) { flags = options(&argc, &argv, "n", NULL); return each_file(argc, argv, cat); }
int t_nl(int argc, char **argv) { flags = 1; return each_file(argc, argv, cat); }
static int files;
static void title(const char *name) { if (files > 1) printf("%s==> %s <==\n", number++ ? "\n" : "", name ? name : "input"); }
static int head(FILE *f, const char *name) {
    title(name);
    char *l;
    for (int i = 0; i < count && (l = get_line(f)); i++) printf("%s\n", l);
    return 0;
}
static int tail(FILE *f, const char *name) {
    title(name);
    int from = 0, n;
    char *b = read_all(f, &n);
    if (count < 0) return 0;
    int at = n, lines = 0;
    while (at > 0) { if (b[at - 1] == '\n' && at < n && ++lines == count) break; at--; }
    from = count ? at : n;
    fwrite(b + from, 1, n - from, stdout);
    free(b);
    return 0;
}
static int with_count(int argc, char **argv, int (*f)(FILE *, const char *)) {
    char *values[26] = {0};
    if (options(&argc, &argv, "n:", values)) count = atoi(values['n' - 'a']);
    files = argc - 1;
    return each_file(argc, argv, f);
}
int t_head(int argc, char **argv) { return with_count(argc, argv, head); }
int t_tail(int argc, char **argv) { return with_count(argc, argv, tail); }
static unsigned total[3];
static void counts(unsigned *v, const char *name) {
    static const char order[] = "lwc";
    for (int i = 0; i < 3; i++) if (!flags || (flags & BIT(order[i]))) printf("%7u ", v[i]);
    printf("%s\n", name ? name : "");
}
static int wc(FILE *f, const char *name) {
    unsigned v[3] = {0};
    int c, in = 0;
    for (; (c = getc(f)) != EOF; v[2]++) {
        v[0] += c == '\n';
        v[1] += !isspace(c) && !in;
        in = !isspace(c);
    }
    counts(v, name);
    for (int i = 0; i < 3; i++) total[i] += v[i];
    return 0;
}
int t_wc(int argc, char **argv) {
    flags = options(&argc, &argv, "lwc", NULL);
    int r = each_file(argc, argv, wc);
    if (argc > 2) counts(total, "total");
    return r;
}

// ---- grep ------------------------------------------------------------------------------------------
static struct regex *pattern;
static bool names;
static int hits;
static int grep(FILE *f, const char *name) {
    int n = 0, found = 0, caps[20];
    for (char *l; (l = get_line(f));) {
        n++;
        if (regex_find(pattern, l, 0, caps) == !!(flags & BIT('v'))) continue;
        found++;
        hits++;
        if (flags & BIT('q')) exit(0);
        if (flags & (BIT('c') | BIT('l'))) { if (flags & BIT('l')) break; continue; }
        if (names) printf(tty ? "\033[34m%s\033[0m:" : "%s:", name ? name : "input");
        if (flags & BIT('n')) printf(tty ? "\033[90m%d\033[0m:" : "%d:", n);
        bool only = flags & BIT('o');
        if ((!tty && !only) || (flags & BIT('v'))) { puts(l); continue; }
        int at = 0;
        do { // colour each match, or print nothing else
            if (!only) fwrite(l + at, 1, caps[0] - at, stdout);
            printf(tty ? "\033[1;31m%.*s\033[0m%s" : "%.*s%s", caps[1] - caps[0], l + caps[0], only ? "\n" : "");
            at = caps[1];
            if (caps[1] == caps[0]) { if (!l[at]) break; if (!only) putchar(l[at]); at++; }
        } while (l[at] && regex_find(pattern, l, at, caps));
        if (!only) puts(l + at);
    }
    if (flags & BIT('c')) names ? printf("%s:%d\n", name, found) : printf("%d\n", found);
    if ((flags & BIT('l')) && found) puts(name ? name : "input");
    return 0;
}
static void grep_dir(const char *path) {
    DIR *d = opendir(path);
    char b[256];
    if (!d) { char *one[] = {"", (char *)path}; each_file(2, one, grep); return; }
    for (struct dirent *e; (e = readdir(d));) { snprintf(b, sizeof b, "%s/%s", path, e->d_name); grep_dir(b); }
    closedir(d);
}
int t_grep(int argc, char **argv) {
    char *values[26] = {0}, whole[600];
    flags = options(&argc, &argv, "ivclnrwoqEhe:", values) ;
    const char *p = values['e' - 'a'];
    if (!p) { if (argc < 2) usage(); p = argv[1]; argv++, argc--; }
    if (flags & BIT('w')) snprintf(whole, sizeof whole, "\\b(%s)\\b", p), p = whole;
    if (!(pattern = regex_new(p, flags & BIT('i')))) return failf("%s: not a valid pattern", p), 2;
    tty = isatty(1);
    names = (argc > 2 || (flags & BIT('r'))) && !(flags & BIT('h'));
    if (flags & BIT('r')) for (int i = 1; i < (argc > 1 ? argc : 2); i++) grep_dir(argc > 1 ? argv[i] : ".");
    else if (each_file(argc, argv, grep) && !hits) return 2;
    return !hits;
}

// ---- sort, uniq, and the like -------------------------------------------------------------------------
static char **lines;
static int nlines;
static int load(FILE *f, const char *name) {
    static int cap;
    (void)name;
    for (char *l; (l = get_line(f)); lines[nlines++] = need(strdup(l)))
        if (nlines == cap) lines = need(realloc(lines, (cap = cap * 2 + 100) * sizeof *lines));
    return 0;
}
static int key_field;
static const char *key_of(const char *s) {
    for (int i = 1; i < key_field; i++) { while (*s == ' ' || *s == '\t') s++; while (*s && *s != ' ' && *s != '\t') s++; }
    if (key_field) while (*s == ' ' || *s == '\t') s++;
    return s;
}
static int order(const char *a, const char *b) {
    const char *x = key_of(a), *y = key_of(b);
    int c = 0;
    if (flags & BIT('n')) { double p = strtod(x, NULL), q = strtod(y, NULL); c = (p > q) - (p < q); }
    else if (flags & BIT('f')) { while (*x && tolower((unsigned char)*x) == tolower((unsigned char)*y)) x++, y++; c = tolower((unsigned char)*x) - tolower((unsigned char)*y); }
    else c = strcmp(x, y);
    return c;
}
static int by_line(const void *a, const void *b) {
    const char *x = *(char *const *)a, *y = *(char *const *)b;
    int c = order(x, y);
    if (!c) c = strcmp(x, y);
    return flags & BIT('r') ? -c : c;
}
int t_sort(int argc, char **argv) {
    char *values[26] = {0};
    flags = options(&argc, &argv, "nrufk:", values);
    if (values['k' - 'a']) key_field = atoi(values['k' - 'a']);
    int r = each_file(argc, argv, load);
    if (nlines) qsort(lines, nlines, sizeof *lines, by_line);
    for (int i = 0; i < nlines; i++)
        if (!(flags & BIT('u')) || !i || order(lines[i - 1], lines[i])) puts(lines[i]);
    return r;
}
int t_uniq(int argc, char **argv) {
    flags = options(&argc, &argv, "cd", NULL);
    int r = each_file(argc, argv, load);
    for (int i = 0, n; i < nlines; i += n) {
        for (n = 1; i + n < nlines && !strcmp(lines[i], lines[i + n]);) n++;
        if ((flags & BIT('d')) && n < 2) continue;
        if (flags & BIT('c')) printf("%7d ", n);
        puts(lines[i]);
    }
    return r;
}
int t_tac(int argc, char **argv) { int r = each_file(argc, argv, load); while (nlines) puts(lines[--nlines]); return r; }
static int rev(FILE *f, const char *name) {
    (void)name;
    for (char *l; (l = get_line(f)); putchar('\n')) for (int i = strlen(l); i--;) putchar(l[i]);
    return 0;
}
int t_rev(int argc, char **argv) { return each_file(argc, argv, rev); }
static int fold(FILE *f, const char *name) {
    (void)name;
    for (char *l; (l = get_line(f));)
        do { int n = strlen(l) < (size_t)count ? (int)strlen(l) : count; printf("%.*s\n", n, l); l += n; } while (*l);
    return 0;
}
int t_fold(int argc, char **argv) {
    char *values[26] = {0};
    count = options(&argc, &argv, "w:", values) ? atoi(values['w' - 'a']) : 80;
    return count < 1 ? usage() : each_file(argc, argv, fold);
}

static unsigned char keep[1024];
static char separator = '\t';
static int cut(FILE *f, const char *name) {
    (void)name;
    for (char *l; (l = get_line(f)); putchar('\n')) {
        if (flags & BIT('c')) { for (int i = 0; l[i]; i++) if (keep[i + 1 < 1023 ? i + 1 : 1023]) putchar(l[i]); continue; }
        if (!strchr(l, separator)) { fputs(l, stdout); continue; }
        bool any = false;
        for (int i = 1;; i++) {
            int n = strchr(l, separator) ? strchr(l, separator) - l : (int)strlen(l);
            if (keep[i < 1023 ? i : 1023]) { if (any) putchar(separator); fwrite(l, 1, n, stdout); any = true; }
            if (!l[n]) break;
            l += n + 1;
        }
    }
    return 0;
}
int t_cut(int argc, char **argv) {
    char *values[26] = {0};
    flags = options(&argc, &argv, "f:c:d:", values);
    char *p = flags & BIT('c') ? values['c' - 'a'] : values['f' - 'a'];
    if (!p) usage();
    if (values['d' - 'a']) separator = *values['d' - 'a'];
    while (*p) { // 1,3-5,7-
        int a = isdigit((unsigned char)*p) ? strtol(p, &p, 10) : 1, b = a;
        if (*p == '-') b = isdigit((unsigned char)*++p) ? strtol(p, &p, 10) : 1023;
        for (int i = a; i <= b && i < 1024; i++) keep[i] = 1;
        if (*p && *p++ != ',') usage();
    }
    return each_file(argc, argv, cut);
}
static int char_set(const char *s, unsigned char *out) { // a-z, \n, [:upper:]
    int n = 0;
    while (*s && n < 256) {
        static const struct { const char *name; int (*f)(int); } classes[] = {{"[:upper:]", isupper}, {"[:lower:]", islower},
            {"[:digit:]", isdigit}, {"[:alpha:]", isalpha}, {"[:alnum:]", isalnum}, {"[:space:]", isspace}, {"[:punct:]", ispunct}};
        int k = 0;
        while (k < 7 && strncmp(s, classes[k].name, strlen(classes[k].name))) k++;
        if (k < 7) { for (int c = 0; c < 256 && n < 256; c++) if (classes[k].f(c)) out[n++] = c; s += strlen(classes[k].name); continue; }
        int c = (unsigned char)*s++;
        if (c == '\\' && *s) { c = *s == 'n' ? '\n' : *s == 't' ? '\t' : *s == 'r' ? '\r' : (unsigned char)*s; s++; }
        if (*s == '-' && s[1]) { int d = (unsigned char)s[1]; for (; c <= d && n < 256; c++) out[n++] = c; s += 2; }
        else out[n++] = c;
    }
    return n;
}
int t_tr(int argc, char **argv) {
    unsigned char a[256], b[256], map[256], in[256] = {0}, squeeze[256] = {0};
    flags = options(&argc, &argv, "dscC", NULL);
    if (argc < 2 || (argc < 3 && !(flags & (BIT('d') | BIT('s'))))) usage();
    int na = char_set(argv[1], a), nb = argc > 2 ? char_set(argv[2], b) : 0, lastc = -1, c;
    for (int i = 0; i < na; i++) in[a[i]] = 1;
    if (flags & BIT('c')) { na = 0; for (int i = 0; i < 256; i++) if ((in[i] = !in[i])) a[na++] = i; }
    for (int i = 0; i < 256; i++) map[i] = i;
    if (nb && !(flags & BIT('d'))) for (int i = 0; i < na; i++) map[a[i]] = b[i < nb ? i : nb - 1];
    for (int i = 0; i < (nb ? nb : na); i++) squeeze[nb ? b[i] : a[i]] = 1;
    while ((c = getchar()) != EOF) {
        if ((flags & BIT('d')) && in[c]) continue;
        c = map[c];
        if ((flags & BIT('s')) && c == lastc && squeeze[c]) continue;
        putchar(lastc = c);
    }
    return 0;
}
int t_tee(int argc, char **argv) {
    FILE *f[16];
    int n = 0, c, r = 0;
    flags = options(&argc, &argv, "a", NULL);
    for (int i = 1; i < argc && n < 16; i++) if ((f[n] = fopen(argv[i], flags ? "a" : "w"))) n++; else r = fail(argv[i]);
    while ((c = getchar()) != EOF) { putchar(c); for (int i = 0; i < n; i++) putc(c, f[i]); }
    return r;
}
static int hexdump(FILE *f, const char *name) {
    unsigned char b[16];
    unsigned at = 0;
    (void)name;
    for (int n; (n = fread(b, 1, 16, f)) > 0; at += n) {
        printf("%08x ", at);
        for (int i = 0; i < 16; i++) { if (i == 8) putchar(' '); i < n ? printf(" %02x", b[i]) : printf("   "); }
        fputs("  |", stdout);
        for (int i = 0; i < n; i++) putchar(isprint(b[i]) ? b[i] : '.');
        puts("|");
    }
    printf("%08x\n", at);
    return 0;
}
int t_hexdump(int argc, char **argv) { return each_file(argc, argv, hexdump); }

// ---- comparing -------------------------------------------------------------------------------------------
int t_cmp(int argc, char **argv) {
    if (argc != 3) usage();
    FILE *a = fopen(argv[1], "r"), *b = fopen(argv[2], "r");
    if (!a || !b) return fail(argv[a ? 2 : 1]), 2;
    for (int at = 1, line = 1;; at++) {
        int x = getc(a), y = getc(b);
        if (x != y) return printf("%s %s differ: byte %d, line %d\n", argv[1], argv[2], at, line), 1;
        if (x == EOF) return 0;
        line += x == '\n';
    }
}
int t_diff(int argc, char **argv) {
    char **v[2];
    int n[2], start = 0;
    if (argc != 3) usage();
    for (int i = 0; i < 2; i++) {
        FILE *f = fopen(argv[i + 1], "r");
        if (!f) return fail(argv[i + 1]), 2;
        nlines = 0;
        load(f, NULL);
        v[i] = need(malloc((nlines + 1) * sizeof **v));
        if (nlines) memcpy(v[i], lines, nlines * sizeof **v);
        n[i] = nlines;
        fclose(f);
    }
    while (start < n[0] && start < n[1] && !strcmp(v[0][start], v[1][start])) start++;
    while (n[0] > start && n[1] > start && !strcmp(v[0][n[0] - 1], v[1][n[1] - 1])) n[0]--, n[1]--;
    int a = n[0] - start, b = n[1] - start;
    if (!a && !b) return 0;
    if ((double)a * b > 6e6) return puts("the files are very different"), 1;
    unsigned short *t = need(calloc((a + 1) * (b + 1), sizeof *t)); // longest common part from here on
#define T(i, j) t[(i) * (b + 1) + (j)]
    char **x = v[0] + start, **y = v[1] + start;
    for (int i = a; i--;) for (int j = b; j--;) T(i, j) = !strcmp(x[i], y[j]) ? T(i + 1, j + 1) + 1 : T(i + 1, j) > T(i, j + 1) ? T(i + 1, j) : T(i, j + 1);
    tty = isatty(1);
    for (int i = 0, j = 0; i < a || j < b;) {
        if (i < a && j < b && !strcmp(x[i], y[j])) { i++, j++; continue; }
        int i0 = i, j0 = j;
        while ((i < a || j < b) && !(i < a && j < b && !strcmp(x[i], y[j]))) if (j == b || (i < a && T(i + 1, j) >= T(i, j + 1))) i++; else j++;
        if (tty) fputs("\033[90m", stdout);
        if (i - i0 > 1) printf("%d,%d", start + i0 + 1, start + i); else printf("%d", start + (i > i0 ? i : i0));
        putchar(i == i0 ? 'a' : j == j0 ? 'd' : 'c');
        if (j - j0 > 1) printf("%d,%d", start + j0 + 1, start + j); else printf("%d", start + (j > j0 ? j : j0));
        puts(tty ? "\033[0m" : "");
        for (int k = i0; k < i; k++) printf(tty ? "\033[31m< %s\033[0m\n" : "< %s\n", x[k]);
        if (i > i0 && j > j0) puts("---");
        for (int k = j0; k < j; k++) printf(tty ? "\033[32m> %s\033[0m\n" : "> %s\n", y[k]);
    }
    return 1;
#undef T
}

// ---- sed ---------------------------------------------------------------------------------------------------
struct address { int line; struct regex *re; }; // line: number, -1 for $
struct command { struct address a, b; int naddr; bool not, active, all, print, fold; char op; struct regex *re; char *text; int nth, target; char label[20]; };
static struct command script[100];
static int ncommands;
static struct str { char *s; int n, cap; } space, held;
static void append(struct str *b, const char *s, int n) {
    if (b->n + n + 1 > b->cap) b->s = need(realloc(b->s, b->cap = (b->n + n + 1) * 2));
    memcpy(b->s + b->n, s, n);
    b->s[b->n += n] = 0;
}
static const char *part(const char *p, char end, char **out) { // up to an unescaped end
    char *b = need(malloc(strlen(p) + 1)), *q = b;
    for (; *p && *p != end; *q++ = *p++) if (*p == '\\' && p[1]) { if (p[1] == end) p++; else *q++ = *p++; }
    *q = 0;
    *out = b;
    if (!*p) failf("unfinished command"), exit(2);
    return p + 1;
}
static struct regex *compile(const char *s, bool fold) { struct regex *r = regex_new(s, fold); if (!r) failf("%s: not a valid pattern", s), exit(2); return r; }
static const char *address(const char *p, struct address *a, int *n) {
    char *s;
    if (isdigit((unsigned char)*p)) a->line = strtol(p, (char **)&p, 10), ++*n;
    else if (*p == '$') a->line = -1, p++, ++*n;
    else if (*p == '/') p = part(p + 1, '/', &s), a->re = compile(s, false), ++*n;
    return p;
}
static void sed_parse(const char *p) {
    int open[10], depth = 0;
    for (;;) {
        while (*p == ' ' || *p == ';' || *p == '\n' || *p == '\t') p++;
        if (!*p || *p == '#') break;
        if (ncommands == 99) failf("too many commands"), exit(2);
        struct command *c = &script[ncommands];
        p = address(p, &c->a, &c->naddr);
        if (*p == ',' && c->naddr) p = address(p + 1, &c->b, &c->naddr);
        while (*p == ' ') p++;
        if (*p == '!') c->not = true, p++;
        c->op = *p++;
        ncommands++;
        if (c->op == 's' || c->op == 'y') {
            char end = *p++, *from;
            p = part(p, end, &from);
            p = part(p, end, &c->text);
            for (; *p && !strchr(" ;\n}", *p); p++)
                if (*p == 'g') c->all = true;
                else if (*p == 'p') c->print = true;
                else if (*p == 'i' || *p == 'I') c->fold = true;
                else if (isdigit((unsigned char)*p)) c->nth = strtol(p, (char **)&p, 10), p--;
                else failf("s: unknown flag %c", *p), exit(2);
            if (c->op == 's') c->re = compile(from, c->fold);
            else if (strlen(from) != strlen(c->text)) failf("y: the lists differ in length"), exit(2);
            else { char *both = need(malloc(strlen(from) * 2 + 1)); sprintf(both, "%s%s", from, c->text); c->text = both; }
        } else if (strchr("aic", c->op)) {
            if (*p == '\\') p++;
            while (*p == ' ' || *p == '\n') p++;
            int n = strcspn(p, "\n");
            c->text = need(calloc(1, n + 1));
            memcpy(c->text, p, n);
            p += n;
        } else if (strchr(":bt", c->op)) {
            while (*p == ' ') p++;
            int n = strcspn(p, " ;\n}");
            snprintf(c->label, sizeof c->label, "%.*s", n, p);
            p += n;
        } else if (c->op == '{') { if (depth < 10) open[depth++] = ncommands - 1; }
        else if (c->op == '}') { if (!depth) failf("unexpected }"), exit(2); script[open[--depth]].target = ncommands - 1; }
        else if (!strchr("dDpPqnNhHgGx=", c->op)) failf("unknown command %c", c->op), exit(2);
    }
    if (depth) failf("missing }"), exit(2);
}
static int line_number;
static char *ahead;
static bool ahead_newline, has_newline;
static bool pull(FILE *f, struct str *to) { // reads one line ahead to know the last one
    static FILE *of;
    if (of != f) { of = f; char *l = get_line(f); free(ahead); ahead = l ? need(strdup(l)) : NULL; ahead_newline = line_ended; }
    if (!ahead) { of = NULL; return false; }
    append(to, ahead, strlen(ahead));
    has_newline = ahead_newline;
    free(ahead);
    char *l = get_line(f);
    ahead = l ? need(strdup(l)) : NULL;
    ahead_newline = line_ended;
    line_number++;
    return true;
}
static bool at(struct address *a) { int caps[20]; return a->re ? regex_find(a->re, space.s, 0, caps) : a->line == -1 ? !ahead : a->line == line_number; }
static bool selected(struct command *c) {
    bool y = !c->naddr;
    if (c->naddr == 1) y = at(&c->a);
    else if (c->naddr == 2) {
        if (c->active) { y = true; if (at(&c->b) || (c->b.line > 0 && line_number >= c->b.line)) c->active = false; }
        else if (at(&c->a)) y = true, c->active = c->b.line <= 0 || c->b.line > line_number;
    }
    return y != c->not;
}
static bool substitute(struct command *c, FILE *out) {
    int caps[20], from = 0, k = 0;
    struct str b = {0};
    bool done = false;
    append(&b, "", 0);
    while (from <= space.n && regex_find(c->re, space.s, from, caps)) {
        append(&b, space.s + from, caps[0] - from);
        if (++k < c->nth) append(&b, space.s + caps[0], caps[1] - caps[0]);
        else {
            done = true;
            for (const char *p = c->text; *p; p++) {
                int g = *p == '&' ? 0 : *p == '\\' && isdigit((unsigned char)p[1]) ? *++p - '0' : -1;
                if (g >= 0) { if (caps[g * 2] >= 0 && caps[g * 2 + 1] >= 0) append(&b, space.s + caps[g * 2], caps[g * 2 + 1] - caps[g * 2]); }
                else { if (*p == '\\' && p[1]) p++; char ch = p[-1] == '\\' && *p == 'n' ? '\n' : p[-1] == '\\' && *p == 't' ? '\t' : *p; append(&b, &ch, 1); }
            }
        }
        from = caps[1];
        if (caps[0] == caps[1]) { if (from >= space.n) { from++; break; } append(&b, space.s + from++, 1); }
        if (done && !c->all) break;
    }
    if (from <= space.n) append(&b, space.s + from, space.n - from);
    free(space.s);
    space = b;
    if (done && c->print) fprintf(out, "%s\n", space.s);
    return done;
}
static bool quiet;
static int sed(FILE *in, FILE *out) { // returns 1 to quit
    bool again = false;
    for (;;) {
        if (!again) { space.n = 0; if (!pull(in, &space)) return 0; }
        again = false;
        char *after = NULL;
        bool replaced = false, drop = false, quit = false;
        for (int i = 0; i < ncommands && !drop && !quit; i++) {
            struct command *c = &script[i];
            if (c->op == '}' || c->op == ':') continue;
            if (!selected(c)) { if (c->op == '{') i = c->target; continue; }
            struct str t;
            switch (c->op) {
            case 's': replaced |= substitute(c, out); break;
            case 'y': { int n = strlen(c->text) / 2; for (char *p = space.s; *p; p++) { char *h = memchr(c->text, *p, n); if (h) *p = h[n]; } break; }
            case 'd': drop = true; break;
            case 'D': {
                char *nl = strchr(space.s, '\n');
                drop = true;
                if (nl) { int k = nl + 1 - space.s; memmove(space.s, nl + 1, space.n - k + 1); space.n -= k; again = true; }
                break;
            }
            case 'p': fprintf(out, "%s\n", space.s); break;
            case 'P': fprintf(out, "%.*s\n", (int)strcspn(space.s, "\n"), space.s); break;
            case 'q': quit = true; break;
            case '=': fprintf(out, "%d\n", line_number); break;
            case 'a': after = c->text; break;
            case 'i': fprintf(out, "%s\n", c->text); break;
            case 'c': if (!c->active || c->naddr < 2) fprintf(out, "%s\n", c->text); drop = true; break;
            case 'n': if (!quiet) fprintf(out, "%s\n", space.s); if (!ahead) return 0; space.n = 0; pull(in, &space); break;
            case 'N': if (!ahead) { quit = true; break; } append(&space, "\n", 1); pull(in, &space); break;
            case 'h': held.n = 0; append(&held, space.s, space.n); break;
            case 'H': append(&held, "\n", 1); append(&held, space.s, space.n); break;
            case 'g': space.n = 0; append(&space, held.s ? held.s : "", held.n); break;
            case 'G': append(&space, "\n", 1); append(&space, held.s ? held.s : "", held.n); break;
            case 'x': append(&held, "", 0); t = held; held = space; space = t; break;
            case 't': if (!replaced) break; replaced = false; /* fall through */
            case 'b': {
                int k = 0;
                while (k < ncommands && !(script[k].op == ':' && !strcmp(script[k].label, c->label))) k++;
                if (k == ncommands && *c->label) failf("no label %s", c->label), exit(2);
                i = k;
                break;
            }
            }
        }
        if (!drop && !quiet) fprintf(out, "%s%s", space.s, has_newline || ahead ? "\n" : "");
        if (after) fprintf(out, "%s\n", after);
        if (quit) return 1;
    }
}
int t_sed(int argc, char **argv) {
    char *values[26] = {0};
    flags = options(&argc, &argv, "niErse:", values);
    quiet = flags & BIT('n');
    if (values['e' - 'a']) sed_parse(values['e' - 'a']);
    else { if (argc < 2) usage(); sed_parse(argv[1]); argv++, argc--; }
    if (argc < 2) return sed(stdin, stdout), 0;
    int r = 0;
    for (int i = 1; i < argc; i++) {
        FILE *in = fopen(argv[i], "r"), *out = stdout;
        char temp[L_tmpnam];
        if (!in) { r = fail(argv[i]); continue; }
        if (flags & BIT('i')) { out = fopen(tmpnam(temp), "w"); line_number = 0; if (!out) return fail(temp); }
        int stop = sed(in, out);
        fclose(in);
        if (out != stdout) {
            fclose(out);
            if (rename(temp, argv[i])) r = fail(argv[i]);
        } else if (stop) break;
    }
    return r;
}

// ---- less -----------------------------------------------------------------------------------------------------
static void wrap(int cols) { // long lines continue on the next row, broken at a space if there is one
    char **old = lines;
    int n = nlines, cap = 0;
    lines = NULL;
    nlines = 0;
    for (int i = 0; i < n; i++) {
        char *s = old[i];
        do {
            int w = 0, k = 0, space = 0;
            while (s[k] && w < cols) {
                if (s[k] == ' ') space = k;
                if (s[k] == '\033') { while (s[k] && !isalpha((unsigned char)s[k])) k++; if (s[k]) k++; continue; }
                for (k++, w++; (s[k] & 0xc0) == 0x80;) k++;
            }
            if (s[k] && space) k = space;
            if (nlines == cap) lines = need(realloc(lines, (cap = cap * 2 + 100) * sizeof *lines));
            char *row = lines[nlines++] = need(malloc(k + 1));
            memcpy(row, s, k);
            row[k] = 0;
            s += k;
            if (*s == ' ') s++;
        } while (*s);
        free(old[i]);
    }
    free(old);
}
int t_less(int argc, char **argv) {
    if (argc < 2 && isatty(0)) usage();
    if (each_file(argc, argv, load)) return 1;
    int rows = 24, cols = 80, top = 0, key = 0;
    char what[100] = "", message[160] = "";
    int in = open("/dev/tty", O_RDWR);
    if (!isatty(1) || in < 0) { for (int i = 0; i < nlines; i++) puts(lines[i]); return 0; }
    tty_size(1, &rows, &cols);
    wrap(cols - 1);
    tty_raw(in, 1);
    fputs("\033[?25l", stdout);
    for (;;) {
        tty_size(1, &rows, &cols);
        int page = rows - 1, most = nlines > page ? nlines - page : 0;
        top = top > most ? most : top < 0 ? 0 : top;
        fputs("\033[H", stdout);
        for (int r = 0; r < page; r++) {
            const char *l = top + r < nlines ? lines[top + r] : "\033[90m~\033[0m";
            int w = 0;
            for (const char *p = l; *p; p++) {
                if (*p == '\033') { while (*p && !isalpha((unsigned char)*p)) putchar(*p++); if (!*p) break; putchar(*p); continue; }
                if ((*p & 0xc0) != 0x80 && ++w >= cols) break;
                putchar(*p == '\t' ? ' ' : *p);
            }
            fputs("\033[0m\033[K\r\n", stdout);
        }
        if (*message) printf("\033[7m %s \033[0m\033[K", message);
        else printf("\033[7m %s  %d-%d of %d  \033[0m \033[90mspace: next  b: back  /: find  q: quit\033[0m\033[K", argc > 1 ? argv[1] : "input", nlines ? top + 1 : 0,
                    top + page < nlines ? top + page : nlines, nlines);
        fflush(stdout);
        *message = 0;
        char b[8] = "";
        int n = read(in, b, 1);
        if (n <= 0) break;
        if (*b == 27) { read(in, b + 1, 1); read(in, b + 2, 1); if (isdigit((unsigned char)b[2])) read(in, b + 3, 1); key = b[2] | 0x100; }
        else key = (unsigned char)*b;
        if (key == 'q' || key == 3) break;
        else if (key == 'j' || key == '\n' || key == (0x100 | 'B')) top++;
        else if (key == 'k' || key == (0x100 | 'A')) top--;
        else if (key == ' ' || key == 'f' || key == (0x100 | '6')) top += page;
        else if (key == 'b' || key == (0x100 | '5')) top -= page;
        else if (key == 'g' || key == (0x100 | 'H')) top = 0;
        else if (key == 'G' || key == (0x100 | 'F')) top = most;
        else if (key == '/' || key == 'n') {
            if (key == '/') {
                int len = 0;
                for (what[0] = 0;;) {
                    printf("\r\033[K/%s", what);
                    fflush(stdout);
                    char c;
                    if (read(in, &c, 1) != 1 || c == '\n' || c == 27 || c == 3) break;
                    if (c == 8) { if (len) what[--len] = 0; }
                    else if (len < 98) what[len++] = c, what[len] = 0;
                }
            }
            struct regex *re = *what ? regex_new(what, true) : NULL;
            int caps[20], i = top + 1;
            while (re && i < nlines && !regex_find(re, lines[i], 0, caps)) i++;
            if (re && i < nlines) top = i;
            else sprintf(message, "%.99s: not found below", what);
        }
    }
    fputs("\r\033[K\033[?25h", stdout);
    fflush(stdout);
    tty_raw(in, 0);
    return 0;
}
