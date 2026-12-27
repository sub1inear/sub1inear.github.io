#include <ctype.h>
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "sh.h"

extern void trap_handler(int sig);
#define F(name) static int b_##name(int argc, char **argv)
#define UNUSED (void)argc, (void)argv
static const char *const sig_names[] = {[1] = "HUP", "INT", "QUIT", "ILL", "5", "ABRT", "7", "FPE", "KILL", "10", "SEGV", "12",
                                        "PIPE", "ALRM", "TERM", "16", "CHLD", "CONT", "STOP", "TSTP"};
static int signal_number(const char *s) {
    if (isdigit((unsigned char)*s)) return atoi(s);
    if (!strncmp(s, "SIG", 3)) s += 3;
    if (!strcmp(s, "EXIT")) return 0;
    for (int i = 1; i <= 20; i++) if (!strcmp(sig_names[i], s)) return i;
    return -1;
}
static int error(const char *who, const char *what, const char *why) { complain("%s: %s%s%s", who, what, *what ? ": " : "", why); return 1; }

F(true) { UNUSED; return 0; }
F(false) { UNUSED; return 1; }
static void escaped(const char *s) { // echo -e and printf %b
    for (; *s; s++) {
        static const char from[] = "abefnrtv\\", to[] = "\a\b\033\f\n\r\t\v\\";
        const char *hit;
        if (*s != '\\' || !s[1]) { putchar(*s); continue; }
        s++;
        if ((hit = strchr(from, *s))) putchar(to[hit - from]);
        else if (*s >= '0' && *s <= '7') {
            int v = 0;
            for (int i = 0; i < 4 && *s >= '0' && *s <= '7'; i++) v = v * 8 + *s++ - '0';
            s--;
            putchar(v);
        } else putchar('\\'), putchar(*s);
    }
}
F(echo) {
    int i = 1;
    bool newline = true, esc = false;
    for (; i < argc && argv[i][0] == '-' && argv[i][1] && strspn(argv[i] + 1, "neE") == strlen(argv[i] + 1); i++)
        for (char *p = argv[i] + 1; *p; p++) *p == 'n' ? (newline = false) : (esc = *p == 'e');
    for (; i < argc; i++) {
        if (esc) escaped(argv[i]);
        else fputs(argv[i], stdout);
        if (i < argc - 1) putchar(' ');
    }
    if (newline) putchar('\n');
    return ferror(stdout) ? (clearerr(stdout), 1) : 0;
}
F(printf) {
    int at = 2, r = 0;
    if (argc < 2) return error("printf", "", "needs a format");
    do {
        int before = at;
        for (const char *p = argv[1]; *p; p++) {
            if (*p == '\\' && p[1]) { char b[6] = {*p, p[1]}; int n = 2; if (p[1] >= '0' && p[1] <= '7') while (n < 5 && p[n] >= '0' && p[n] <= '7') b[n] = p[n], n++; b[n] = 0; escaped(b); p += n - 1; continue; }
            if (*p != '%') { putchar(*p); continue; }
            if (p[1] == '%') { putchar('%'); p++; continue; }
            char spec[40] = "%";
            int n = 1;
            for (p++; *p && strchr("-+ #0123456789.*", *p) && n < 30; p++) {
                if (*p == '*') n += sprintf(spec + n, "%d", at < argc ? atoi(argv[at++]) : 0);
                else spec[n++] = *p;
            }
            const char *arg = at < argc ? argv[at++] : NULL;
            char conv = *p;
            spec[n] = conv;
            spec[n + 1] = 0;
            if (conv == 's') printf(spec, arg ? arg : "");
            else if (conv == 'b') escaped(arg ? arg : "");
            else if (conv == 'c') { if (arg && *arg) spec[n] = 'c', printf(spec, *arg); }
            else if (conv && strchr("diouxX", conv)) {
                char *end = "";
                long v = !arg ? 0 : *arg == '\'' || *arg == '"' ? (unsigned char)arg[1] : *arg == '-' ? strtol(arg, &end, 0) : (long)strtoul(arg, &end, 0);
                if (*end) r = error("printf", arg, "not a number");
                printf(spec, v);
            } else if (conv && strchr("eEfFgG", conv)) printf(spec, arg ? strtod(arg, NULL) : 0.0);
            else return error("printf", spec, "bad format");
        }
        if (at == before) break;
    } while (at < argc);
    return r;
}
F(cd) {
    static char old[256];
    char now[256];
    const char *to = argc > 1 ? argv[1] : var_get("HOME");
    if (!to) return error("cd", "", "HOME is not set");
    bool back = !strcmp(to, "-");
    if (back) to = var_get("OLDPWD") ? var_get("OLDPWD") : ".";
    if (getcwd(now, sizeof now)) strcpy(old, now);
    if (chdir(to)) return error("cd", to, strerror(errno));
    var_set("OLDPWD", old);
    if (getcwd(now, sizeof now)) var_set("PWD", now);
    if (back) puts(now);
    return 0;
}
F(pwd) { UNUSED; char b[256]; if (!getcwd(b, sizeof b)) return error("pwd", "", strerror(errno)); puts(b); return 0; }
F(exit) {
    static bool warned;
    if (interactive && jobs && !warned) for (struct job *j = jobs; j; j = j->next)
        if (j->stopped) { puts("There are stopped jobs. Exit again to leave them."); warned = true; return 1; }
    leave(argc > 1 ? atoi(argv[1]) & 255 : last_status);
    return 0;
}
static int names(int argc, char **argv, const char *who, bool export, bool readonly) {
    int r = 0;
    if (argc < 2 || !strcmp(argv[1], "-p")) {
        for (struct var *v = vars; v; v = v->next)
            if (v->value && ((export && v->exported) || (readonly && v->readonly))) printf("%s %s='%s'\n", who, v->name, v->value);
        return 0;
    }
    for (int i = 1; i < argc; i++) {
        char *eq = strchr(argv[i], '=');
        if (eq) *eq = 0;
        if (!is_name(argv[i], strlen(argv[i]))) { r = error(who, argv[i], "not a name"); continue; }
        if (eq && !var_set(argv[i], eq + 1)) { r = 1; continue; }
        struct var *v = var_find(argv[i], true);
        v->exported |= export;
        v->readonly |= readonly;
    }
    return r;
}
F(export) { return names(argc, argv, "export", true, false); }
F(readonly) { return names(argc, argv, "readonly", false, true); }
F(unset) {
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-v")) continue;
        if (!strcmp(argv[i], "-f")) {
            for (i++; i < argc; i++)
                for (struct func *f = funcs; f; f = f->next) if (!strcmp(f->name, argv[i])) f->name = "";
            return 0;
        }
        var_unset(argv[i]);
    }
    return 0;
}
F(local) {
    if (!func_depth) return error("local", "", "only works in a function");
    for (int i = 1; i < argc; i++) {
        char *eq = strchr(argv[i], '=');
        if (eq) *eq = 0;
        if (!is_name(argv[i], strlen(argv[i]))) return error("local", argv[i], "not a name");
        const char *v = var_get(argv[i]);
        struct local *l = xmalloc(sizeof *l);
        *l = (struct local){xstrdup(argv[i]), v ? xstrdup(v) : NULL, locals, v != NULL};
        locals = l;
        var_set(argv[i], eq ? eq + 1 : "");
    }
    return 0;
}
F(set) {
    static const struct { char c; const char *name; bool *flag; } opts[] = {{'e', "errexit", &opt_errexit}, {'u', "nounset", &opt_nounset},
        {'x', "xtrace", &opt_xtrace}, {'f', "noglob", &opt_noglob}, {0, "pipefail", &opt_pipefail}};
    if (argc == 1) {
        for (struct var *v = vars; v; v = v->next) if (v->value) printf("%s='%s'\n", v->name, v->value);
        return 0;
    }
    int i = 1;
    for (; i < argc && (*argv[i] == '-' || *argv[i] == '+') && argv[i][1]; i++) {
        bool on = *argv[i] == '-';
        if (!strcmp(argv[i], "--")) { i++; goto args; }
        for (char *p = argv[i] + 1; *p; p++) {
            bool known = false;
            const char *name = *p == 'o' && i + 1 < argc ? argv[i + 1] : NULL;
            for (int k = 0; k < 5; k++)
                if (name ? !strcmp(opts[k].name, name) : *p == opts[k].c) *opts[k].flag = on, known = true;
            if (!known) return error("set", name ? name : argv[i], "unknown option");
            if (name) i++;
            if (name) break;
        }
    }
    if (i == argc) return 0;
args:
    nparams = argc - i;
    params = xmalloc((nparams + 1) * sizeof *params);
    for (int k = 0; k < nparams; k++) params[k] = xstrdup(argv[i + k]);
    params[nparams] = NULL;
    return 0;
}
F(shift) {
    int n = argc > 1 ? atoi(argv[1]) : 1;
    if (n < 0 || n > nparams) return 1;
    params += n;
    nparams -= n;
    return 0;
}
F(break) { if (loop_depth) { int n = argc > 1 ? atoi(argv[1]) : 1; breaking = n < loop_depth ? n : loop_depth; } return 0; }
F(continue) { if (loop_depth) { int n = argc > 1 ? atoi(argv[1]) : 1; continuing = n < loop_depth ? n : loop_depth; } return 0; }
F(return) { returning = func_depth > 0; return argc > 1 ? atoi(argv[1]) & 255 : last_status; }
F(eval) {
    struct str b = {0};
    adds(&b, "");
    for (int i = 1; i < argc; i++) adds(&b, argv[i]), add(&b, ' ');
    last_status = 0;
    int r = run_text(b.s, NULL);
    free(b.s);
    return r;
}
F(source) {
    if (argc < 2) return error(argv[0], "", "needs a file");
    char **old = params;
    int n = nparams;
    if (argc > 2) params = argv + 2, nparams = argc - 2;
    last_status = 0;
    int r = run_file(argv[1]);
    params = old;
    nparams = n;
    return r;
}
F(exec) {
    if (argc < 2) return 0;
    char *path = find_command(argv[1]);
    if (!path) { error("exec", argv[1], "command not found"); if (!interactive) leave(127); return 127; }
    fflush(stdout);
    execve(path, argv + 1, var_environ());
    return error("exec", argv[1], strerror(errno));
}
F(trap) {
    if (argc == 1) {
        for (int i = 0; i <= 20; i++) if (traps[i]) printf("trap -- '%s' %s\n", traps[i], i ? sig_names[i] : "EXIT");
        return 0;
    }
    bool reset = !strcmp(argv[1], "-");
    for (int i = 2; i < argc; i++) {
        int s = signal_number(argv[i]);
        if (s < 0 || s > 20) return error("trap", argv[i], "no such signal");
        free(traps[s]);
        traps[s] = reset ? NULL : xstrdup(argv[1]);
        if (s) signal(s, reset ? SIG_DFL : *argv[1] ? trap_handler : SIG_IGN);
    }
    return 0;
}
F(read) {
    bool raw = false, silent = false;
    int i = 1, limit = 0, c = 0;
    for (; i < argc && *argv[i] == '-' && argv[i][1]; i++)
        for (char *p = argv[i] + 1; *p; p++) {
            if (*p == 'r') raw = true;
            else if (*p == 's') silent = true;
            else if (*p == 'p' && i + 1 < argc) { fflush(stdout); fputs(argv[++i], stderr); break; }
            else if (*p == 'n' && i + 1 < argc) { limit = atoi(argv[++i]); break; }
            else return error("read", argv[i], "unknown option");
        }
    const char *ifs = var_get("IFS");
    if (!ifs) ifs = " \t\n";
    struct str b = {0}, how = {0};
    adds(&b, "");
    adds(&how, "");
    bool tty = (silent || limit) && isatty(0), got = false;
    if (tty) tty_raw(0, 1);
    for (;;) {
        char ch;
        int n = read(0, &ch, 1);
        if (n < 0 && errno == EINTR && !interrupted) continue;
        c = n == 1 ? (unsigned char)ch : -1;
        if (c < 0 || c == '\n' || (tty && c == 3)) break;
        got = true;
        if (tty && c == 8) { if (b.n) b.s[--b.n] = 0, how.n--; continue; }
        if (tty && !silent) write(1, &ch, 1);
        if (c == '\\' && !raw) {
            if (read(0, &ch, 1) != 1) break;
            if (ch == '\n') continue;
            add(&b, ch);
            add(&how, 'q');
        } else add(&b, c), add(&how, ' ');
        if (limit && b.n >= limit) break;
    }
    if (tty) { tty_raw(0, 0); if (silent) fputc('\n', stderr); }
    int at = 0;
    if (i == argc) var_set("REPLY", b.s);
#define SEP(k) (how.s[k] != 'q' && strchr(ifs, b.s[k]))
#define WHITE(k) (SEP(k) && isspace((unsigned char)b.s[k]))
    for (; i < argc; i++) {
        while (at < b.n && WHITE(at)) at++;
        int from = at, end;
        if (i == argc - 1) for (end = b.n; end > at && WHITE(end - 1);) end--;
        else {
            while (at < b.n && !SEP(at)) at++;
            end = at;
            while (at < b.n && WHITE(at)) at++;
            if (at < b.n && SEP(at) && (at == end || !WHITE(at))) at++;
        }
        var_set(argv[i], copy(b.s + from, end - from));
    }
    free(b.s);
    free(how.s);
    return c < 0 && !got ? 1 : c < 0;
}

// ---- test ---------------------------------------------------------------------------------------
static char **ta;
static int tn, tp;
static bool twrong;
static bool t_or(void);
static bool t_one(void) {
    struct stat a, b;
    int left = tn - tp;
    if (left <= 0) return false;
    char *s = ta[tp];
    if (left >= 3) { // binary first: [ -f = x ] compares
        char *o = ta[tp + 1], *r = ta[tp + 2];
        static const char *const ops[] = {"=", "==", "!=", "<", ">", "-eq", "-ne", "-lt", "-le", "-gt", "-ge", "-nt", "-ot"};
        int k = 0;
        while (k < 13 && strcmp(o, ops[k])) k++;
        if (k < 13) {
            tp += 3;
            int c = strcmp(s, r);
            if (k < 5) return k == 2 ? c != 0 : k == 3 ? c < 0 : k == 4 ? c > 0 : c == 0;
            if (k >= 11) { bool x = !stat(s, &a), y = !stat(r, &b); return k == 11 ? x && (!y || a.st_mtime > b.st_mtime) : y && (!x || a.st_mtime < b.st_mtime); }
            char *e, *f;
            long x = strtol(s, &e, 10), y = strtol(r, &f, 10);
            if (*e || *f || !*s || !*r) { complain("test: %s: not a number", *e || !*s ? s : r); twrong = true; return false; }
            return k == 5 ? x == y : k == 6 ? x != y : k == 7 ? x < y : k == 8 ? x <= y : k == 9 ? x > y : x >= y;
        }
    }
    if (!strcmp(s, "!") && left > 1) { tp++; return !t_one(); }
    if (!strcmp(s, "(") && left > 2) { tp++; bool v = t_or(); if (tp < tn && !strcmp(ta[tp], ")")) tp++; else twrong = true; return v; }
    if (left >= 2 && s[0] == '-' && s[1] && !s[2] && strchr("nzefdrwxsthL", s[1])) {
        char *w = ta[tp + 1];
        tp += 2;
        if (s[1] == 'n') return *w;
        if (s[1] == 'z') return !*w;
        if (s[1] == 't') return isatty(atoi(w));
        if (stat(w, &a) || s[1] == 'h' || s[1] == 'L') return false;
        return s[1] == 'f' ? !a.st_isdir : s[1] == 'd' ? a.st_isdir : s[1] == 's' ? a.st_size > 0 : true;
    }
    tp++;
    return *s;
}
static bool t_and(void) { bool v = t_one(); while (tp < tn && !strcmp(ta[tp], "-a")) tp++, v &= t_one(); return v; }
static bool t_or(void) { bool v = t_and(); while (tp < tn && !strcmp(ta[tp], "-o")) tp++, v |= t_and(); return v; }
F(test) {
    if (!strcmp(argv[0], "[") && strcmp(argv[--argc], "]")) { error("[", "", "missing ]"); return 2; }
    ta = argv + 1;
    tn = argc - 1;
    tp = 0;
    twrong = false;
    bool v = t_or();
    if (tp < tn && !twrong) complain("test: unexpected %s", ta[tp]), twrong = true;
    return twrong ? 2 : !v;
}

// ---- jobs ------------------------------------------------------------------------------------------
F(jobs) {
    UNUSED;
    check_jobs(false);
    for (struct job *j = jobs; j; j = j->next) {
        bool done = true;
        for (int i = 0; i < j->npids; i++) done &= j->status[i] >= 0;
        printf("[%d]%c %-8s %s\n", j->id, j == jobs ? '+' : ' ', done ? "done" : j->stopped ? "stopped" : "running", j->text);
    }
    return 0;
}
F(fg) {
    struct job *j = find_job(argc > 1 ? argv[1] : NULL);
    if (!j) return error("fg", argc > 1 ? argv[1] : "", "no such job");
    puts(j->text);
    fflush(stdout);
    return foreground(j, true);
}
F(bg) {
    struct job *j = jobs;
    if (argc > 1) j = find_job(argv[1]);
    else while (j && !j->stopped) j = j->next;
    if (!j) return error("bg", argc > 1 ? argv[1] : "", "no such job");
    j->stopped = j->told = false;
    printf("[%d] %s &\n", j->id, j->text);
    return kill(-j->group, SIGCONT) ? 1 : 0;
}
F(wait) {
    int r = 0;
    if (argc < 2) while (jobs && !interrupted) { if (jobs->stopped) break; wait_job(jobs); }
    for (int i = 1; i < argc; i++) {
        struct job *j = find_job(argv[i]);
        for (struct job *k = jobs; k && *argv[i] != '%'; k = k->next) for (int p = 0; p < k->npids; p++) if (k->pids[p] == atoi(argv[i])) j = k;
        r = j ? wait_job(j) : 127;
    }
    return r;
}
F(kill) {
    int sig = SIGTERM, i = 1, r = 0;
    if (argc > 1 && !strcmp(argv[1], "-l")) {
        for (int k = 1; k <= 20; k++) if (!isdigit((unsigned char)*sig_names[k])) printf("%2d %s\n", k, sig_names[k]);
        return 0;
    }
    if (argc > 2 && !strcmp(argv[1], "-s")) sig = signal_number(argv[2]), i = 3;
    else if (argc > 1 && *argv[1] == '-' && argv[1][1] != '-') sig = signal_number(argv[1] + 1), i = 2;
    if (sig < 0) return error("kill", argv[1], "no such signal");
    if (i >= argc) return error("kill", "", "usage: kill [-SIGNAL] PID or %JOB...");
    for (; i < argc; i++) {
        struct job *j = *argv[i] == '%' ? find_job(argv[i]) : NULL;
        if (*argv[i] == '%' && !j) { r = error("kill", argv[i], "no such job"); continue; }
        if (kill(j ? -j->group : atoi(argv[i]), sig)) r = error("kill", argv[i], strerror(errno));
        else if (j && j->stopped) kill(-j->group, SIGCONT), j->stopped = false;
    }
    return r;
}

// ---- conveniences -----------------------------------------------------------------------------------
F(alias) {
    int r = 0;
    if (argc < 2) for (struct alias *a = aliases; a; a = a->next) printf("alias %s='%s'\n", a->name, a->value);
    for (int i = 1; i < argc; i++) {
        char *eq = strchr(argv[i], '=');
        struct alias *a = aliases;
        if (eq) *eq = 0;
        while (a && strcmp(a->name, argv[i])) a = a->next;
        if (!eq) { if (a) printf("alias %s='%s'\n", a->name, a->value); else r = error("alias", argv[i], "not found"); continue; }
        if (!a) { a = xmalloc(sizeof *a); *a = (struct alias){.name = xstrdup(argv[i]), .next = aliases}; aliases = a; }
        else free(a->value);
        a->value = xstrdup(eq + 1);
    }
    return r;
}
F(unalias) {
    for (int i = 1; i < argc; i++)
        for (struct alias **p = &aliases; *p;) if (!strcmp(argv[i], "-a") || !strcmp((*p)->name, argv[i])) *p = (*p)->next; else p = &(*p)->next;
    return 0;
}
F(type) {
    int r = 0;
    for (int i = 1; i < argc; i++) {
        struct alias *a = aliases;
        struct func *f = funcs;
        char *path;
        while (a && strcmp(a->name, argv[i])) a = a->next;
        while (f && strcmp(f->name, argv[i])) f = f->next;
        if (a) printf("%s is an alias for %s\n", argv[i], a->value);
        else if (f) printf("%s is a function\n", argv[i]);
        else if (find_builtin(argv[i])) printf("%s is part of the shell\n", argv[i]);
        else if ((path = find_command(argv[i]))) printf("%s is %s\n", argv[i], path);
        else printf("%s: not found\n", argv[i]), r = 1;
    }
    return r;
}
F(command) {
    if (argc > 2 && !strcmp(argv[1], "-v")) {
        char *path = find_command(argv[2]);
        if (find_builtin(argv[2])) puts(argv[2]);
        else if (path) puts(path);
        else return 1;
        return 0;
    }
    if (argc < 2) return 0;
    builtin b = find_builtin(argv[1]);
    if (b) return b(argc - 1, argv + 1);
    fflush(stdout);
    int status, pid = fork();
    if (!pid) { char *path = find_command(argv[1]); if (path) execve(path, argv + 1, var_environ()); error("command", argv[1], "not found"); _exit(127); }
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
    return WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
}
F(let) {
    long v = 0;
    for (int i = 1; i < argc; i++) if (!arith(argv[i], &v)) return 2;
    return !v;
}
F(history) {
    if (argc > 1 && !strcmp(argv[1], "-c")) { history.n = 0; return 0; }
    int from = argc > 1 ? history.n - atoi(argv[1]) : 0;
    for (int i = from < 0 ? 0 : from; i < history.n; i++) printf("%5d  %s\n", i + 1, history.v[i]);
    return 0;
}
F(getopts) {
    static int inner = 1;
    if (argc < 3) return error("getopts", "", "usage: getopts OPTIONS NAME");
    int ind = var_get("OPTIND") ? atoi(var_get("OPTIND")) : 1;
    char b[16] = "";
    if (ind < 1) ind = 1;
    if (ind > nparams || params[ind - 1][0] != '-' || !params[ind - 1][1]) { inner = 1; var_set(argv[2], "?"); return 1; }
    const char *a = params[ind - 1];
    if (!strcmp(a, "--")) { inner = 1; sprintf(b, "%d", ind + 1); var_set("OPTIND", b); var_set(argv[2], "?"); return 1; }
    char c = a[inner++];
    const char *o = c == ':' ? NULL : strchr(argv[1], c);
    char name[2] = {o ? c : '?', 0};
    if (!o) complain("-%c: unknown option", c);
    if (o && o[1] == ':') {
        if (a[inner]) var_set("OPTARG", a + inner);
        else if (ind < nparams) var_set("OPTARG", params[ind++]);
        else complain("-%c: needs a value", c), name[0] = '?';
        inner = 1;
        ind++;
    } else if (!a[inner]) inner = 1, ind++;
    sprintf(b, "%d", ind);
    var_set("OPTIND", b);
    var_set(argv[2], name);
    return 0;
}

F(help);
static const struct { const char *name; builtin f; bool special; const char *help; } all[] = {
    {".", b_source, true, ". FILE            run commands from a file here"}, {":", b_true, true, NULL}, {"[", b_test, false, NULL},
    {"alias", b_alias, false, "alias NAME=TEXT   abbreviate a command"}, {"bg", b_bg, false, "bg [%JOB]         continue a job in the background"},
    {"break", b_break, true, "break [N]         leave a loop"}, {"cd", b_cd, false, "cd [DIR | -]      change directory"},
    {"command", b_command, false, "command [-v] NAME run or find a command, not a function"},
    {"continue", b_continue, true, "continue [N]      next turn of a loop"}, {"echo", b_echo, false, "echo [-ne] TEXT   print text"},
    {"eval", b_eval, true, "eval TEXT         run text as a command"}, {"exec", b_exec, true, "exec COMMAND      replace the shell"},
    {"exit", b_exit, true, "exit [STATUS]     leave the shell"}, {"export", b_export, true, "export NAME[=V]   pass a variable to programs"},
    {"false", b_false, false, NULL}, {"fg", b_fg, false, "fg [%JOB]         bring a job to the front"},
    {"getopts", b_getopts, false, "getopts OPTS NAME read options in a script"}, {"help", b_help, false, NULL},
    {"history", b_history, false, "history [N | -c]  commands you ran"}, {"jobs", b_jobs, false, "jobs              what runs in the background"},
    {"kill", b_kill, false, "kill [-SIG] PID   send a signal"}, {"let", b_let, false, "let EXPRESSION    arithmetic"},
    {"local", b_local, false, "local NAME[=V]    variable of a function"}, {"printf", b_printf, false, "printf FORMAT ... formatted output"},
    {"pwd", b_pwd, false, "pwd               current directory"}, {"read", b_read, false, "read [-rs] NAME   read a line into variables"},
    {"readonly", b_readonly, true, "readonly NAME     protect a variable"}, {"return", b_return, true, "return [STATUS]   leave a function"},
    {"set", b_set, true, "set [-euxf] [ARG] options and parameters"}, {"shift", b_shift, true, "shift [N]         drop parameters"},
    {"source", b_source, true, NULL}, {"test", b_test, false, "test, [ ]         compare values, look at files"},
    {"trap", b_trap, true, "trap TEXT SIGNAL  react to a signal or to EXIT"}, {"true", b_true, false, NULL},
    {"type", b_type, false, "type NAME         what a command is"}, {"unalias", b_unalias, false, NULL},
    {"unset", b_unset, true, "unset NAME        remove a variable"}, {"wait", b_wait, false, "wait [PID | %JOB] wait for background jobs"},
};
#define COUNT (int)(sizeof all / sizeof *all)
F(help) {
    UNUSED;
    puts("Built into the shell:\n");
    for (int i = 0; i < COUNT; i++) if (all[i].help) printf("  %s\n", all[i].help);
    puts("\nPrograms:\n");
    DIR *d = opendir("/bin");
    int col = 0;
    for (struct dirent *e; d && (e = readdir(d));) { printf("  %-11s", e->d_name); if (++col % 5 == 0) putchar('\n'); }
    if (d) closedir(d);
    puts("\n\nTab completes, the right arrow takes the gray suggestion,\nCtrl-R searches what you ran before, Ctrl-C stops a program\nand Ctrl-Z pauses it.");
    return 0;
}
builtin find_builtin(const char *name) {
    int lo = 0, hi = COUNT;
    while (lo < hi) {
        int mid = (lo + hi) / 2, c = strcmp(name, all[mid].name);
        if (!c) return all[mid].f;
        if (c < 0) hi = mid;
        else lo = mid + 1;
    }
    return NULL;
}
bool special_builtin(const char *name) { for (int i = 0; i < COUNT; i++) if (!strcmp(all[i].name, name)) return all[i].special; return false; }
const char *builtin_name(int i) { return i < COUNT ? all[i].name : NULL; }
