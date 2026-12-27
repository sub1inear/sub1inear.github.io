#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "sh.h"

struct alias *aliases;
enum { T_END, T_NEWLINE, T_WORD, T_OP };
static struct source *src;
static struct { int type, start, end, fd; char *s; bool quoted; } tok; // fd: a number right before < or >
static bool peeked;
static struct redir *here[16]; // bodies that follow the current line
static int nhere;

static struct node *parse_list(const char *const *ends);
static void next(void);

static void fail(const char *what) {
    if (!src->error) {
        if (interactive) complain("syntax error: %s", what);
        else complain("line %d: syntax error: %s", src->line, what);
    }
    src->error = true;
    tok.type = T_END;
    peeked = true;
}
static int cur(void) { // the character at hand; asks for more text when a command is unfinished
    return src->at < src->text.n ? (unsigned char)src->text.s[src->at] : 0;
}
static bool more(void) { return src->more && src->more(&src->text); }
static int need(const char *what) { // like cur, inside quotes and brackets
    while (src->at >= src->text.n)
        if (src->error || !more()) { fail(what); return 0; }
    return cur();
}
static void step(void) { if (cur() == '\n') src->line++; src->at++; }

// ---- words ------------------------------------------------------------------------------
static void skip_dollar(void);
static void skip_double(char end) { // up to and including end, honouring what lives inside
    for (int c; (c = need(end == '"' ? "missing \"" : "missing }"));) {
        if (c == '\\') { step(); if (need("missing character after \\")) step(); }
        else if (c == end) { step(); return; }
        else if (c == '$') skip_dollar();
        else if (c == '`') { step(); while ((c = need("missing `")) && c != '`') { if (c == '\\') step(); step(); } if (c) step(); }
        else if (end == '}' && c == '\'') { step(); while ((c = need("missing '")) && c != '\'') step(); if (c) step(); }
        else if (end == '}' && c == '"') { step(); skip_double('"'); }
        else step();
        if (src->error) return;
    }
}
static void skip_dollar(void) {
    step();
    if (cur() == '{') { step(); skip_double('}'); }
    else if (cur() == '(' && src->at + 1 < src->text.n && src->text.s[src->at + 1] == '(') {
        int depth = 0;
        do {
            int c = need("missing ))");
            if (!c) return;
            depth += (c == '(') - (c == ')');
            step();
        } while (depth);
    } else if (cur() == '(') { // read it as the commands it is, to find where it ends
        static const char *const ends[] = {")", NULL};
        step();
        bool had = peeked;
        __typeof__(tok) old = tok;
        peeked = false;
        while (!src->error) {
            parse_list(ends);
            next();
            if (tok.type == T_OP && !strcmp(tok.s, ")")) break;
            if (tok.type == T_END && !src->error && !more()) fail("missing )");
        }
        tok = src->error ? tok : old;
        peeked = src->error ? true : had;
    }
}
static void read_word(void) {
    tok.type = T_WORD;
    tok.quoted = false;
    for (int c; (c = cur()) && !strchr(" \t\n;&|<>()", c);) {
        if (c == '\\') {
            tok.quoted = true;
            step();
            if (cur() == '\n') { step(); if (src->at >= src->text.n) more(); continue; }
            if (cur()) step();
        } else if (c == '\'') {
            tok.quoted = true;
            step();
            while ((c = need("missing '")) && c != '\'') step();
            if (c) step();
        } else if (c == '"') { tok.quoted = true; step(); skip_double('"'); }
        else if (c == '`') { step(); while ((c = need("missing `")) && c != '`') { if (c == '\\') step(); step(); } if (c) step(); }
        else if (c == '$') {
            if (src->text.s[src->at + 1] == '\'') { // $'...'
                step(), step();
                while ((c = need("missing '")) && c != '\'') { if (c == '\\') step(); step(); }
                if (c) step();
            } else skip_dollar();
        } else step();
        if (src->error) return;
    }
}
static void read_heredocs(void) { // the newline has just been taken
    for (int i = 0; i < nhere && !src->error; i++) {
        struct redir *r = here[i];
        struct str body = {0};
        bool tabs = r->fd < 0; // <<-
        if (tabs) r->fd = ~r->fd;
        char *end = alloc(strlen(r->word) + 1);
        int n = 0;
        for (char *p = r->word; *p; p++)
            if (*p != '\'' && *p != '"' && *p != '\\') end[n++] = *p;
        r->literal = strlen(r->word) != strlen(end);
        adds(&body, "");
        for (;;) {
            if (src->at >= src->text.n && !more()) break;
            while (tabs && cur() == '\t') src->at++;
            char *line = src->text.s + src->at, *nl = strchr(line, '\n');
            int len = nl ? nl - line : (int)strlen(line);
            src->at += len + (nl != NULL);
            src->line++;
            if (len == n && !strncmp(line, end, n)) break;
            addn(&body, line, len);
            add(&body, '\n');
        }
        r->word = copy(body.s, body.n);
        free(body.s);
    }
    nhere = 0;
}
static void next(void) {
    if (peeked) { peeked = false; return; }
    tok.fd = -1;
    for (;;) {
        int c = cur();
        if (c == ' ' || c == '\t') src->at++;
        else if (c == '\\' && src->text.s[src->at + 1] == '\n') { src->at += 2; src->line++; if (src->at >= src->text.n) more(); }
        else if (c == '#') while (cur() && cur() != '\n') src->at++;
        else break;
    }
    tok.start = src->at;
    int c = cur();
    if (!c) tok.type = T_END;
    else if (c == '\n') {
        step();
        tok.type = T_NEWLINE;
        read_heredocs();
    } else if (strchr(";&|<>()", c)) {
        static const char *const ops[] = {"<<-", "<<<", "&>>", "&&", "||", ";;", "<<", ">>", "<&", ">&", "<>", ">|", "&>",
                                          ";", "&", "|", "<", ">", "(", ")"};
        for (int i = 0;; i++) {
            int n = strlen(ops[i]);
            if (strncmp(src->text.s + src->at, ops[i], n)) continue;
            src->at += n;
            tok.type = T_OP;
            tok.s = (char *)ops[i];
            break;
        }
    } else {
        read_word();
        if (src->error) return;
        tok.s = copy(src->text.s + tok.start, src->at - tok.start);
        if ((cur() == '<' || cur() == '>') && strspn(tok.s, "0123456789") == strlen(tok.s) && strlen(tok.s) < 3) {
            int fd = atoi(tok.s);
            next();
            tok.fd = fd;
        }
    }
    tok.end = src->at;
}
static void peek(void) { next(); peeked = true; }
static bool is_op(const char *s) { peek(); return tok.type == T_OP && !strcmp(tok.s, s); }
static bool is_word(const char *s) { peek(); return tok.type == T_WORD && !tok.quoted && !strcmp(tok.s, s); }
static bool take_op(const char *s) { bool y = is_op(s); if (y) peeked = false; return y; }
static bool take_word(const char *s) { bool y = is_word(s); if (y) peeked = false; return y; }
// Newlines where a command cannot end; reads on if the text stops here.
static void skip_newlines(void) {
    for (;;) {
        peek();
        if (tok.type == T_NEWLINE) peeked = false;
        else if (tok.type == T_END && !src->error && more()) peeked = false;
        else return;
    }
}
static void expect(const char *s) {
    char b[60];
    if (take_word(s) || take_op(s)) return;
    if (tok.type == T_WORD || tok.type == T_OP) snprintf(b, sizeof b, "expected %s before %.30s", s, tok.s);
    else snprintf(b, sizeof b, "expected %s", s);
    fail(b);
}

// ---- commands ----------------------------------------------------------------------------
static struct node *new_node(int type, struct node *a, struct node *b) {
    struct node *n = alloc(sizeof *n);
    n->type = type;
    n->a = a;
    n->b = b;
    n->line = src->line;
    return n;
}
static void add_word(struct node *n, char *w) {
    if (!(n->nwords & (n->nwords + 1)) || !n->words) { // full at 0, 1, 3, 7...
        char **v = alloc(((n->nwords + 1) * 2) * sizeof *v);
        if (n->nwords) memcpy(v, n->words, n->nwords * sizeof *v);
        n->words = v;
    }
    n->words[n->nwords++] = w;
}
static bool redirect(struct node *n) {
    peek();
    if (tok.type != T_OP || !strpbrk(tok.s, "<>")) return false;
    static const struct { const char *op; int type, fd; } kinds[] = {
        {"<", R_IN, 0}, {">", R_OUT, 1}, {">|", R_OUT, 1}, {">>", R_APPEND, 1}, {"<>", R_BOTH, 0}, {"<&", R_DUP, 0},
        {">&", R_DUP, 1}, {"<<", R_HERE, 0}, {"<<-", R_HERE, 0}, {"<<<", R_STRING, 0}, {"&>", R_ALL, 1}, {"&>>", R_ALL, 1}};
    int i = 0, fd = tok.fd;
    while (strcmp(kinds[i].op, tok.s)) i++;
    peeked = false;
    struct redir *r = alloc(sizeof *r), **at = &n->redirs;
    r->type = kinds[i].type;
    r->fd = fd >= 0 ? fd : kinds[i].fd;
    r->literal = !strcmp(tok.s, "&>>");
    next();
    if (tok.type != T_WORD) { fail("a redirection needs a file name"); return true; }
    r->word = tok.s;
    if (r->type == R_HERE) {
        if (nhere == 16) fail("too many here-documents");
        else here[nhere++] = r;
        if (!strcmp(kinds[i].op, "<<-")) r->fd = ~r->fd;
    }
    while (*at) at = &(*at)->next;
    *at = r;
    return true;
}
static bool ends_list(const char *const *ends) {
    peek();
    if (tok.type == T_END) return true;
    for (; ends && *ends; ends++)
        if (is_op(*ends) || is_word(*ends)) return true;
    return false;
}
static struct node *body(const char *end) {
    const char *ends[] = {end, NULL};
    skip_newlines();
    struct node *n = parse_list(ends);
    if (!n && !src->error) fail("expected a command");
    expect(end);
    return n;
}
static struct node *parse_if(void) {
    static const char *const then[] = {"then", NULL}, *const rest[] = {"elif", "else", "fi", NULL};
    struct node *n = new_node(N_IF, NULL, NULL);
    skip_newlines();
    n->a = parse_list(then);
    expect("then");
    skip_newlines();
    n->b = parse_list(rest);
    if (take_word("elif")) { n->c = parse_if(); return n; }
    if (take_word("else")) n->c = body("fi");
    else expect("fi");
    return n;
}
static struct node *parse_case(void) {
    static const char *const ends[] = {";;", "esac", NULL};
    struct node *n = new_node(N_CASE, NULL, NULL), **at = &n->a;
    next();
    if (tok.type != T_WORD) { fail("case needs a word"); return n; }
    add_word(n, tok.s);
    skip_newlines();
    expect("in");
    for (;;) {
        skip_newlines();
        if (src->error || take_word("esac")) return n;
        struct node *item = *at = new_node(N_ITEM, NULL, NULL);
        at = &item->next;
        take_op("(");
        do {
            next();
            if (tok.type != T_WORD) { fail("case needs a pattern"); return n; }
            add_word(item, tok.s);
        } while (take_op("|"));
        expect(")");
        skip_newlines();
        item->a = parse_list(ends);
        if (!take_op(";;")) { skip_newlines(); expect("esac"); return n; }
    }
}
static struct node *parse_for(void) {
    struct node *n = new_node(N_FOR, NULL, NULL);
    next();
    if (tok.type != T_WORD || !is_name(tok.s, strlen(tok.s))) { fail("for needs a variable name"); return n; }
    add_word(n, tok.s);
    skip_newlines();
    if (take_word("in")) {
        for (peek(); tok.type == T_WORD; peek()) peeked = false, add_word(n, tok.s);
        n->b = n; // there was a list, even if it is empty
    }
    if (!take_op(";")) {}
    skip_newlines();
    expect("do");
    n->a = body("done");
    return n;
}
static void try_alias(void) { // replaces the word in the text and reads again
    for (int guard = 0; guard < 20; guard++) {
        peek();
        if (tok.type != T_WORD || tok.quoted) return;
        struct alias *a = aliases;
        while (a && (strcmp(a->name, tok.s) || tok.start < a->end)) a = a->next;
        if (!a) return;
        int old = tok.end - tok.start, n = strlen(a->value), rest = src->text.n - tok.end;
        for (struct alias *b = aliases; b; b = b->next)
            if (b->end > tok.start) b->end += n - old;
        a->end = tok.start + n;
        char *tail = xstrdup(src->text.s + tok.end);
        src->text.n = tok.start;
        adds(&src->text, a->value);
        addn(&src->text, tail, rest);
        free(tail);
        src->at = tok.start;
        peeked = false;
    }
}
static struct node *parse_command(void) {
    struct node *n = NULL;
    try_alias();
    int start = tok.start;
    if (take_op("(")) n = new_node(N_SUB, body(")"), NULL);
    else if (take_word("{")) n = new_node(N_GROUP, body("}"), NULL);
    else if (take_word("if")) n = parse_if();
    else if (is_word("while") || is_word("until")) {
        n = new_node(is_word("while") ? N_WHILE : N_UNTIL, NULL, NULL);
        peeked = false;
        n->a = body("do");
        n->b = body("done");
    } else if (take_word("for")) n = parse_for();
    else if (take_word("case")) n = parse_case();
    if (n) {
        while (redirect(n)) {}
    } else {
        bool function = take_word("function");
        n = new_node(N_CMD, NULL, NULL);
        for (;;) {
            if (redirect(n)) continue;
            if (tok.type != T_WORD) break;
            peeked = false;
            char *w = tok.s;
            bool plain = !tok.quoted;
            add_word(n, w);
            if (n->nwords == 1 && plain && !n->redirs && !strchr(w, '=') && (function || is_op("("))) {
                if (take_op("(")) expect(")");
                skip_newlines();
                n->type = N_FUNC;
                n->a = parse_command();
                if (!n->a && !src->error) fail("a function needs a body");
                return n;
            }
        }
        if (!n->nwords && !n->redirs) {
            if (tok.type == T_OP && !src->error) {
                char b[40];
                snprintf(b, sizeof b, "unexpected %s", tok.s);
                fail(b);
            }
            return NULL;
        }
    }
    if (!src->error) {
        int end = peeked ? tok.start : src->at;
        while (end > start && strchr(" \t\n", src->text.s[end - 1])) end--;
        n->text = copy(src->text.s + start, end > start ? end - start : 0);
    }
    return n;
}
static struct node *parse_pipeline(void) {
    bool not = false, timed = false;
    for (;;)
        if (take_word("!")) not = !not;
        else if (take_word("time")) timed = true;
        else break;
    struct node *n = parse_command(), *last = n;
    if (n && is_op("|")) {
        struct node *p = new_node(N_PIPE, n, NULL);
        struct str text = {0};
        adds(&text, n->text);
        while (take_op("|")) {
            skip_newlines();
            last = last->next = parse_command();
            if (!last) { if (!src->error) fail("expected a command after |"); return NULL; }
            adds(&text, " | ");
            if (last->text) adds(&text, last->text);
        }
        n = p;
        n->text = copy(text.s, text.n);
        free(text.s);
    }
    if (n && timed) n = new_node(N_TIME, n, NULL);
    if (n && not) n = new_node(N_NOT, n, NULL);
    return n;
}
static struct node *parse_and_or(void) {
    struct node *n = parse_pipeline();
    while (n && (is_op("&&") || is_op("||"))) {
        int type = is_op("&&") ? N_AND : N_OR, at = tok.start;
        peeked = false;
        skip_newlines();
        struct node *b = parse_pipeline(), *m;
        if (!b) { if (!src->error) fail("expected a command after && or ||"); return NULL; }
        (void)at;
        m = new_node(type, n, b);
        struct str text = {0};
        adds(&text, n->text ? n->text : "");
        adds(&text, type == N_AND ? " && " : " || ");
        adds(&text, b->text ? b->text : "");
        m->text = copy(text.s, text.n);
        free(text.s);
        n = m;
    }
    return n;
}
// Commands up to one of the given words; without any, up to the end of the line.
static struct node *parse_list(const char *const *ends) {
    struct node *list = NULL;
    while (!src->error && !ends_list(ends)) {
        struct node *n = parse_and_or();
        if (!n) break;
        bool line = false;
        if (take_op("&")) n = new_node(N_BG, n, NULL), n->text = n->a->text;
        else if (!take_op(";")) {
            peek();
            if (tok.type == T_NEWLINE) line = true;
            else if (!ends_list(ends)) {
                char b[60];
                snprintf(b, sizeof b, "unexpected %.40s", tok.s);
                fail(b);
            }
        }
        list = list ? new_node(N_SEQ, list, n) : n;
        if (ends) skip_newlines();
        else if (line) break;
    }
    return list;
}
struct node *parse_line(struct source *s) {
    src = s;
    struct source *outer = s;
    peeked = false;
    nhere = 0;
    for (struct alias *a = aliases; a; a = a->next) a->end = 0;
    struct node *n = parse_list(NULL);
    if (!src->error) {
        next();
        if (tok.type == T_OP) fail(!strcmp(tok.s, ")") ? "unexpected )" : "unexpected operator");
    }
    peeked = false;
    src = outer;
    return src->error ? NULL : n;
}
const char *command_end(const char *p, const char *end) {
    static const char *const ends[] = {")", NULL};
    struct source own = {.line = 1}, *old_src = src;
    __typeof__(tok) old_tok = tok;
    bool old_peeked = peeked;
    int old_here = nhere, at;
    addn(&own.text, p, end - p);
    src = &own;
    peeked = false;
    nhere = 0;
    do {
        parse_list(ends);
        next();
    } while (!own.error && tok.type == T_NEWLINE);
    at = own.error || tok.type != T_OP ? end - p : tok.start;
    free(own.text.s);
    src = old_src;
    tok = old_tok;
    peeked = old_peeked;
    nhere = old_here;
    return p + at;
}
bool is_name(const char *s, int n) {
    if (n <= 0 || isdigit((unsigned char)*s)) return false;
    for (; n--; s++)
        if (!isalnum((unsigned char)*s) && *s != '_') return false;
    return true;
}
