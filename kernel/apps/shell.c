// The shell: line editing, pipes, redirection, and the built-in commands.
#include "os.h"

struct sh {
    struct term *t;       // NULL when run on behalf of the web page
    struct node *cwd;
    char *in;             // piped input, or NULL
    char *out;            // captured output, or NULL to print
    u32 out_len;
    int depth;
    char hist[50][160];
    int nhist;
};
typedef int (*cmd_fn)(struct sh *, int, char **);
struct cmd { const char *name; cmd_fn fn; const char *args, *help; };
static const struct cmd cmds[];
static const int ncmds;

// ---- output ---------------------------------------------------------------------
static bool stopped(struct sh *s) { return s->t && s->t->interrupt; }
static void put(struct sh *s, const char *p, int n) {
    if (s->out) {
        s->out = krealloc(s->out, s->out_len + n + 1);
        memcpy(s->out + s->out_len, p, n);
        s->out_len += n;
        s->out[s->out_len] = 0;
    } else if (s->t)
        term_write(s->t, p, n);
}
__attribute__((format(printf, 2, 3))) static void out(struct sh *s, const char *fmt, ...) {
    char b[512];
    va_list ap;
    va_start(ap, fmt);
    put(s, b, vsnprintf(b, sizeof b, fmt, ap));
    va_end(ap);
}
__attribute__((format(printf, 2, 3))) static int fail(struct sh *s, const char *fmt, ...) {
    char b[256];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(b, sizeof b, fmt, ap);
    va_end(ap);
    if (s->t) {
        term_write(s->t, "\033[31m", 5);
        term_write(s->t, b, n);
        term_write(s->t, "\033[0m\n", 5);
    }
    return 1;
}
// Colour only when talking to a terminal, so pipes and files stay clean.
#define COL(s, code) ((s)->out ? "" : "\033[" code "m")

// Input for filters: the named file, else the pipe. Caller frees.
static char *slurp(struct sh *s, const char *path, u32 *len) {
    if (!path) {
        if (!s->in) { fail(s, "no input: name a file or pipe something in"); return NULL; }
        *len = strlen(s->in);
        char *b = kmalloc(*len + 1);
        memcpy(b, s->in, *len);
        return b;
    }
    struct node *n = fs_find(s->cwd, path);
    if (!n) { fail(s, "%s: no such file", path); return NULL; }
    if (n->dir) { fail(s, "%s: is a directory", path); return NULL; }
    return fs_read(n, len);
}
static char *next_line(char **p) { // splits in place
    if (!**p) return NULL;
    char *line = *p, *nl = strchr(line, '\n');
    if (nl) *nl = 0, *p = nl + 1;
    else *p = line + strlen(line);
    return line;
}

// ---- files --------------------------------------------------------------------------
static int c_ls(struct sh *s, int argc, char **argv) {
    bool lng = false;
    const char *path = ".";
    for (int i = 1; i < argc; i++) {
        if (argv[i][0] == '-') lng |= strchr(argv[i], 'l') != NULL;
        else path = argv[i];
    }
    struct node *d = fs_find(s->cwd, path);
    if (!d) return fail(s, "ls: %s: no such file or directory", path);
    int count = d->dir ? d->nkids : 1, width = 0;
    for (int i = 0; i < count; i++) width = MAX(width, strlen((d->dir ? d->kids[i] : d)->name) + 3);
    int per_row = lng || s->out || !s->t ? 1 : MAX(1, s->t->cols / MAX(width, 1));
    for (int i = 0; i < count; i++) {
        struct node *n = d->dir ? d->kids[i] : d;
        if (lng) {
            struct tm t;
            to_tm(n->mtime, &t);
            out(s, "%s %8u  %s %2d %d  ", n->dir ? "drwxr-xr-x" : n->gen ? "-r--r--r--" : "-rw-r--r--",
                n->dir ? (u32)n->nkids : n->size, month_names[t.mon - 1], t.day, t.year);
        }
        bool last = per_row == 1 || i % per_row == per_row - 1 || i == count - 1;
        out(s, "%s%s%s%s", n->dir ? COL(s, "1;97") : "", n->name, n->dir ? "/" : "", COL(s, "0"));
        if (last) out(s, "\n");
        else out(s, "%*s", width - strlen(n->name) - n->dir, "");
    }
    return 0;
}
static int c_cd(struct sh *s, int argc, char **argv) {
    struct node *n = fs_find(s->cwd, argc > 1 ? argv[1] : HOME);
    if (!n || !n->dir) return fail(s, "cd: %s: not a directory", argc > 1 ? argv[1] : HOME);
    s->cwd = n;
    return 0;
}
static int c_pwd(struct sh *s, int argc, char **argv) {
    (void)argc, (void)argv;
    char p[256];
    fs_path(s->cwd, p, sizeof p);
    out(s, "%s\n", p);
    return 0;
}
static int c_cat(struct sh *s, int argc, char **argv) {
    for (int i = 1; i < MAX(argc, 2); i++) {
        u32 len;
        char *b = slurp(s, i < argc ? argv[i] : NULL, &len);
        if (!b) return 1;
        put(s, b, len);
        if (len && b[len - 1] != '\n') out(s, "\n");
        kfree(b);
    }
    return 0;
}
static int c_echo(struct sh *s, int argc, char **argv) {
    for (int i = 1; i < argc; i++) out(s, "%s%s", argv[i], i < argc - 1 ? " " : "");
    out(s, "\n");
    return 0;
}
static int c_mkdir(struct sh *s, int argc, char **argv) {
    if (argc < 2) return fail(s, "usage: mkdir DIR...");
    for (int i = 1; i < argc; i++) {
        if (fs_find(s->cwd, argv[i])) return fail(s, "mkdir: %s: already exists", argv[i]);
        if (!fs_create(s->cwd, argv[i], true)) return fail(s, "mkdir: %s: bad path", argv[i]);
    }
    return 0;
}
static int c_touch(struct sh *s, int argc, char **argv) {
    for (int i = 1; i < argc; i++) {
        struct node *n = fs_create(s->cwd, argv[i], false);
        if (!n) return fail(s, "touch: %s: bad path", argv[i]);
        n->mtime = now_epoch();
    }
    return 0;
}
static bool in_use(struct sh *s, struct node *n) {
    for (struct node *p = s->cwd; p; p = p->parent)
        if (p == n) return true;
    return n == fs_root;
}
static int c_rm(struct sh *s, int argc, char **argv) {
    bool rec = argc > 1 && argv[1][0] == '-' && strchr(argv[1], 'r');
    for (int i = 1 + (argc > 1 && argv[1][0] == '-'); i < argc; i++) {
        struct node *n = fs_find(s->cwd, argv[i]);
        if (!n) return fail(s, "rm: %s: no such file", argv[i]);
        if (n->dir && !rec) return fail(s, "rm: %s: is a directory (use -r)", argv[i]);
        if (in_use(s, n)) return fail(s, "rm: %s: you are standing on it", argv[i]);
        if (n->gen || !strcmp(n->name, "proc")) return fail(s, "rm: %s: permission denied", argv[i]);
        fs_remove(n);
    }
    return 0;
}
// Where a copy or move should land: inside dst if it is a directory.
static struct node *landing(struct sh *s, const char *dst, const char *src_name, char *name, int cap) {
    struct node *d = fs_find(s->cwd, dst);
    strlcpy(name, src_name, cap);
    if (d && d->dir) return d;
    const char *slash = NULL;
    for (const char *p = dst; *p; p++)
        if (*p == '/') slash = p;
    strlcpy(name, slash ? slash + 1 : dst, cap);
    if (!slash) return s->cwd;
    char dir[200];
    strlcpy(dir, dst, MIN((int)sizeof dir, slash - dst + 2));
    d = fs_find(s->cwd, dir);
    return d && d->dir ? d : NULL;
}
static int copy_or_move(struct sh *s, int argc, char **argv, bool move) {
    if (argc != 3) return fail(s, "usage: %s FROM TO", argv[0]);
    char name[48];
    struct node *n = fs_find(s->cwd, argv[1]), *d = n ? landing(s, argv[2], n->name, name, sizeof name) : NULL;
    if (!n) return fail(s, "%s: %s: no such file", argv[0], argv[1]);
    if (!d || !*name) return fail(s, "%s: %s: bad destination", argv[0], argv[2]);
    struct node *old = fs_child(d, name);
    if (old == n) return 0;
    if (old && old->dir) return fail(s, "%s: %s: is a directory", argv[0], name);
    if (move) {
        if (in_use(s, n) || n->gen) return fail(s, "mv: %s: busy", argv[1]);
        if (old) fs_remove(old);
        return fs_move(n, d, name) ? 0 : fail(s, "mv: cannot move a directory into itself");
    }
    if (n->dir) return fail(s, "cp: %s: is a directory", argv[1]);
    u32 len;
    char *b = fs_read(n, &len);
    struct node *c = fs_create(d, name, false);
    bool ok = c && fs_write(c, b, len, false);
    kfree(b);
    return ok ? 0 : fail(s, "cp: %s: cannot write", argv[2]);
}
static int c_cp(struct sh *s, int argc, char **argv) { return copy_or_move(s, argc, argv, false); }
static int c_mv(struct sh *s, int argc, char **argv) { return copy_or_move(s, argc, argv, true); }

static void tree(struct sh *s, struct node *d, char *prefix, int *count) {
    int len = strlen(prefix);
    for (int i = 0; i < d->nkids && !stopped(s); i++, ++*count) {
        struct node *n = d->kids[i];
        bool last = i == d->nkids - 1;
        out(s, "%s%s── %s%s%s\n", prefix, last ? "└" : "├", n->dir ? COL(s, "1;97") : "", n->name, COL(s, "0"));
        if (n->dir && len < 80) {
            strlcpy(prefix + len, last ? "    " : "│   ", 8);
            tree(s, n, prefix, count);
            prefix[len] = 0;
        }
    }
}
static int c_tree(struct sh *s, int argc, char **argv) {
    struct node *d = fs_find(s->cwd, argc > 1 ? argv[1] : ".");
    if (!d || !d->dir) return fail(s, "tree: not a directory");
    char prefix[96] = "";
    int count = 0;
    out(s, "%s\n", argc > 1 ? argv[1] : ".");
    tree(s, d, prefix, &count);
    out(s, "\n%d entries\n", count);
    return 0;
}
static void find(struct sh *s, struct node *d, const char *what) {
    for (int i = 0; i < d->nkids && !stopped(s); i++) {
        if (!what || strstr(d->kids[i]->name, what)) {
            char p[256];
            fs_path(d->kids[i], p, sizeof p);
            out(s, "%s\n", p);
        }
        find(s, d->kids[i], what);
    }
}
static int c_find(struct sh *s, int argc, char **argv) {
    struct node *d = argc > 2 ? fs_find(s->cwd, argv[1]) : s->cwd;
    if (!d) return fail(s, "find: %s: no such directory", argv[1]);
    find(s, d, argc > 1 ? argv[argc - 1] : NULL);
    return 0;
}
static int c_stat(struct sh *s, int argc, char **argv) {
    struct node *n = argc > 1 ? fs_find(s->cwd, argv[1]) : NULL;
    if (!n) return fail(s, "usage: stat FILE");
    char p[256];
    fs_path(n, p, sizeof p);
    out(s, "%s\n  %s, %u %s\n", p, n->dir ? "directory" : "file",
        n->dir ? (u32)n->nkids : n->size, n->dir ? "entries" : "bytes");
    return 0;
}

// ---- filters ---------------------------------------------------------------------------
static int head_tail(struct sh *s, int argc, char **argv, bool tail) {
    int n = 10, a = 1;
    if (argc > 2 && !strcmp(argv[1], "-n")) n = atoi(argv[2]), a = 3;
    else if (argc > 1 && argv[1][0] == '-') n = atoi(argv[1] + 1), a = 2;
    u32 len;
    char *b = slurp(s, a < argc ? argv[a] : NULL, &len), *p = b, *line;
    if (!b) return 1;
    int total = 0;
    for (u32 i = 0; i < len; i++) total += b[i] == '\n' || i == len - 1;
    for (int i = 0; (line = next_line(&p)); i++)
        if (tail ? i >= total - n : i < n) put(s, line, strlen(line)), out(s, "\n");
    kfree(b);
    return 0;
}
static int c_head(struct sh *s, int argc, char **argv) { return head_tail(s, argc, argv, false); }
static int c_tail(struct sh *s, int argc, char **argv) { return head_tail(s, argc, argv, true); }
static int c_wc(struct sh *s, int argc, char **argv) {
    u32 len, lines = 0, words = 0;
    char *b = slurp(s, argc > 1 ? argv[1] : NULL, &len);
    if (!b) return 1;
    for (u32 i = 0; i < len; i++) {
        lines += b[i] == '\n';
        words += b[i] > ' ' && (i == 0 || b[i - 1] <= ' ');
    }
    out(s, "%7u %7u %7u %s\n", lines, words, len, argc > 1 ? argv[1] : "");
    kfree(b);
    return 0;
}
static bool contains(const char *line, const char *pat, bool fold) {
    if (!fold) return strstr(line, pat);
#define LOW(c) ((c) >= 'A' && (c) <= 'Z' ? (c) + 32 : (c))
    for (; *line; line++) {
        int i = 0;
        while (pat[i] && LOW(line[i]) == LOW(pat[i])) i++;
        if (!pat[i]) return true;
    }
    return !*pat;
}
static int c_grep(struct sh *s, int argc, char **argv) {
    bool fold = argc > 1 && !strcmp(argv[1], "-i");
    int a = 1 + fold, found = 0;
    if (argc <= a) return fail(s, "usage: grep [-i] TEXT [FILE...]");
    const char *pat = argv[a++];
    bool many = argc - a > 1;
    do {
        u32 len;
        char *b = slurp(s, a < argc ? argv[a] : NULL, &len), *p = b, *line;
        if (!b) return 1;
        while ((line = next_line(&p)) && !stopped(s))
            if (contains(line, pat, fold)) {
                found++;
                if (many) out(s, "%s%s:%s ", COL(s, "34"), argv[a], COL(s, "0"));
                put(s, line, strlen(line));
                out(s, "\n");
            }
        kfree(b);
    } while (++a < argc);
    return !found;
}
static int c_sort(struct sh *s, int argc, char **argv) {
    u32 len;
    char *b = slurp(s, argc > 1 ? argv[1] : NULL, &len), *p = b, *line;
    if (!b) return 1;
    int n = 0, cap = 64;
    char **v = kmalloc(cap * sizeof *v);
    while ((line = next_line(&p))) {
        if (n == cap) v = krealloc(v, (cap *= 2) * sizeof *v);
        int lo = 0, hi = n; // binary insertion sort
        while (lo < hi) {
            int mid = (lo + hi) / 2;
            if (strcmp(line, v[mid]) < 0) hi = mid;
            else lo = mid + 1;
        }
        memmove(v + lo + 1, v + lo, (n++ - lo) * sizeof *v);
        v[lo] = line;
    }
    for (int i = 0; i < n; i++) put(s, v[i], strlen(v[i])), out(s, "\n");
    kfree(v);
    kfree(b);
    return 0;
}

// ---- system --------------------------------------------------------------------------------
static int c_clear(struct sh *s, int argc, char **argv) {
    (void)argc, (void)argv;
    if (s->t) term_clear(s->t);
    return 0;
}
static int c_uname(struct sh *s, int argc, char **argv) {
    if (argc > 1 && !strcmp(argv[1], "-a")) out(s, "o(n) sub1inear " OS_VERSION " i686 " OS_NAME "\n");
    else out(s, "o(n)\n");
    return 0;
}
static int c_whoami(struct sh *s, int argc, char **argv) {
    (void)argc, (void)argv;
    out(s, "sub1inear\n");
    return 0;
}
static int c_date(struct sh *s, int argc, char **argv) {
    (void)argc, (void)argv;
    static const char *const days[] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
    struct tm t;
    to_tm(now_epoch(), &t);
    out(s, "%s %s %d %02d:%02d:%02d %d\n", days[t.wday], month_names[t.mon - 1], t.day, t.hour, t.min, t.sec, t.year);
    return 0;
}
static int c_uptime(struct sh *s, int argc, char **argv) {
    (void)argc, (void)argv;
    u32 t = ticks_ms / 1000;
    out(s, "up %u:%02u:%02u\n", t / 3600, t / 60 % 60, t % 60);
    return 0;
}
static int c_free(struct sh *s, int argc, char **argv) {
    (void)argc, (void)argv;
    out(s, "           total       used       free\nMem:  %7u KiB %6u KiB %6u KiB\n", mem_total() / 1024,
        mem_used() / 1024, (mem_total() - mem_used()) / 1024);
    return 0;
}
static int c_ps(struct sh *s, int argc, char **argv) {
    (void)argc, (void)argv;
    static const char *const st[] = {"ready", "sleep", "wait", "dead"};
    out(s, "%s  PID KIND    STATE    CPU ms  NAME%s\n", COL(s, "90"), COL(s, "0"));
    for (struct task *t = tasks; t; t = t->next)
        out(s, "%5d task    %-6s %8u  %s\n", t->pid, t == current ? "run" : st[t->state], t->cpu_us / 1000, t->name);
    for (int i = 0; i < nwins; i++)
        out(s, "%5d window  %-6s %8u  %s\n", wins[i]->pid, wins[i]->minimized ? "hidden" : "open",
            wins[i]->cpu_us / 1000, wins[i]->app);
    return 0;
}
static int c_kill(struct sh *s, int argc, char **argv) {
    int pid = argc > 1 ? atoi(argv[1]) : 0;
    for (int i = 0; i < nwins; i++)
        if (wins[i]->pid == pid || (wins[i]->data && !strcmp(wins[i]->app, "term") &&
                                    ((struct term *)wins[i]->data)->task->pid == pid)) {
            wins[i]->closing = true;
            return 0;
        }
    for (struct task *t = tasks; t; t = t->next)
        if (t->pid == pid) return fail(s, "kill: %d (%s) is load-bearing. Try 'crash' instead.", pid, t->name);
    return fail(s, "usage: kill PID   (see ps)");
}
static int c_dmesg(struct sh *s, int argc, char **argv) {
    (void)argc, (void)argv;
    put(s, klog_buf, klog_len);
    return 0;
}
static int c_history(struct sh *s, int argc, char **argv) {
    (void)argc, (void)argv;
    for (int i = MAX(0, s->nhist - LEN(s->hist)); i < s->nhist; i++) out(s, "%4d  %s\n", i + 1, s->hist[i % LEN(s->hist)]);
    return 0;
}
static int c_sleep(struct sh *s, int argc, char **argv) {
    u32 end = ticks_ms + (argc > 1 ? atoi(argv[1]) : 1) * 1000;
    while ((int)(end - ticks_ms) > 0 && !stopped(s)) sleep_ms(20);
    return 0;
}
static int c_log(struct sh *s, int argc, char **argv) {
    (void)argc, (void)argv;
    u32 len;
    char *b = slurp(s, "/var/log/site.log", &len), *p = b, *line;
    if (!b) return 1;
    while ((line = next_line(&p))) { // "hash date subject"
        char *rest = strchr(line, ' ');
        if (!rest) continue;
        *rest++ = 0;
        out(s, "%s%s%s %s\n", COL(s, "33"), line, COL(s, "0"), rest);
    }
    kfree(b);
    return 0;
}
static int c_fetch(struct sh *s, int argc, char **argv) {
    (void)argc, (void)argv;
    char info[9][96] = {{0}};
    int up = ticks_ms / 1000;
    snprintf(info[0], 96, "%ssub1inear%s@o(n)", COL(s, "1;97"), COL(s, "0"));
    snprintf(info[1], 96, "%sBuilding things close to the metal.%s", COL(s, "90"), COL(s, "0"));
#define ROW(i, k, ...) do { int n_ = snprintf(info[i], 96, "%s%-9s%s", COL(s, "97"), k, COL(s, "0")); \
                            snprintf(info[i] + n_, 96 - n_, __VA_ARGS__); } while (0)
    ROW(3, "os", OS_NAME " " OS_VERSION " (ring 0)");
    ROW(4, "cpu", "%s @ %u MHz", cpu_vendor(), cpu_mhz);
    ROW(5, "memory", "%u / %u MiB", mem_used() >> 20, mem_total() >> 20);
    ROW(6, "display", "%dx%d at %d%%", screen.w, screen.h, gfx_scale * 25);
    ROW(7, "uptime", "%dm %02ds", up / 60, up % 60);
    ROW(8, "speed", "%sO(log n)%s", COL(s, "32"), COL(s, "0"));
    if (s->t && s->t->cols < 68) { // no room for the chart
        for (int y = 0; y < 9; y++) out(s, "%s\n", info[y]);
        return 0;
    }
    for (int y = 0; y < 9; y++) { // the growth chart, 24 columns wide
        out(s, " %s│%s", COL(s, "30"), COL(s, "0"));
        for (int x = 0; x < 24; x++) {
            int lg = 8 - (int)(curve_log((x + 1) / 24.0f) * 4.4f), lin = 8 - x * 2 / 3, sq = 8 - x * x / 4;
            if (y == lg) out(s, "%s●", COL(s, "97"));
            else if (y == lin) out(s, "%s·", COL(s, "34"));
            else if (y == sq || (x == 5 && y < 3)) out(s, "%s·", COL(s, "31"));
            else out(s, " ");
        }
        out(s, "%s   %s\n", COL(s, "0"), info[y]);
    }
    out(s, " %s└────────────────────────%s\n", COL(s, "30"), COL(s, "0"));
    return 0;
}

// ---- windows ----------------------------------------------------------------------------------
static int c_open(struct sh *s, int argc, char **argv) {
    if (argc < 2) {
        out(s, "usage: open APP | FILE | URL\n\n");
        for (int i = 0; i < napps; i++) out(s, "  %s%-9s%s %s\n", COL(s, "97"), apps[i].name, COL(s, "0"), apps[i].about);
        return 0;
    }
    if (strstr(argv[1], "://")) { open_url(argv[1]); return 0; }
    if (!strcmp(argv[1], "blog") && argc > 2) { open_reader(HOME "/blog", "blog", argv[2]); return 0; }
    if (app_open(argv[1])) return 0;
    struct node *n = fs_find(s->cwd, argv[1]);
    if (!n || n->dir) return fail(s, "open: %s: no such app or file", argv[1]);
    open_file(n);
    return 0;
}
static int c_edit(struct sh *s, int argc, char **argv) {
    if (argc < 2) return fail(s, "usage: edit FILE");
    struct node *n = fs_create(s->cwd, argv[1], false);
    if (!n || n->dir || n->gen) return fail(s, "edit: %s: not an editable file", argv[1]);
    open_editor(n);
    return 0;
}
static int c_app(struct sh *s, int argc, char **argv) { // about, projects, blog...
    (void)s;
    if (!strcmp(argv[0], "blog") && argc > 1) open_reader(HOME "/blog", "blog", argv[1]);
    else app_open(argv[0]);
    return 0;
}
static int c_browse(struct sh *s, int argc, char **argv) {
    (void)s;
    if (argc > 1 && starts(argv[1], "--")) { // answers from the web page
        browser_reply(argv[1] + 2, argc > 2 ? atoi(argv[2]) : 0);
        return 0;
    }
    char address[256] = "";
    for (int i = 1, n = 0; i < argc && n < (int)sizeof address - 1; i++)
        n += snprintf(address + n, sizeof address - n, "%s%s", i > 1 ? " " : "", argv[i]);
    open_browser();
    if (*address) browser_go(address);
    return 0;
}
static int c_display(struct sh *s, int argc, char **argv) {
    if (argc == 4) display_set(CLAMP(atoi(argv[1]), 480, 16000), CLAMP(atoi(argv[2]), 480, 12000), atoi(argv[3]) / 25);
    else out(s, "%dx%d at %d%%\n", screen.w, screen.h, gfx_scale * 25);
    return 0;
}
static int c_crash(struct sh *s, int argc, char **argv) {
    (void)s, (void)argc, (void)argv;
    __asm__ volatile("ud2");
    return 0;
}
static int c_reboot(struct sh *s, int argc, char **argv) { (void)s, (void)argc, (void)argv; disk_sync(); reboot(); }
static int c_shutdown(struct sh *s, int argc, char **argv) { (void)s, (void)argc, (void)argv; disk_sync(); poweroff(); }
static int c_sync(struct sh *s, int argc, char **argv) {
    (void)argc, (void)argv;
    return disk_sync() ? 0 : fail(s, "sync: not everything could be saved");
}
static int c_reset(struct sh *s, int argc, char **argv) {
    if (argc != 2 || strcmp(argv[1], "--all"))
        return fail(s, "reset --all removes every file you made or changed, then reboots");
    disk_erase();
    reboot();
}
static int c_notify(struct sh *s, int argc, char **argv) {
    (void)s;
    char b[160] = "";
    for (int i = 1, n = 0; i < argc && n < (int)sizeof b; i++) n += snprintf(b + n, sizeof b - n, i > 1 ? " %s" : "%s", argv[i]);
    toast("%s", b);
    return 0;
}
static int c_exit(struct sh *s, int argc, char **argv) {
    (void)argc, (void)argv;
    if (s->t) s->t->win->closing = true;
    return 0;
}
static int c_tz(struct sh *s, int argc, char **argv) {
    if (argc > 1) tz_minutes = CLAMP(atoi(argv[1]), -900, 900);
    else out(s, "UTC%s%d minutes\n", tz_minutes < 0 ? "" : "+", tz_minutes);
    return 0;
}
// Hands a file to the page (or the test harness) on the other end of COM1.
static int c_host(struct sh *s, int argc, char **argv) {
    u32 len;
    char *b = slurp(s, argc > 1 ? argv[1] : NULL, &len);
    if (!b) return 1;
    host_send("file", b);
    kfree(b);
    return 0;
}
static int run_line(struct sh *s, const char *line);
static int c_sh(struct sh *s, int argc, char **argv) {
    u32 len;
    if (argc < 2) return fail(s, "usage: sh SCRIPT");
    if (s->depth >= 4) return fail(s, "sh: nested too deeply");
    char *b = slurp(s, argv[1], &len), *p = b, *line;
    if (!b) return 1;
    int rc = 0;
    s->depth++;
    while ((line = next_line(&p)) && !stopped(s)) rc = run_line(s, line);
    s->depth--;
    kfree(b);
    return rc;
}
static int c_help(struct sh *s, int argc, char **argv);

// Sorted by name: lookups are a binary search (checked at boot).
static const struct cmd cmds[] = {
    {"about", c_app, "", "who made this"},
    {"ardudemon", c_app, "", "play ArduDemon"},
    {"blog", c_app, "[SLUG]", "read the blog"},
    {"browse", c_browse, "[ADDRESS | WORDS]", "open a web page, or search"},
    {"cat", c_cat, "FILE...", "print files"},
    {"cd", c_cd, "[DIR]", "change directory"},
    {"clear", c_clear, "", "clear the screen"},
    {"cp", c_cp, "FROM TO", "copy a file"},
    {"crash", c_crash, "", "see the panic screen"},
    {"date", c_date, "", "date and time"},
    {"display", c_display, "[W H PERCENT]", "screen size and scale"},
    {"dmesg", c_dmesg, "", "kernel log"},
    {"dungeon", c_app, "", "ArduDemon level generator"},
    {"echo", c_echo, "TEXT...", "print text"},
    {"edit", c_edit, "FILE", "edit a file"},
    {"exit", c_exit, "", "close this terminal"},
    {"find", c_find, "[DIR] [NAME]", "find files by name"},
    {"free", c_free, "", "memory use"},
    {"grep", c_grep, "[-i] TEXT [FILE...]", "find lines"},
    {"head", c_head, "[-n N] [FILE]", "first lines"},
    {"help", c_help, "", "this list"},
    {"history", c_history, "", "commands you ran"},
    {"host", c_host, "[FILE]", "send a file out of COM1"},
    {"kill", c_kill, "PID", "close a window or shell"},
    {"log", c_log, "", "git history of this site"},
    {"ls", c_ls, "[-l] [DIR]", "list files"},
    {"mkdir", c_mkdir, "DIR...", "make directories"},
    {"monitor", c_app, "", "system monitor"},
    {"mv", c_mv, "FROM TO", "move or rename"},
    {"neofetch", c_fetch, "", "system summary"},
    {"notify", c_notify, "TEXT", "show a message"},
    {"open", c_open, "APP|FILE|URL", "open something"},
    {"projects", c_app, "", "things I have built"},
    {"ps", c_ps, "", "tasks and windows"},
    {"pwd", c_pwd, "", "current directory"},
    {"reboot", c_reboot, "", "start over"},
    {"reset", c_reset, "--all", "remove everything you saved"},
    {"rift", c_app, "", "play Rift"},
    {"rm", c_rm, "[-r] FILE...", "remove files"},
    {"search", c_app, "", "linear vs binary search"},
    {"sh", c_sh, "SCRIPT", "run a script"},
    {"shutdown", c_shutdown, "", "power off"},
    {"sleep", c_sleep, "SECONDS", "wait"},
    {"sort", c_sort, "[FILE]", "sort lines"},
    {"stat", c_stat, "FILE", "file details, comparison count"},
    {"sync", c_sync, "", "save files now"},
    {"tail", c_tail, "[-n N] [FILE]", "last lines"},
    {"timeline", c_app, "", "history of the projects"},
    {"touch", c_touch, "FILE...", "create empty files"},
    {"tree", c_tree, "[DIR]", "directory tree"},
    {"tz", c_tz, "[MINUTES]", "offset from UTC"},
    {"uname", c_uname, "[-a]", "kernel name"},
    {"uptime", c_uptime, "", "time since boot"},
    {"wc", c_wc, "[FILE]", "count lines, words, bytes"},
    {"whoami", c_whoami, "", "current user"},
};
static const int ncmds = LEN(cmds);

static int c_help(struct sh *s, int argc, char **argv) {
    (void)argc, (void)argv;
    for (int i = 0; i < ncmds; i++)
        out(s, "  %s%-9s%s %-20s %s\n", COL(s, "97"), cmds[i].name, COL(s, "0"), cmds[i].args, cmds[i].help);
    out(s, "\n  Combine with  |  >  >>  ;  &&\n  Tab completes, arrows recall, Ctrl-C stops.\n");
    return 0;
}
static const struct cmd *lookup(const char *name) {
    int lo = 0, hi = ncmds;
    while (lo < hi) {
        int mid = (lo + hi) / 2, c = strcmp(name, cmds[mid].name);
        if (!c) return &cmds[mid];
        if (c < 0) hi = mid;
        else lo = mid + 1;
    }
    return NULL;
}
void shell_init(void) {
    for (int i = 1; i < ncmds; i++)
        if (strcmp(cmds[i - 1].name, cmds[i].name) >= 0) klog("shell: BUG: '%s' is out of order", cmds[i].name);
    klog("shell: %d commands", ncmds);
}

// ---- parsing ------------------------------------------------------------------------------------
enum { OP_END, OP_PIPE, OP_SEQ, OP_AND };
// Reads one simple command into argv; words are unquoted into buf.
static const char *parse(const char *p, char *buf, char *end, char **argv, int *argc, char **redir, bool *append, int *op) {
    *argc = 0;
    *redir = NULL;
    bool want_file = false;
    for (;;) {
        while (*p == ' ') p++;
        if (!*p || *p == '#') { *op = OP_END; return p + strlen(p); }
        if (*p == '|') { *op = OP_PIPE; return p + 1; }
        if (*p == ';') { *op = OP_SEQ; return p + 1; }
        if (p[0] == '&' && p[1] == '&') { *op = OP_AND; return p + 2; }
        if (*p == '>') {
            *append = p[1] == '>';
            p += 1 + *append;
            want_file = true;
            continue;
        }
        char *word = buf, quote = 0;
        for (; *p && buf < end; p++) {
            if (quote) {
                if (*p == quote) quote = 0;
                else *buf++ = *p;
            } else if (*p == '"' || *p == '\'') quote = *p;
            else if (strchr(" |;>&", *p)) break;
            else *buf++ = *p;
        }
        if (buf >= end) { *op = OP_END; return p + strlen(p); }
        if (*p == '&' && p[1] != '&') p++;
        *buf++ = 0;
        if (want_file) *redir = word, want_file = false;
        else if (*argc < 31) argv[(*argc)++] = word;
    }
}
static struct node *find_program(struct sh *s, const char *name) {
    char path[64];
    if (strchr(name, '/')) return fs_find(s->cwd, name);
    snprintf(path, sizeof path, "/bin/%s", name);
    return fs_find(NULL, path);
}
static int run_program(struct sh *s, struct node *n, int argc, char **argv) {
    struct file *fds[3], *out[2] = {NULL, NULL}, *tty;
    struct node *input = NULL;
    int err;
    if (!s->t) return 1; // the window manager runs these, and must not wait
    tty = file_tty(s->t);
    if (s->in) { // a file without a name
        input = kmalloc(sizeof *input);
        input->gone = true;
        fs_write(input, s->in, strlen(s->in), false);
    }
    if (s->out) file_pipe(out);
    fds[0] = input ? file_node(input, OPEN_READ) : file_ref(tty);
    fds[1] = file_ref(out[1] ? out[1] : tty);
    fds[2] = tty;
    struct proc *p = proc_spawn(n, argc, argv, s->cwd, s->t, fds, &err);
    if (p) s->t->fgpg = p->pid;
    for (int i = 0; i < 3; i++) file_close(fds[i]);
    file_close(out[1]);
    if (p && out[0]) {
        char b[512];
        for (int k; (k = file_read(out[0], b, sizeof b)) > 0;) put(s, b, k);
    }
    file_close(out[0]);
    if (!p) return fail(s, "%s: cannot run (error %d)", argv[0], -err);
    int status = proc_wait(p), sig = status & 127;
    s->t->fgpg = 0;
    s->t->raw = false;
    if (sig && sig != SIG_INT && sig != SIG_PIPE) fail(s, "%s: killed by signal %d", argv[0], sig);
    return sig ? 128 + sig : status >> 8;
}
static int run_line(struct sh *s, const char *p) {
    int rc = 0;
    char *outer_in = s->in, *outer_out = s->out;
    u32 outer_len = s->out_len;
    s->in = NULL;
    bool skipping = false; // after a failed command, up to the next ;
    while (*p && !stopped(s)) {
        char buf[512], *argv[32], *redir;
        int argc, op;
        bool append = false;
        p = parse(p, buf, buf + sizeof buf - 1, argv, &argc, &redir, &append, &op);
        if (argc && !skipping) {
            const struct cmd *c = lookup(argv[0]);
            bool capture = redir || op == OP_PIPE;
            if (capture) s->out = kmalloc(1), s->out_len = 0;
            struct node *prog = c ? NULL : find_program(s, argv[0]);
            if (c) rc = c->fn(s, argc, argv);
            else if (prog) rc = run_program(s, prog, argc, argv);
            else rc = fail(s, "%s: command not found", argv[0]);
            if (redir) {
                struct node *n = fs_create(s->cwd, redir, false);
                if (!n || !fs_write(n, s->out, s->out_len, append)) rc = fail(s, "%s: cannot write", redir);
            }
            kfree(s->in);
            s->in = NULL;
            if (op == OP_PIPE && !redir) s->in = s->out;
            else if (capture) kfree(s->out);
            if (capture) s->out = outer_out, s->out_len = outer_len;
            else outer_out = s->out, outer_len = s->out_len;
        }
        skipping = op != OP_SEQ && (skipping || (op == OP_AND && rc));
    }
    kfree(s->in);
    s->in = outer_in;
    return rc;
}

// ---- line editor -----------------------------------------------------------------------------------
static void complete(struct sh *s, char *line, int cap, int *len, int *pos) {
    int start = *pos, first = 0;
    while (start > 0 && !strchr(" |;>&", line[start - 1])) start--;
    for (int i = 0; i < start; i++) first |= line[i] != ' ';
    char word[160], best[64] = "";
    strlcpy(word, line + start, MIN((int)sizeof word, *pos - start + 1));
    char *base = word;
    for (char *p = word; *p; p++)
        if (*p == '/') base = p + 1;
    char dirpath[160];
    strlcpy(dirpath, word, base - word + 1);
    struct node *dir = *dirpath ? fs_find(s->cwd, dirpath) : s->cwd;
    int hits = 0, n = strlen(base);
    bool command = !first && base == word, is_dir = false;
    if (!command && (!dir || !dir->dir)) return;
    char list[512] = "";
    for (int i = 0; i < (command ? ncmds : dir->nkids); i++) {
        const char *name = command ? cmds[i].name : dir->kids[i]->name;
        if (strncmp(name, base, n)) continue;
        if (!hits++) strlcpy(best, name, sizeof best), is_dir = !command && dir->kids[i]->dir;
        else
            for (int k = 0; best[k]; k++)
                if (best[k] != name[k]) { best[k] = 0; break; }
        int l = strlen(list);
        snprintf(list + l, sizeof list - l, "%s  ", name);
    }
    if (!hits) return;
    if (hits > 1 && (int)strlen(best) == n) {
        out(s, "\n\033[90m%s\033[0m\n", list);
        *pos = -*pos - 1; // ask for a fresh prompt
        return;
    }
    char add[80];
    snprintf(add, sizeof add, "%s%s", best + n, hits > 1 ? "" : is_dir ? "/" : " ");
    int k = strlen(add);
    if (*len + k >= cap) return;
    memmove(line + *pos + k, line + *pos, *len - *pos + 1);
    memcpy(line + *pos, add, k);
    *len += k;
    *pos += k;
}
static void prompt(struct sh *s) {
    char p[256];
    fs_path(s->cwd, p, sizeof p);
    bool home = starts(p, HOME);
    out(s, "\033[1;32m%s%s\033[0m \033[97m$\033[0m ", home ? "~" : "", home ? p + strlen(HOME) : p);
}
static void readline(struct sh *s, char *line, int cap) {
    struct term *t = s->t;
    int len = 0, pos = 0, recall = s->nhist, sx, sy, shown = 0;
    line[0] = 0;
    prompt(s);
    sx = t->cx, sy = t->cy;
    for (;;) {
        int k = term_getkey(t);
        if (k == '\n') break;
        if (k == (K_CTRL | 'c')) { out(s, "^C"); len = 0; break; }
        if (k == (K_CTRL | 'l')) {
            term_clear(t);
            prompt(s);
            sx = t->cx, sy = t->cy;
        } else if (k == (K_CTRL | 'u')) {
            memmove(line, line + pos, len - pos + 1);
            len -= pos;
            pos = 0;
        } else if (k == '\b' && pos) {
            memmove(line + pos - 1, line + pos, len-- - pos + 1);
            pos--;
        } else if (k == K_DEL && pos < len) memmove(line + pos, line + pos + 1, len-- - pos);
        else if (k == K_LEFT) pos = MAX(0, pos - 1);
        else if (k == K_RIGHT) pos = MIN(len, pos + 1);
        else if (k == K_HOME || k == (K_CTRL | 'a')) pos = 0;
        else if (k == K_END || k == (K_CTRL | 'e')) pos = len;
        else if (k == K_UP || k == K_DOWN) {
            int r = recall + (k == K_UP ? -1 : 1);
            if (r < MAX(0, s->nhist - LEN(s->hist)) || r > s->nhist) continue;
            recall = r;
            strlcpy(line, r < s->nhist ? s->hist[r % LEN(s->hist)] : "", cap);
            pos = len = strlen(line);
        } else if (k == '\t') {
            complete(s, line, cap, &len, &pos);
            if (pos < 0) {
                pos = -pos - 1;
                prompt(s);
                sx = t->cx, sy = t->cy;
            }
        } else if (k >= 32 && k < 127 && len < cap - 1) {
            memmove(line + pos + 1, line + pos, len++ - pos + 1);
            line[pos++] = k;
        }
        t->cx = sx;
        t->cy = sy;
        term_write(t, line, len);
        for (int i = len; i < shown; i++) term_write(t, " ", 1);
        shown = len;
        t->cy = sy + (sx + pos) / t->cols;
        t->cx = (sx + pos) % t->cols;
    }
    int end = sx + len;
    t->cy = sy + end / t->cols;
    t->cx = end % t->cols;
    line[len] = 0;
    out(s, "\n");
}
void shell_task(void *arg) {
    struct sh *s = kmalloc(sizeof *s);
    char line[160];
    s->t = arg;
    s->cwd = fs_find(NULL, HOME);
    for (;;) {
        readline(s, line, sizeof line);
        s->t->interrupt = false;
        if (!*line) continue;
        if (!s->nhist || strcmp(s->hist[(s->nhist - 1) % LEN(s->hist)], line))
            strlcpy(s->hist[s->nhist++ % LEN(s->hist)], line, sizeof s->hist[0]);
        run_line(s, line);
        s->t->interrupt = false;
        if (s->t->cx) out(s, "\n");
    }
}
void shell_host(const char *cmd) {
    static struct sh s;
    s.cwd = fs_find(NULL, HOME);
    run_line(&s, cmd);
}
