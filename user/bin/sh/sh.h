// The shell. parse.c turns text into a tree, expand.c turns words into
// arguments, run.c runs the tree, line.c is the line editor.
#pragma once
#include <stdbool.h>
#include <stdlib.h>

// ---- main.c: memory that is given back in bulk, and growing strings
void *xmalloc(size_t n), *xrealloc(void *p, size_t n);
char *xstrdup(const char *s);
struct mark { struct chunk *chunk; size_t used; };
void *alloc(size_t n); // zeroed; lives until release() of an earlier mark
char *copy(const char *s, int n);
struct mark mark(void);
void release(struct mark m);
struct str { char *s; int n, cap; };
void add(struct str *b, char c), adds(struct str *b, const char *s), addn(struct str *b, const char *s, int n);
extern const char *shell_name;
extern bool interactive;
extern int last_status, last_background, shell_pid;
extern volatile int interrupted; // ctrl-c
void complain(const char *fmt, ...);
int run_text(const char *text, bool (*more)(struct str *)); // more: asks for another line
int run_file(const char *path);
__noreturn void leave(int status); // runs the EXIT trap

// ---- parse.c
enum { R_IN, R_OUT, R_APPEND, R_BOTH, R_DUP, R_HERE, R_STRING, R_ALL };
struct redir { int fd, type; char *word; bool literal; struct redir *next; };
enum { N_CMD, N_PIPE, N_AND, N_OR, N_SEQ, N_BG, N_NOT, N_TIME, N_SUB, N_GROUP, N_IF, N_WHILE, N_UNTIL, N_FOR, N_CASE, N_ITEM, N_FUNC };
struct node {
    int type, nwords, line;
    struct node *a, *b, *c, *next;
    char **words; // raw: quotes and dollars still in place
    char *text;   // what was typed, for job lists
    struct redir *redirs;
};
struct source { struct str text; int at, line; bool (*more)(struct str *); bool error; };
struct node *parse_line(struct source *src); // NULL at the end, on an error, or for an empty line
struct alias { char *name, *value; int end; struct alias *next; };
extern struct alias *aliases;
bool is_name(const char *s, int n);
const char *command_end(const char *p, const char *end); // the ) that closes $( before p

// ---- expand.c
struct var { char *name, *value; bool exported, readonly; struct var *next; };
extern struct var *vars;
extern char **params; // $1...
extern int nparams;
const char *var_get(const char *name);
bool var_set(const char *name, const char *value);
struct var *var_find(const char *name, bool create);
void var_unset(const char *name);
char **var_environ(void);
struct list { char **v; int n, cap; };
void push(struct list *l, char *s);
bool expand_words(char **words, int n, struct list *out); // false after an error
char *expand_string(const char *raw, bool here), *expand_pattern(const char *raw); // NULL after an error
bool match(const char *pattern, const char *s);
bool arith(const char *s, long *v);
extern bool opt_errexit, opt_nounset, opt_xtrace, opt_noglob, opt_pipefail;

// ---- run.c
struct func { char *name; struct node *body; struct func *next; };
extern struct func *funcs;
int run(struct node *n, bool last); // last: this process has nothing to do afterwards
char *capture(const char *command);  // $(...)
void run_traps(void);
extern char *traps[33];
struct job { int id, group, npids, *pids, *status; bool stopped, told, current; char *text; struct job *next; };
extern struct job *jobs;
void check_jobs(bool tell);
int wait_job(struct job *j), foreground(struct job *j, bool resume);
struct job *find_job(const char *spec);
extern int loop_depth, breaking, continuing, func_depth;
extern bool returning;
struct local { char *name, *value; struct local *next; bool was_set; };
extern struct local *locals;
char *find_command(const char *name); // full path, or NULL

// ---- builtin.c
typedef int (*builtin)(int argc, char **argv);
builtin find_builtin(const char *name);
const char *builtin_name(int i);
bool special_builtin(const char *name);

// ---- line.c
extern struct list history;
void history_load(void), history_add(const char *line);
char *read_line(const char *prompt); // malloc'd; NULL at the end of input
