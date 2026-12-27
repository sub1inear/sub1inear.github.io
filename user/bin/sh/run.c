#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "sh.h"

struct func *funcs;
struct job *jobs;
struct local *locals;
char *traps[33];
int loop_depth, breaking, continuing, func_depth;
bool returning;
static int tested; // inside a condition, where failing is fine
static volatile int trapped[33];

// ---- jobs ---------------------------------------------------------------------------------
static int code(int status) { return WIFEXITED(status) ? WEXITSTATUS(status) : 128 + (WIFSTOPPED(status) ? WSTOPSIG(status) : WTERMSIG(status)); }
static struct job *job_new(const char *text) {
    struct job *j = xmalloc(sizeof *j);
    *j = (struct job){.id = 1, .text = xstrdup(text ? text : "")};
    for (struct job *k = jobs; k; k = k->next) if (k->id >= j->id) j->id = k->id + 1;
    j->next = jobs;
    return jobs = j;
}
static void job_add(struct job *j, int pid) {
    j->pids = xrealloc(j->pids, (j->npids + 1) * sizeof *j->pids);
    j->status = xrealloc(j->status, (j->npids + 1) * sizeof *j->status);
    j->pids[j->npids] = pid;
    j->status[j->npids++] = -1;
    if (!j->group) j->group = pid;
}
static void job_free(struct job *j) {
    struct job **p = &jobs;
    while (*p && *p != j) p = &(*p)->next;
    if (*p) *p = j->next;
    free(j->pids);
    free(j->status);
    free(j->text);
    free(j);
}
static bool job_done(struct job *j) {
    for (int i = 0; i < j->npids; i++) if (j->status[i] < 0) return false;
    return true;
}
static void note(int pid, int status) {
    for (struct job *j = jobs; j; j = j->next)
        for (int i = 0; i < j->npids; i++)
            if (j->pids[i] == pid) {
                if (WIFSTOPPED(status)) j->stopped = true, j->told = false;
                else j->status[i] = status;
                return;
            }
}
static int job_status(struct job *j) {
    int s = code(j->status[j->npids - 1]);
    if (opt_pipefail) for (int i = 0; i < j->npids; i++) if (code(j->status[i])) s = code(j->status[i]);
    return s;
}
struct job *find_job(const char *spec) {
    struct job *j = jobs;
    if (!spec || !strcmp(spec, "%%") || !strcmp(spec, "%+")) return j;
    if (*spec == '%') spec++;
    for (; j; j = j->next)
        if (j->id == atoi(spec) || j->group == atoi(spec) || (atoi(spec) == 0 && !strncmp(j->text, spec, strlen(spec)))) break;
    return j;
}
void check_jobs(bool tell) {
    int status, pid;
    while ((pid = waitpid(-1, &status, WNOHANG | WUNTRACED)) > 0) note(pid, status);
    for (struct job *j = jobs, *next; j; j = next) {
        next = j->next;
        bool done = job_done(j);
        if (tell && done) printf("[%d] done     %s\n", j->id, j->text);
        else if (tell && j->stopped && !j->told) printf("[%d] stopped  %s\n", j->id, j->text), j->told = true;
        if (done && tell) job_free(j);
    }
    fflush(stdout);
}
int wait_job(struct job *j) { // until it ends or stops; removes it if it ended
    while (!job_done(j) && !j->stopped) {
        int status, pid = waitpid(-1, &status, WUNTRACED);
        if (pid > 0) note(pid, status);
        else if (errno != EINTR) break;
        else if (!interactive) run_traps();
        else if (interrupted) return 130;
    }
    if (j->stopped) { if (interactive) printf("[%d] stopped  %s\n", j->id, j->text), j->told = true; return 148; }
    if (!job_done(j)) { job_free(j); return 127; }
    int r = job_status(j), last = j->status[j->npids - 1], sig = WIFSIGNALED(last) ? WTERMSIG(last) : 0;
    if (sig && sig != SIGINT && sig != SIGPIPE) {
        static const char *const names[] = {[SIGHUP] = "Hung up", [SIGQUIT] = "Quit", [SIGILL] = "Illegal instruction",
            [SIGABRT] = "Aborted", [SIGFPE] = "Arithmetic error", [SIGKILL] = "Killed", [SIGSEGV] = "Segmentation fault", [SIGTERM] = "Terminated"};
        const char *name = sig <= SIGTERM && names[sig] ? names[sig] : "Killed by a signal";
        fflush(stdout);
        fprintf(stderr, "%s\n", name);
    }
    if (sig == SIGINT && interactive) interrupted = 1;
    job_free(j);
    return r;
}
int foreground(struct job *j, bool resume) {
    if (interactive) tcsetpgrp(0, j->group);
    if (resume) j->stopped = j->told = false, kill(-j->group, SIGCONT);
    int r = wait_job(j);
    if (interactive) tcsetpgrp(0, getpid()), tty_raw(0, 0);
    return r;
}
// Forks. In the child: its own process group if there is job control, and default signals.
static int spawn(struct job *j, bool background) {
    fflush(stdout);
    int pid = fork();
    if (pid < 0) { complain("cannot start a process: %s", strerror(errno)); return -1; }
    if (pid) {
        if (interactive) setpgid(pid, j && j->group ? j->group : pid);
        if (j) job_add(j, pid);
        return pid;
    }
    if (interactive) {
        setpgid(0, j && j->group ? j->group : 0);
        if (!background) tcsetpgrp(0, getpgid(0));
        signal(SIGINT, SIG_DFL);
        signal(SIGQUIT, SIG_DFL);
        signal(SIGTSTP, SIG_DFL);
        signal(SIGTERM, SIG_DFL);
    } else if (background) signal(SIGINT, SIG_IGN);
    for (int i = 0; i < 33; i++) if (traps[i] && *traps[i]) { if (i) signal(i, SIG_DFL); traps[i] = NULL; }
    interactive = false;
    jobs = NULL;
    return 0;
}

// ---- traps ----------------------------------------------------------------------------------
void run_traps(void) {
    for (int i = 1; i < 33; i++)
        if (trapped[i] && traps[i]) {
            int s = last_status;
            trapped[i] = 0;
            char *t = xstrdup(traps[i]);
            run_text(t, NULL);
            free(t);
            last_status = s;
        }
}
void trap_handler(int sig) { trapped[sig] = 1; }

// ---- redirections --------------------------------------------------------------------------------
struct saved { int fd, copy; };
static int here_text(const char *s) { // a descriptor to read s from
    char name[40];
    static int n;
    sprintf(name, "/tmp/.sh%d.%d", getpid(), n++);
    int fd = open(name, O_RDWR | O_CREAT | O_TRUNC);
    if (fd < 0) return -1;
    unlink(name);
    write(fd, s, strlen(s));
    lseek(fd, 0, 0);
    return fd;
}
static void keep(struct saved *s, int *n, int fd) {
    if (!s || *n >= 20) return;
    for (int i = 0; i < *n; i++) if (s[i].fd == fd) return;
    int c = dup_from(fd, 10);
    if (c >= 0) cloexec(c, 1);
    s[(*n)++] = (struct saved){fd, c};
}
static bool redirect(struct redir *r, struct saved *s, int *n) {
    fflush(stdout);
    for (; r; r = r->next) {
        char *w = r->type == R_HERE && r->literal ? r->word : expand_string(r->word, r->type == R_HERE);
        int fd = -1;
        if (!w) return false;
        switch (r->type) {
        case R_IN: fd = open(w, O_RDONLY); break;
        case R_OUT: fd = open(w, O_WRONLY | O_CREAT | O_TRUNC); break;
        case R_APPEND: fd = open(w, O_WRONLY | O_CREAT | O_APPEND); break;
        case R_BOTH: fd = open(w, O_RDWR | O_CREAT); break;
        case R_ALL: fd = open(w, O_WRONLY | O_CREAT | (r->literal ? O_APPEND : O_TRUNC)); break;
        case R_HERE: fd = here_text(w); break;
        case R_STRING: { char *t = alloc(strlen(w) + 2); sprintf(t, "%s\n", w); fd = here_text(t); break; }
        case R_DUP:
            keep(s, n, r->fd);
            if (!strcmp(w, "-")) { close(r->fd); continue; }
            if (strspn(w, "0123456789") != strlen(w) || dup2(atoi(w), r->fd) < 0) { complain("%s: bad descriptor", w); last_status = 1; return false; }
            continue;
        }
        if (fd < 0) { complain("%s: %s", w, strerror(errno)); last_status = 1; return false; }
        keep(s, n, r->fd);
        if (r->type == R_ALL) keep(s, n, 2);
        if (fd != r->fd) dup2(fd, r->fd), close(fd);
        if (r->type == R_ALL) dup2(r->fd, 2);
    }
    return true;
}
static void restore(struct saved *s, int n) {
    fflush(stdout);
    while (n--) {
        if (s[n].copy < 0) close(s[n].fd);
        else dup2(s[n].copy, s[n].fd), close(s[n].copy);
    }
}

// ---- simple commands -------------------------------------------------------------------------------
char *find_command(const char *name) {
    struct stat st;
    if (strchr(name, '/')) return stat(name, &st) || st.st_isdir ? NULL : copy(name, strlen(name));
    const char *path = var_get("PATH");
    for (const char *p = path ? path : "/bin"; *p;) {
        int n = strcspn(p, ":");
        char *full = alloc(n + strlen(name) + 2);
        sprintf(full, "%.*s/%s", n, p, name);
        if (*name && !stat(full, &st) && !st.st_isdir) return full;
        p += n;
        if (*p) p++;
    }
    return NULL;
}
static void execute(char **argv) { // does not return
    char *path = find_command(argv[0]);
    if (path) {
        execve(path, argv, var_environ());
        if (errno == ENOEXEC) { // text without #! is a script for us
            char *args[300] = {"sh", path};
            for (int i = 1; argv[i] && i < 297; i++) args[i + 1] = argv[i];
            execve("/bin/sh", args, var_environ());
        }
        complain("%s: %s", argv[0], strerror(errno));
        _exit(126);
    }
    struct stat st;
    bool dir = strchr(argv[0], '/') && !stat(argv[0], &st);
    complain("%s: %s", argv[0], dir ? "is a directory" : strchr(argv[0], '/') ? "no such file" : "command not found");
    _exit(dir ? 126 : 127);
}
static bool assignment(const char *w) {
    const char *eq = strchr(w, '=');
    return eq && (is_name(w, eq - w) || (eq > w && eq[-1] == '+' && is_name(w, eq - w - 1)));
}
static bool assign(const char *w, bool export) {
    const char *eq = strchr(w, '=');
    bool append = eq[-1] == '+';
    char *name = copy(w, eq - w - append), *value = expand_string(eq + 1, false);
    if (!value) return false;
    if (append && var_get(name)) {
        char *both = alloc(strlen(var_get(name)) + strlen(value) + 1);
        sprintf(both, "%s%s", var_get(name), value);
        value = both;
    }
    if (opt_xtrace) fprintf(stderr, "+ %s=%s\n", name, value);
    if (!var_set(name, value)) return false;
    if (export) var_find(name, true)->exported = true;
    return true;
}
static int call(struct func *f, int argc, char **argv) {
    char **old = params;
    int oldn = nparams, depth = loop_depth;
    struct local *before = locals;
    if (func_depth >= 200) { complain("%s: functions nested too deeply", f->name); return 1; }
    params = argv + 1;
    nparams = argc - 1;
    loop_depth = 0;
    func_depth++;
    last_status = 0;
    run(f->body, false);
    func_depth--;
    loop_depth = depth;
    returning = false;
    while (locals != before) {
        struct local *l = locals;
        if (l->was_set) var_set(l->name, l->value);
        else var_unset(l->name);
        locals = l->next;
        free(l->name);
        free(l->value);
        free(l);
    }
    params = old;
    nparams = oldn;
    return last_status;
}
static int simple(struct node *n, bool last) {
    int k = 0;
    struct list args = {0};
    while (k < n->nwords && assignment(n->words[k])) k++;
    if (!expand_words(n->words + k, n->nwords - k, &args)) { free(args.v); if (!interactive) leave(1); return 1; }
    int argc = args.n;
    char **argv = alloc((argc + 1) * sizeof *argv);
    if (argc) memcpy(argv, args.v, argc * sizeof *argv);
    free(args.v);
    struct saved s[20];
    int saved = 0, r = 0;
    if (!argc) { // only assignments; $(...) in them sets the status
        last_status = 0;
        for (int i = 0; i < k; i++) if (!assign(n->words[i], false)) return 1;
        r = last_status;
        if (!redirect(n->redirs, s, &saved)) r = 1;
        restore(s, saved);
        return r;
    }
    if (opt_xtrace) {
        fputs("+", stderr);
        for (int i = 0; i < argc; i++) fprintf(stderr, " %s", argv[i]);
        fputc('\n', stderr);
    }
    struct func *f = funcs;
    while (f && strcmp(f->name, argv[0])) f = f->next;
    builtin b = f ? NULL : find_builtin(argv[0]);
    if (f || b) {
        bool keep_vars = b && special_builtin(argv[0]), permanent = b && !strcmp(argv[0], "exec");
        struct local *old = NULL;
        for (int i = 0; i < k; i++) {
            if (!keep_vars) { // only for the duration of the command
                struct local *l = alloc(sizeof *l);
                const char *eq = strpbrk(n->words[i], "+="), *v;
                l->name = copy(n->words[i], eq - n->words[i]);
                v = var_get(l->name);
                l->was_set = v != NULL;
                l->value = v ? copy(v, strlen(v)) : NULL;
                l->next = old;
                old = l;
            }
            if (!assign(n->words[i], false)) return 1;
        }
        if (!redirect(n->redirs, permanent ? NULL : s, &saved)) r = 1;
        else r = f ? call(f, argc, argv) : b(argc, argv);
        if (!permanent) restore(s, saved);
        for (; old; old = old->next) old->was_set ? (void)var_set(old->name, old->value) : var_unset(old->name);
        return r;
    }
    struct job *j = NULL;
    if (!last) {
        // A command that does not exist needs no process, unless it is part of something bigger.
        j = job_new(n->text);
        int pid = spawn(j, false);
        if (pid < 0) { job_free(j); return 1; }
        if (pid) return foreground(j, false);
    }
    for (int i = 0; i < k; i++) if (!assign(n->words[i], true)) _exit(1);
    if (!redirect(n->redirs, NULL, NULL)) _exit(1);
    execute(argv);
    return 0;
}

// ---- everything else ----------------------------------------------------------------------------------
static int pipeline(struct node *n, bool background) {
    struct job *j = job_new(n->text);
    int in = -1;
    for (struct node *c = n->a; c; c = c->next) {
        int fd[2] = {-1, -1};
        if (c->next && pipe(fd)) { complain("cannot make a pipe: %s", strerror(errno)); break; }
        int pid = spawn(j, background);
        if (!pid) {
            if (in >= 0) dup2(in, 0), close(in);
            if (c->next) dup2(fd[1], 1), close(fd[0]), close(fd[1]);
            leave(run(c, true));
        }
        if (in >= 0) close(in);
        if (fd[1] >= 0) close(fd[1]);
        in = fd[0];
        if (pid < 0) break;
    }
    if (in >= 0) close(in);
    if (!j->npids) { job_free(j); return 1; }
    if (background) { last_background = j->pids[j->npids - 1]; if (interactive) printf("[%d] %d\n", j->id, last_background); return 0; }
    return foreground(j, false);
}
static bool stop_loop(void) { // after each turn of a loop
    if (interrupted || returning) return true;
    if (breaking) { breaking--; return true; }
    if (continuing) { if (--continuing) return true; }
    return false;
}
static int run_node(struct node *n, bool last) {
    int r = 0, pid;
    switch (n->type) {
    case N_CMD: return simple(n, last);
    case N_PIPE: return pipeline(n, false);
    case N_AND: case N_OR:
        tested++;
        r = run(n->a, false);
        tested--;
        if (interrupted || breaking || continuing || returning) return r;
        return (n->type == N_AND) == !r ? run(n->b, last) : r;
    case N_SEQ:
        r = run(n->a, false);
        return interrupted || breaking || continuing || returning ? r : run(n->b, last);
    case N_NOT:
        tested++;
        r = !run(n->a, false);
        tested--;
        return r;
    case N_TIME: {
        unsigned long t = ticks();
        r = run(n->a, false);
        t = ticks() - t;
        fflush(stdout);
        fprintf(stderr, "%lu.%03lu seconds\n", t / 1000, t % 1000);
        return r;
    }
    case N_BG:
        if (n->a->type == N_PIPE) return pipeline(n->a, true);
        {
            struct job *j = job_new(n->text);
            if ((pid = spawn(j, true)) < 0) { job_free(j); return 1; }
            if (!pid) leave(run(n->a, true));
            last_background = pid;
            if (interactive) printf("[%d] %d\n", j->id, pid);
        }
        return 0;
    case N_SUB: {
        if (last) return run(n->a, true);
        struct job *j = job_new(n->text);
        if ((pid = spawn(j, false)) < 0) { job_free(j); return 1; }
        if (!pid) {
            loop_depth = 0;
            leave(run(n->a, true));
        }
        return foreground(j, false);
    }
    case N_GROUP: return run(n->a, last);
    case N_IF:
        tested++;
        r = run(n->a, false);
        tested--;
        if (interrupted || breaking || continuing || returning) return r;
        return !r ? run(n->b, last) : n->c ? run(n->c, last) : 0;
    case N_WHILE: case N_UNTIL:
        loop_depth++;
        for (;;) {
            tested++;
            int c = run(n->a, false);
            tested--;
            if (stop_loop() || !c == (n->type == N_UNTIL)) break;
            r = run(n->b, false);
            if (stop_loop()) break;
        }
        loop_depth--;
        return r;
    case N_FOR: {
        struct list l = {0};
        if (!n->b) for (int i = 0; i < nparams; i++) push(&l, params[i]);
        else if (!expand_words(n->words + 1, n->nwords - 1, &l)) { free(l.v); return 1; }
        loop_depth++;
        for (int i = 0; i < l.n; i++) {
            if (!var_set(n->words[0], l.v[i])) { r = 1; break; }
            r = run(n->a, false);
            if (stop_loop()) break;
        }
        loop_depth--;
        free(l.v);
        return r;
    }
    case N_CASE: {
        char *w = expand_string(n->words[0], false);
        if (!w) return 1;
        for (struct node *i = n->a; i; i = i->next)
            for (int k = 0; k < i->nwords; k++) {
                char *p = expand_pattern(i->words[k]);
                if (!p) return 1;
                if (match(p, w)) return i->a ? run(i->a, last) : 0;
            }
        return 0;
    }
    case N_FUNC: {
        struct func *f = funcs;
        while (f && strcmp(f->name, n->words[0])) f = f->next;
        if (!f) {
            f = xmalloc(sizeof *f);
            f->name = xstrdup(n->words[0]);
            f->next = funcs;
        } else { // to the front, so that run_text sees a change and keeps the tree
            struct func **p = &funcs;
            while (*p != f) p = &(*p)->next;
            *p = f->next;
            struct func *g = xmalloc(sizeof *g);
            *g = (struct func){f->name, NULL, funcs};
            free(f);
            f = g;
        }
        f->body = n->a;
        funcs = f;
        return 0;
    }
    }
    return r;
}
int run(struct node *n, bool last) {
    if (!n || interrupted) return last_status;
    run_traps();
    struct saved s[20];
    int saved = 0, r;
    struct func *before = funcs;
    struct mark m = mark();
    if (traps[0] && getpid() == shell_pid) last = false;
    if (n->type != N_CMD && n->redirs) {
        if (redirect(n->redirs, s, &saved)) r = run_node(n, false);
        else r = 1;
        restore(s, saved);
    } else r = run_node(n, last);
    if (funcs == before) release(m);
    last_status = r;
    // set -e: a plain command that fails ends the shell.
    if (r && opt_errexit && !tested && (n->type == N_CMD || n->type == N_PIPE || n->type == N_SUB) && !returning) leave(r);
    return r;
}
char *capture(const char *command) {
    int fd[2];
    if (pipe(fd)) { complain("cannot make a pipe"); return ""; }
    fflush(stdout);
    int pid = fork();
    if (!pid) {
        dup2(fd[1], 1);
        close(fd[0]);
        close(fd[1]);
        interactive = false;
        jobs = NULL;
        if (traps[0]) traps[0] = NULL;
        loop_depth = 0;
        opt_errexit = false;
        signal(SIGINT, SIG_DFL);
        leave(run_text(command, NULL));
    }
    close(fd[1]);
    struct str b = {0};
    char block[1000];
    adds(&b, "");
    for (int n; (n = read(fd[0], block, sizeof block)) > 0 || (n < 0 && errno == EINTR && !interrupted);)
        for (int i = 0; i < n; i++) if (block[i]) add(&b, block[i]);
    close(fd[0]);
    int status = 0;
    while (pid > 0 && waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
    last_status = code(status);
    while (b.n && b.s[b.n - 1] == '\n') b.n--;
    char *r = copy(b.s, b.n);
    free(b.s);
    return r;
}
