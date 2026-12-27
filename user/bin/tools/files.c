// Programs about files and directories.
#include <time.h>
#include "tools.h"

#define BIT(c) (1u << ((c) - 'a'))
#define MAXPATH 256
static char *join(char *b, const char *dir, const char *name) {
    int n = strlen(dir);
    snprintf(b, MAXPATH, "%s%s%s", dir, n && dir[n - 1] == '/' ? "" : "/", name);
    return b;
}
static const char *last(const char *path) { // of a/b/ it is b/
    int n = strlen(path);
    while (n > 1 && path[n - 1] == '/') n--;
    while (n && path[n - 1] != '/') n--;
    return path + n;
}
static struct dirent *list(const char *path, int *count) { // everything in it at once
    DIR *d = opendir(path);
    struct dirent *v = NULL;
    int n = 0, cap = 0;
    *count = 0;
    if (!d) return NULL;
    for (struct dirent *e; (e = readdir(d)); v[n++] = *e)
        if (n == cap) v = need(realloc(v, (cap = cap * 2 + 16) * sizeof *v));
    closedir(d);
    *count = n;
    return v ? v : need(malloc(1));
}

// ---- ls and friends --------------------------------------------------------------------------
static bool tty;
static unsigned flags;
static int columns = 80;
static void show(struct dirent *v, int n) {
    int width = 0, shown = 0;
    for (int i = 0; i < n; i++)
        if (v[i].d_name[0] != '.' || (flags & BIT('a')))
            v[shown++] = v[i], width = (int)strlen(v[i].d_name) + 3 > width ? (int)strlen(v[i].d_name) + 3 : width;
    int per = (flags & BIT('l')) || !tty ? 1 : columns / (width ? width : 1);
    if (per < 1) per = 1;
    int rows = (shown + per - 1) / per;
    for (int r = 0; r < rows; r++)
        for (int c = 0; c < per && r + c * rows < shown; c++) {
            struct dirent *e = &v[r + c * rows];
            if (flags & BIT('l')) {
                char when[40];
                time_t t = e->d_mtime;
                strftime(when, sizeof when, "%b %e  %Y", gmtime(&t));
                printf("%c %8u  %s  ", e->d_isdir ? 'd' : '-', e->d_size, when);
            }
            printf("%s%s%s%s", tty && e->d_isdir ? "\033[1;97m" : "", e->d_name, e->d_isdir ? "/" : "", tty && e->d_isdir ? "\033[0m" : "");
            if (c + 1 < per && r + (c + 1) * rows < shown) printf("%*s", width - (int)strlen(e->d_name) - !!e->d_isdir, "");
            else putchar('\n');
        }
}
int t_ls(int argc, char **argv) {
    char *here[] = {argv[0], "."};
    int rows, r = 0, files = 0;
    if (argc > 1 && !strcmp(argv[1], "-1")) argv++, argc--;
    else tty = isatty(1);
    flags = options(&argc, &argv, "la", NULL);
    if (tty) tty_size(1, &rows, &columns);
    if (argc < 2) argc = 2, argv = here;
    struct dirent *v = need(malloc(argc * sizeof *v));
    for (int i = 1; i < argc; i++) { // files first
        struct stat st;
        if (stat(argv[i], &st)) { r = fail(argv[i]); argv[i] = NULL; continue; }
        if (st.st_isdir) continue;
        v[files] = (struct dirent){.d_size = st.st_size, .d_mtime = st.st_mtime};
        snprintf(v[files++].d_name, sizeof v->d_name, "%s", argv[i]);
        argv[i] = NULL;
    }
    show(v, files);
    for (int i = 1; i < argc; i++) {
        int n;
        if (!argv[i]) continue;
        struct dirent *d = list(argv[i], &n);
        if (argc > 2) printf("%s%s:\n", i > 1 ? "\n" : "", argv[i]);
        if (d) show(d, n);
        else r = fail(argv[i]);
        free(d);
    }
    return r;
}
static int entries;
static void tree(const char *path, char *prefix) {
    int n, len = strlen(prefix);
    struct dirent *v = list(path, &n);
    char b[MAXPATH];
    for (int i = 0; i < n; i++, entries++) {
        bool end = i == n - 1;
        printf("%s%s── %s%s%s\n", prefix, end ? "└" : "├", tty && v[i].d_isdir ? "\033[1;97m" : "", v[i].d_name, tty && v[i].d_isdir ? "\033[0m" : "");
        if (!v[i].d_isdir || len > 150) continue;
        strcpy(prefix + len, end ? "    " : "│   ");
        tree(join(b, path, v[i].d_name), prefix);
        prefix[len] = 0;
    }
    free(v);
}
int t_tree(int argc, char **argv) {
    char prefix[200] = "";
    const char *path = argc > 1 ? argv[1] : ".";
    struct stat st;
    tty = isatty(1);
    if (stat(path, &st)) return fail(path);
    printf("%s\n", path);
    tree(path, prefix);
    printf("\n%d entries\n", entries);
    return 0;
}
static bool match(const char *p, const char *s) { // * and ?
    for (; *p; p++, s++) {
        if (*p == '*') { for (;; s++) { if (match(p + 1, s)) return true; if (!*s) return false; } }
        if (!*s || (*p != '?' && *p != *s)) return false;
    }
    return !*s;
}
static const char *want_name;
static char want_type;
static void find(const char *path, bool dir) {
    if ((!want_type || want_type == (dir ? 'd' : 'f')) && (!want_name || match(want_name, last(path)))) puts(path);
    if (!dir) return;
    int n;
    char b[MAXPATH];
    struct dirent *v = list(path, &n);
    for (int i = 0; i < n; i++) find(join(b, path, v[i].d_name), v[i].d_isdir);
    free(v);
}
int t_find(int argc, char **argv) {
    int dirs = 1, r = 0;
    while (dirs < argc && *argv[dirs] != '-') dirs++;
    for (int i = dirs; i < argc; i += 2) {
        if (i + 1 == argc) usage();
        if (!strcmp(argv[i], "-name")) want_name = argv[i + 1];
        else if (!strcmp(argv[i], "-type")) want_type = *argv[i + 1];
        else usage();
    }
    if (dirs == 1) argv[0] = ".", argv--, dirs = 2;
    for (int i = 1; i < dirs; i++) {
        struct stat st;
        if (stat(argv[i], &st)) r = fail(argv[i]);
        else find(argv[i], st.st_isdir);
    }
    return r;
}
static unsigned du(const char *path, bool dir, unsigned size) {
    if (!dir) return size;
    int n;
    char b[MAXPATH];
    unsigned sum = 0;
    struct dirent *v = list(path, &n);
    for (int i = 0; i < n; i++) sum += du(join(b, path, v[i].d_name), v[i].d_isdir, v[i].d_size);
    free(v);
    printf("%7u.%u K  %s\n", sum / 1024, sum % 1024 * 10 / 1024, path);
    return sum;
}
int t_du(int argc, char **argv) {
    if (argc < 2) return du(".", true, 0), 0;
    for (int i = 1; i < argc; i++) {
        struct stat st;
        if (stat(argv[i], &st)) return fail(argv[i]);
        du(argv[i], st.st_isdir, st.st_size);
    }
    return 0;
}
int t_stat(int argc, char **argv) {
    if (argc < 2) usage();
    int r = 0;
    for (int i = 1; i < argc; i++) {
        struct stat st;
        char when[60];
        if (stat(argv[i], &st)) { r = fail(argv[i]); continue; }
        time_t t = st.st_mtime;
        strftime(when, sizeof when, "%Y-%m-%d %H:%M:%S", gmtime(&t)); // files keep local time
        printf("%s\n  %s, %u %s\n  changed %s\n", argv[i], st.st_isdir ? "directory" : "file", st.st_size, st.st_isdir ? "entries" : "bytes", when);
    }
    return r;
}

// ---- making and removing -----------------------------------------------------------------------
int t_mkdir(int argc, char **argv) {
    unsigned f = options(&argc, &argv, "p", NULL);
    int r = 0;
    if (argc < 2) usage();
    for (int i = 1; i < argc; i++) {
        if (f) for (char *p = argv[i] + 1; *p; p++)
            if (*p == '/') { *p = 0; mkdir(argv[i]); *p = '/'; }
        if (mkdir(argv[i]) && !(f && errno == EEXIST)) r = fail(argv[i]);
    }
    return r;
}
int t_rmdir(int argc, char **argv) {
    int r = 0;
    struct stat st;
    if (argc < 2) usage();
    for (int i = 1; i < argc; i++)
        if (stat(argv[i], &st) || (!st.st_isdir && (errno = ENOTDIR)) || unlink(argv[i])) r = fail(argv[i]);
    return r;
}
static int rm(const char *path, bool dir) {
    int n = 0, r = 0;
    char b[MAXPATH];
    struct dirent *v = dir ? list(path, &n) : NULL;
    for (int i = 0; i < n; i++) r |= rm(join(b, path, v[i].d_name), v[i].d_isdir);
    free(v);
    return unlink(path) ? fail(path) : r;
}
int t_rm(int argc, char **argv) {
    unsigned f = options(&argc, &argv, "rfR", NULL);
    int r = 0;
    char here[MAXPATH], there[MAXPATH];
    if (argc < 2 && !(f & BIT('f'))) usage();
    for (int i = 1; i < argc; i++) {
        struct stat st;
        if (stat(argv[i], &st)) { if (!(f & BIT('f'))) r = fail(argv[i]); continue; }
        if (st.st_isdir && !(f & BIT('r'))) { r = failf("%s: is a directory (use -r)", argv[i]); continue; }
        if (st.st_isdir && getcwd(here, sizeof here) && !chdir(argv[i])) { // not what we stand on
            getcwd(there, sizeof there);
            chdir(here);
            int n = strlen(there);
            if (!strcmp(there, "/") || (!strncmp(here, there, n) && (!here[n] || here[n] == '/'))) { r = failf("%s: you are standing on it", argv[i]); continue; }
        }
        r |= rm(argv[i], st.st_isdir);
    }
    return r;
}
int t_touch(int argc, char **argv) {
    int r = 0;
    if (argc < 2) usage();
    for (int i = 1; i < argc; i++) {
        struct stat st;
        char c;
        int fd = stat(argv[i], &st) ? open(argv[i], O_WRONLY | O_CREAT) : st.st_isdir ? -2 : open(argv[i], O_RDWR);
        if (fd == -2) continue;
        if (fd < 0) { r = fail(argv[i]); continue; }
        if (read(fd, &c, 1) == 1) lseek(fd, 0, 0), write(fd, &c, 1); // writing sets the time
        close(fd);
    }
    return r;
}

// ---- copying -------------------------------------------------------------------------------------
static int cp(const char *from, const char *to, bool dir) {
    char a[MAXPATH], b[MAXPATH], block[8192];
    int n, r = 0;
    if (dir) {
        struct stat st;
        if (mkdir(to) && (errno != EEXIST || stat(to, &st) || !st.st_isdir)) return fail(to);
        struct dirent *v = list(from, &n);
        for (int i = 0; i < n; i++) r |= cp(join(a, from, v[i].d_name), join(b, to, v[i].d_name), v[i].d_isdir);
        free(v);
        return r;
    }
    int in = open(from, O_RDONLY), out = in < 0 ? -1 : open(to, O_WRONLY | O_CREAT | O_TRUNC);
    if (out < 0) { r = fail(in < 0 ? from : to); if (in >= 0) close(in); return r; }
    while ((n = read(in, block, sizeof block)) > 0)
        if (write(out, block, n) != n) { r = fail(to); break; }
    if (n < 0) r = fail(from);
    close(in);
    close(out);
    return r;
}
static int transfer(int argc, char **argv, bool move, bool deep) {
    struct stat to, from, end;
    int r = 0;
    if (argc < 3) usage();
    const char *dest = argv[argc - 1];
    bool into = !stat(dest, &to) && to.st_isdir;
    if (argc > 3 && !into) return failf("%s: not a directory", dest);
    for (int i = 1; i < argc - 1; i++) {
        char path[MAXPATH], name[MAXPATH];
        snprintf(name, sizeof name, "%s", last(argv[i]));
        name[strcspn(name, "/")] = 0;
        snprintf(path, sizeof path, "%s", dest);
        if (into) join(path, dest, name);
        if (stat(argv[i], &from)) { r = fail(argv[i]); continue; }
        if (!stat(path, &end)) {
            if (end.st_ino == from.st_ino) { r = failf("%s: source and destination are the same", argv[i]); continue; }
            if (end.st_isdir && !from.st_isdir) { r = failf("%s: is a directory", path); continue; }
        }
        if (move) { if (rename(argv[i], path)) r = fail(argv[i]); continue; }
        if (from.st_isdir && !deep) { r = failf("%s: is a directory (use -r)", argv[i]); continue; }
        if (from.st_isdir) { // a directory must not go into itself
            char a[MAXPATH], b[MAXPATH], cwd[MAXPATH];
            getcwd(cwd, sizeof cwd);
            snprintf(b, sizeof b, "%s", path);
            char *cut = strrchr(b, '/');
            if (cut) cut[cut == b] = 0; else strcpy(b, ".");
            chdir(argv[i]); getcwd(a, sizeof a); chdir(cwd);
            if (!chdir(b)) { getcwd(b, sizeof b); chdir(cwd); }
            int n = strlen(a);
            if (!strncmp(a, b, n) && (!b[n] || b[n] == '/')) { r = failf("%s: cannot copy a directory into itself", argv[i]); continue; }
        }
        r |= cp(argv[i], path, from.st_isdir);
    }
    return r;
}
int t_cp(int argc, char **argv) { bool deep = options(&argc, &argv, "rRa", NULL); return transfer(argc, argv, false, deep); }
int t_mv(int argc, char **argv) { options(&argc, &argv, "f", NULL); return transfer(argc, argv, true, true); }

int t_basename(int argc, char **argv) {
    if (argc < 2) usage();
    char b[MAXPATH];
    snprintf(b, sizeof b, "%s", last(argv[1]));
    if (*b != '/') b[strcspn(b, "/")] = 0;
    int n = strlen(b), k = argc > 2 ? strlen(argv[2]) : 0;
    if (k && n > k && !strcmp(b + n - k, argv[2])) b[n - k] = 0;
    return puts(b) < 0;
}
int t_dirname(int argc, char **argv) {
    if (argc < 2) usage();
    int n = last(argv[1]) - argv[1];
    while (n > 1 && argv[1][n - 1] == '/') n--;
    return printf("%.*s\n", n ? n : 1, n ? argv[1] : ".") < 0;
}
