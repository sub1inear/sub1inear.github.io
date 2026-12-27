#include <errno.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "sh.h"

const char *shell_name = "sh";
bool interactive;
int last_status, last_background, shell_pid;
volatile int interrupted;

void *xrealloc(void *p, size_t n) {
    p = realloc(p, n ? n : 1);
    if (p) return p;
    fputs("sh: out of memory\n", stderr);
    _exit(2);
}
void *xmalloc(size_t n) { return xrealloc(NULL, n); }
char *xstrdup(const char *s) { return strcpy(xmalloc(strlen(s) + 1), s); }

struct chunk { struct chunk *before; size_t size; char data[]; };
static struct chunk *chunk;
static size_t used;
void *alloc(size_t n) {
    n = (n + 7) & ~7u;
    if (!chunk || used + n > chunk->size) {
        size_t size = n > 8000 ? n : 8000;
        struct chunk *c = xmalloc(sizeof *c + size);
        c->before = chunk;
        c->size = size;
        chunk = c;
        used = 0;
    }
    used += n;
    return memset(chunk->data + used - n, 0, n);
}
struct mark mark(void) { return (struct mark){chunk, used}; }
void release(struct mark m) {
    while (chunk != m.chunk) {
        struct chunk *c = chunk;
        chunk = c->before;
        free(c);
    }
    used = m.used;
}
char *copy(const char *s, int n) { return memcpy(alloc(n + 1), s, n); }
void addn(struct str *b, const char *s, int n) {
    if (b->n + n + 1 > b->cap) b->s = xrealloc(b->s, b->cap = (b->n + n + 1) * 2);
    memcpy(b->s + b->n, s, n);
    b->s[b->n += n] = 0;
}
void add(struct str *b, char c) { addn(b, &c, 1); }
void adds(struct str *b, const char *s) { addn(b, s, strlen(s)); }
void complain(const char *fmt, ...) {
    va_list ap;
    char b[500];
    va_start(ap, fmt);
    vsnprintf(b, sizeof b, fmt, ap);
    va_end(ap);
    fflush(stdout);
    fprintf(stderr, "%s: %s\n", shell_name, b);
}
void leave(int status) {
    run_traps();
    char *t = traps[0];
    if (t && getpid() == shell_pid) {
        traps[0] = NULL;
        last_status = status;
        run_text(t, NULL);
    }
    exit(status);
}

int run_text(const char *text, bool (*more)(struct str *)) {
    struct source src = {.more = more, .line = 1};
    adds(&src.text, text);
    while (!breaking && !continuing && !returning) {
        struct mark m = mark();
        struct func *before = funcs;
        struct node *n = parse_line(&src);
        if (src.error) {
            last_status = 2;
            src.error = false;
            if (!more) break;
            src.at = src.text.n; // drop the rest of what was typed
        } else if (n) {
            // The last command of a string needs no process of its own.
            int k = src.at;
            while (src.text.s[k] == '\n' || src.text.s[k] == ' ') k++;
            run(n, !more && !src.text.s[k] && getpid() != shell_pid);
        }
        if (funcs == before) release(m); // else the tree holds a function
        if (interrupted) {
            interrupted = 0;
            last_status = 130;
            if (!interactive) leave(130);
        }
        if (src.at >= src.text.n) {
            if (!more) break;
            src.text.n = src.at = 0;
            if (!more(&src.text)) break;
        }
    }
    free(src.text.s);
    return last_status;
}
int run_file(const char *path) {
    FILE *f = fopen(path, "r");
    struct stat st;
    if (!f || (!fstat(fileno(f), &st) && st.st_isdir)) {
        complain("%s: %s", path, f ? "Is a directory" : strerror(errno));
        if (f) fclose(f);
        return last_status = 127;
    }
    struct str b = {0};
    char block[2000];
    add(&b, '\n');
    b.n = 0;
    for (int n; (n = fread(block, 1, sizeof block, f)) > 0;)
        for (int i = 0; i < n; i++)
            if (block[i] != '\r') add(&b, block[i]);
    fclose(f);
    b.s[b.n] = 0;
    int r = run_text(b.s, NULL);
    free(b.s);
    return r;
}

// ---- the prompt -------------------------------------------------------------------------
static char *prompt(const char *name, const char *fallback) {
    const char *p = var_get(name), *home = var_get("HOME");
    struct str b = {0};
    char dir[256];
    adds(&b, "");
    for (p = p ? p : fallback; *p; p++) {
        if (*p != '\\') { add(&b, *p); continue; }
        switch (*++p) {
        case 'w': case 'W':
            if (!getcwd(dir, sizeof dir)) strcpy(dir, "?");
            int n = home ? strlen(home) : 0;
            char *d = n && !strncmp(dir, home, n) && (!dir[n] || dir[n] == '/') ? (dir[n - 1] = '~', dir + n - 1) : dir;
            adds(&b, *p == 'W' && strrchr(d, '/') && strrchr(d, '/')[1] ? strrchr(d, '/') + 1 : d);
            break;
        case 'u': adds(&b, "sub1inear"); break;
        case 'h': adds(&b, "o(n)"); break;
        case 'e': add(&b, 27); break;
        case 'n': add(&b, '\n'); break;
        case '?': if (last_status) add(&b, '0' + last_status % 10); break;
        case '$': adds(&b, last_status ? "\033[91m$\033[0m" : "\033[97m$\033[0m"); break; // red after a failure
        case '[': case ']': break;
        case 0: p--; break;
        default: add(&b, *p);
        }
    }
    return b.s;
}
static bool ask_with(struct str *text, char *p) {
    char *line = read_line(p);
    free(p);
    if (!line) return false;
    adds(text, line);
    add(text, '\n');
    free(line);
    return true;
}
#define PS1 "\\e[1;32m\\w\\e[0m \\$ "
static bool first_line = true;
static bool ask(struct str *text) { // called for a new command, or for the rest of one
    if (text->n && !first_line) return ask_with(text, prompt("PS2", "\\e[90m>\\e[0m "));
    check_jobs(true);
    run_traps();
    return ask_with(text, prompt("PS1", PS1));
}

static void on_interrupt(int sig) { (void)sig; interrupted = 1; }
int main(int argc, char **argv) {
    const char *command = NULL;
    bool stay = false; // -i -c: go on after the command
    int i = 1;
    shell_pid = getpid();
    for (char **e = environ; *e; e++) {
        char *eq = strchr(*e, '=');
        if (!eq || !is_name(*e, eq - *e)) continue;
        char name[100];
        snprintf(name, sizeof name, "%.*s", (int)(eq - *e), *e);
        var_set(name, eq + 1);
        var_find(name, true)->exported = true;
    }
    for (; i < argc && (*argv[i] == '-' || *argv[i] == '+') && argv[i][1]; i++) {
        bool on = *argv[i] == '-';
        for (char *p = argv[i] + 1; *p; p++) {
            if (*p == 'c' && i + 1 < argc) command = argv[i + 1];
            else if (*p == 'e') opt_errexit = on;
            else if (*p == 'u') opt_nounset = on;
            else if (*p == 'x') opt_xtrace = on;
            else if (*p == 'f') opt_noglob = on;
            else if (*p == 'i') stay = true;
            else if (*p != 'l' && *p != 's') {
                complain("-%c: unknown option", *p);
                return 2;
            }
        }
    }
    if (command) i++;
    const char *file = !command && i < argc ? argv[i++] : NULL;
    if (command && i < argc) shell_name = argv[i++];
    if (file) shell_name = file;
    params = argv + i;
    nparams = argc - i;
    if (command && !stay) leave(run_text(command, NULL));
    if (file) leave(run_file(file));

    interactive = isatty(0);
    if (!interactive) {
        struct str b = {0};
        char block[1000];
        adds(&b, "");
        for (int n; (n = read(0, block, sizeof block)) > 0 || (n < 0 && errno == EINTR);)
            if (n > 0) addn(&b, block, n);
        leave(run_text(b.s, NULL));
    }
    signal(SIGINT, on_interrupt);
    signal(SIGQUIT, SIG_IGN);
    signal(SIGTSTP, SIG_IGN);
    signal(SIGTERM, SIG_IGN);
    setpgid(0, 0);
    tcsetpgrp(0, getpid());
    history_load();
    struct stat st;
    char rc[256];
    snprintf(rc, sizeof rc, "%s/.shrc", var_get("HOME") ? var_get("HOME") : "");
    if (!stat(rc, &st)) run_file(rc);
    if (command) { // shown as if it had been typed, but not part of the history
        char *p = prompt("PS1", PS1);
        printf("%s%s\n", p, command);
        free(p);
        run_text(command, NULL);
    }
    for (;;) {
        struct str line = {0};
        first_line = true;
        if (!ask(&line)) { putchar('\n'); break; }
        first_line = false;
        run_text(line.s, ask);
        free(line.s);
        break;
    }
    for (struct job *j = jobs; j; j = j->next) kill(-j->group, SIGHUP), kill(-j->group, SIGCONT);
    leave(last_status);
}
