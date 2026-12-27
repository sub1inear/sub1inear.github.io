// Text to tokens, then macros and #directives.
#include "cc.h"
#include <time.h>

struct hide { Name *name; struct hide *next; };
struct arg { Name *name; Tok *toks, *expanded; int is_rest; struct arg *next; };
struct macro { struct arg *params; int is_function, builtin; Tok *body; };
enum { B_NONE, B_LINE, B_FILE };

// ---- names ----------------------------------------------------------------------------
static Name *names[4096];
Name *intern(const char *s, int n) {
    unsigned h = 0;
    for (int i = 0; i < n; i++) h = h * 31 + (unsigned char)s[i];
    Name **p = &names[h % LEN(names)];
    for (; *p; p = &(*p)->link) if ((*p)->len == n && !memcmp((*p)->s, s, n)) return *p;
    *p = alloc(sizeof **p);
    (*p)->s = copy_text(s, n);
    (*p)->len = n;
    return *p;
}

// ---- text to tokens ---------------------------------------------------------------------
static const struct { char s[4]; int op; } puncts[] = { // longest first
    {"...", P_DOTS}, {"<<=", P_SHLEQ}, {">>=", P_SHREQ}, {"->", P_ARROW}, {"++", P_INC}, {"--", P_DEC}, {"<<", P_SHL}, {">>", P_SHR}, {"<=", P_LE},
    {">=", P_GE}, {"==", P_EQ}, {"!=", P_NE}, {"&&", P_LAND}, {"||", P_LOR}, {"*=", P_MULEQ}, {"/=", P_DIVEQ}, {"%=", P_MODEQ}, {"+=", P_ADDEQ},
    {"-=", P_SUBEQ}, {"&=", P_ANDEQ}, {"^=", P_XOREQ}, {"|=", P_OREQ}, {"##", P_PASTE}};

// Trigraphs, and lines that end in a backslash. A joined line is followed by
// as many empty ones, so that the numbers of later lines stay right.
static char *clean(char *s) {
    char *d = s, *start = s;
    int owed = 0;
    while (*s) {
        char c = *s++;
        if (c == '\r' && *s == '\n') continue;
        if (c == '?' && *s == '?' && s[1]) {
            const char *from = "=(/)'<!>-", *k = strchr(from, s[1]);
            if (k) c = "#[\\]^{|}~"[k - from], s += 2;
        }
        if (c == '\\' && (*s == '\n' || (*s == '\r' && s[1] == '\n'))) { s += *s == '\r' ? 2 : 1; owed++; continue; }
        *d++ = c;
        if (c == '\n') while (owed) *d++ = '\n', owed--;
    }
    if (d > start && d[-1] != '\n') *d++ = '\n';
    *d = 0;
    return start;
}
static int letter(int c) { return isalnum(c) || c == '_' || c >= 0x80; }
static Tok *tokenize(char *text, const char *file, Tok **last) { // *last: the end marker
    Tok head, *cur = &head;
    int line = 1, bol = 1, space = 0;
    const char *p = text;
    for (;;) {
        if (*p == '\n') { line++; p++; bol = 1; space = 0; continue; }
        if (*p == ' ' || (*p >= '\t' && *p <= '\r')) { p++; space = 1; continue; }
        Tok *t = alloc(sizeof *t);
        t->s = p;
        t->file = file;
        t->text = text;
        t->line = line;
        t->at = t;
        t->bol = bol;
        t->space = space;
        if (p[0] == '/' && p[1] == '*') {
            for (p += 2; *p && !(p[0] == '*' && p[1] == '/'); p++) line += *p == '\n';
            if (!*p) error_at(t, "this comment never ends");
            else p += 2;
            space = 1;
            continue;
        }
        if (p[0] == '/' && p[1] == '/' && !strict) { while (*p && *p != '\n') p++; continue; }
        bol = space = 0;
        cur = cur->next = t;
        if (!*p) break;
        int c = (unsigned char)*p;
        if (isdigit(c) || (c == '.' && isdigit((unsigned char)p[1]))) {
            t->kind = T_NUM;
            for (p++; letter((unsigned char)*p) || *p == '.' || ((*p == '+' || *p == '-') && (p[-1] | 32) == 'e'); p++) ;
        } else if (c == '"' || c == '\'' || (c == 'L' && (p[1] == '"' || p[1] == '\''))) {
            if (c == 'L') p++;
            char quote = *p++;
            t->kind = quote == '"' ? T_STR : T_CHAR;
            while (*p && *p != quote && *p != '\n') p += *p == '\\' && p[1] != '\n' ? 2 : 1;
            if (*p == quote) p++;
            else t->kind = T_OTHER; // an error only if it is used
        } else if (letter(c)) {
            while (letter((unsigned char)*p)) p++;
            t->kind = T_NAME;
            t->name = intern(t->s, p - t->s);
        } else {
            t->kind = ispunct(c) && c != '@' && c != '$' && c != '`' && c != '\\' ? T_PUNCT : T_OTHER;
            t->op = c;
            p++;
            for (int i = 0; i < LEN(puncts); i++) {
                int n = strlen(puncts[i].s);
                if (!strncmp(t->s, puncts[i].s, n)) { t->op = puncts[i].op; p = t->s + n; break; }
            }
        }
        t->len = p - t->s;
    }
    cur->bol = 1;
    *last = cur;
    return head.next;
}
static int is(Tok *t, int op) { return t->kind == T_PUNCT && t->op == op; }
static Tok *copy_tok(Tok *t) { Tok *c = alloc(sizeof *c); *c = *t; return c; }
static Tok *end_tok(Tok *like) { Tok *t = copy_tok(like); t->kind = T_EOF; t->len = 0; t->bol = 1; t->next = NULL; return t; }
static Tok *from_text(const char *text, Tok *like) { // tokens made up along the way
    Tok *last, *t = tokenize(clean(copy_text(text, strlen(text) + 1)), like->file, &last);
    for (Tok *i = t; i; i = i->next) i->at = like->at, i->line = like->line, i->bol = i->kind == T_EOF;
    return t;
}

// ---- macros ---------------------------------------------------------------------------------
static int hidden(struct hide *h, Name *n) { for (; h; h = h->next) if (h->name == n) return 1; return 0; }
static struct hide *hide_add(struct hide *h, Name *n) {
    if (hidden(h, n)) return h;
    struct hide *e = alloc(sizeof *e);
    e->name = n;
    e->next = h;
    return e;
}
static struct hide *hide_union(struct hide *a, struct hide *b) { for (; a; a = a->next) b = hide_add(b, a->name); return b; }
static struct hide *hide_common(struct hide *a, struct hide *b) {
    struct hide *r = NULL;
    for (; a; a = a->next) if (hidden(b, a->name)) r = hide_add(r, a->name);
    return r;
}
static struct arg *find_arg(struct arg *args, Tok *t) {
    if (t->kind == T_NAME) for (; args; args = args->next) if (args->name == t->name) return args;
    return NULL;
}
static Tok *stringize(Tok *hash, Tok *arg) {
    int n = 3;
    for (Tok *t = arg; t->kind != T_EOF; t = t->next) n += t->len * 2 + 1;
    char *b = alloc(n), *d = b;
    *d++ = '"';
    for (Tok *t = arg; t->kind != T_EOF; t = t->next) {
        if (t != arg && (t->space || t->bol)) *d++ = ' ';
        for (int i = 0; i < t->len; i++) {
            if ((t->kind == T_STR || t->kind == T_CHAR) && (t->s[i] == '"' || t->s[i] == '\\')) *d++ = '\\';
            *d++ = t->s[i];
        }
    }
    *d++ = '"';
    Tok *r = copy_tok(hash);
    r->kind = T_STR;
    r->s = b;
    r->len = d - b;
    return r;
}
static Tok *paste(Tok *a, Tok *b) {
    Tok *r = from_text(format("%.*s%.*s", a->len, a->s, b->len, b->s), a);
    if (r->kind == T_EOF || r->next->kind != T_EOF) error_at(a, "## does not make one token of \"%.*s\" and \"%.*s\"", a->len, a->s, b->len, b->s);
    r->space = a->space;
    r->hide = hide_common(a->hide, b->hide);
    return r;
}
static Tok *expand_all(Tok *t);
static Tok *substitute(Tok *body, struct arg *args, int is_function, Tok *use) {
    Tok head, *cur = &head;
    head.next = NULL;
    for (Tok *t = body; t->kind != T_EOF; t = t->next) {
        struct arg *a;
        if (is_function && is(t, '#') && (a = find_arg(args, t->next))) {
            cur = cur->next = stringize(t, a->toks);
            cur->at = use->at;
            t = t->next;
            continue;
        }
        if (is(t, P_PASTE) && cur != &head && t->next->kind != T_EOF) {
            t = t->next;
            a = find_arg(args, t);
            Tok *right = a ? a->toks : t;
            if (right->kind == T_EOF) continue; // nothing to join
            if (cur->kind == T_OTHER && !cur->len) *cur = *copy_tok(right); // nothing to join it to
            else *cur = *paste(cur, right);
            if (a) for (right = right->next; right->kind != T_EOF; right = right->next) cur = cur->next = copy_tok(right);
            continue;
        }
        if ((a = find_arg(args, t))) {
            int joined = is(t->next, P_PASTE);
            if (!joined && !a->expanded) a->expanded = expand_all(a->toks);
            Tok *from = joined ? a->toks : a->expanded, *first = from;
            if (joined && from->kind == T_EOF) { // a gap that the ## behind it can fill
                cur = cur->next = copy_tok(t);
                cur->kind = T_OTHER;
                cur->len = 0;
                cur->at = use->at;
            }
            for (; from->kind != T_EOF; from = from->next) {
                cur = cur->next = copy_tok(from);
                if (from == first) cur->space = t->space;
                cur->bol = 0;
            }
            continue;
        }
        cur = cur->next = copy_tok(t);
        cur->at = use->at;
    }
    cur->next = end_tok(use);
    for (cur = &head; cur->next;) // the gaps left over
        if (cur->next->kind == T_OTHER && !cur->next->len) cur->next = cur->next->next;
        else cur = cur->next;
    return head.next;
}
static Tok *read_args(Tok *t, struct macro *m, struct arg **args, Tok *use) { // from the "("; returns the ")"
    struct arg head, *cur = &head;
    head.next = NULL;
    t = t->next;
    int n = 0, want = 0;
    for (struct arg *p = m->params; p; p = p->next) want++;
    while (!(n == 0 && !want && is(t, ')'))) {
        struct arg *param = m->params;
        for (int i = 0; i < n && param; i++) param = param->next;
        cur = cur->next = alloc(sizeof *cur);
        if (param) cur->name = param->name;
        Tok ahead, *c = &ahead;
        int depth = 0;
        for (; depth || !(is(t, ')') || (is(t, ',') && !(param && param->is_rest))); t = t->next) {
            if (t->kind == T_EOF) { error_at(use, "\"%.*s\" has no closing \")\"", use->len, use->s); return NULL; }
            depth += is(t, '(') - is(t, ')');
            c = c->next = copy_tok(t);
        }
        c->next = end_tok(t);
        cur->toks = ahead.next;
        n++;
        if (is(t, ')')) break;
        t = t->next;
    }
    if (n == want - 1) { // the part for "..." may be missing
        struct arg *p = m->params;
        while (p->next) p = p->next;
        if (p->is_rest) { cur = cur->next = alloc(sizeof *cur); cur->name = p->name; cur->toks = end_tok(t); n++; }
    }
    if (n != want) { error_at(use, "\"%.*s\" takes %d argument%s, not %d", use->len, use->s, want, want == 1 ? "" : "s", n); return NULL; }
    *args = head.next;
    return t;
}
static int expand(Tok **at) { // expands the macro at *at, if there is one
    Tok *t = *at, *body;
    struct macro *m = t->kind == T_NAME ? t->name->macro : NULL;
    if (!m || hidden(t->hide, t->name)) return 0;
    struct hide *h = t->hide;
    Tok *rest = t->next;
    if (m->builtin) {
        body = from_text(m->builtin == B_LINE ? format("%d", t->at->line) : format("\"%s\"", t->at->file), t);
    } else if (m->is_function) {
        struct arg *args = NULL;
        if (!is(rest, '(')) return 0;
        Tok *close = read_args(rest, m, &args, t);
        if (!close) { t->hide = hide_add(t->hide, t->name); return 1; }
        rest = close->next;
        h = hide_common(h, close->hide);
        body = substitute(m->body, args, 1, t);
    } else body = substitute(m->body, NULL, 0, t);
    h = hide_add(h, t->name);
    if (body->kind == T_EOF) { // what follows may have to start the line
        if (t->bol && rest->kind != T_EOF && !rest->bol) { rest = copy_tok(rest); rest->space = 1; }
        *at = rest;
        return 1;
    }
    body->bol = t->bol;
    body->space = t->space;
    Tok *last = NULL;
    for (Tok *i = body; i->kind != T_EOF; i = i->next) { i->hide = hide_union(h, i->hide); if (i != body) i->bol = 0; last = i; }
    last->next = rest;
    *at = body;
    return 1;
}
static Tok *expand_all(Tok *t) {
    Tok head, *cur = &head;
    for (;; t = t->next) { // work on a copy, as lists are changed in place
        cur = cur->next = copy_tok(t);
        if (t->kind == T_EOF) break;
    }
    t = head.next;
    cur = &head;
    while (t->kind != T_EOF) {
        if (expand(&t)) continue;
        cur = cur->next = t;
        t = t->next;
    }
    cur->next = t;
    return head.next;
}

// ---- #if ---------------------------------------------------------------------------------------
struct value { unsigned long v; int is_unsigned; };
static Tok *at; // in the expression
static struct value if_expr(int level, int live);
static struct value if_unary(int live) {
    struct value v;
    v.v = v.is_unsigned = 0;
    Tok *t = at;
    if (t->kind == T_EOF) { error_at(t, "the expression is incomplete"); return v; }
    at = t->next;
    if (is(t, '(')) { v = if_expr(0, live); if (is(at, ')')) at = at->next; else error_at(at, "expected \")\""); }
    else if (is(t, '-')) { v = if_unary(live); v.v = -v.v; }
    else if (is(t, '+')) v = if_unary(live);
    else if (is(t, '~')) { v = if_unary(live); v.v = ~v.v; }
    else if (is(t, '!')) { v = if_unary(live); v.v = !v.v; v.is_unsigned = 0; }
    else if (t->kind == T_CHAR) { const char *p = t->s + (*t->s == 'L') + 1; v.v = (long)(signed char)read_char(&p, t->s + t->len - 1, t); }
    else if (t->kind == T_NUM) {
        char *end;
        v.v = strtoul(t->s, &end, 0);
        v.is_unsigned = v.v > 0x7fffffff;
        for (; end < t->s + t->len; end++)
            if ((*end | 32) == 'u') v.is_unsigned = 1;
            else if ((*end | 32) != 'l') { error_at(t, "\"%.*s\" is not a whole number", t->len, t->s); break; }
    } else if (t->kind != T_NAME) error_at(t, "\"%.*s\" cannot be used in #if", t->len, t->s); // names that are left count as 0
    return v;
}
static struct value if_expr(int level, int live) {
    static const struct { int op, level; } ops[] = {{'?', 1}, {P_LOR, 2}, {P_LAND, 3}, {'|', 4}, {'^', 5}, {'&', 6}, {P_EQ, 7}, {P_NE, 7}, {'<', 8}, {'>', 8},
        {P_LE, 8}, {P_GE, 8}, {P_SHL, 9}, {P_SHR, 9}, {'+', 10}, {'-', 10}, {'*', 11}, {'/', 11}, {'%', 11}};
    struct value a = if_unary(live), b, c;
    for (;;) {
        int l = 0, op = at->kind == T_PUNCT ? at->op : 0;
        Tok *t = at;
        for (int i = 0; i < LEN(ops); i++) if (op && ops[i].op == op) l = ops[i].level;
        if (!l || l < level) return a;
        at = at->next;
        if (op == '?') {
            b = if_expr(0, live && a.v);
            if (is(at, ':')) at = at->next;
            else error_at(at, "expected \":\"");
            c = if_expr(1, live && !a.v);
            int u = b.is_unsigned || c.is_unsigned;
            a = a.v ? b : c;
            a.is_unsigned = u;
            continue;
        }
        b = if_expr(l + 1, live && (op == P_LAND ? a.v != 0 : op == P_LOR ? !a.v : 1));
        int u = a.is_unsigned || b.is_unsigned, truth = 0;
        long x = a.v, y = b.v;
        if ((op == '/' || op == '%') && !b.v) { if (live) error_at(t, "division by zero in #if"); b.v = y = 1; }
        switch (op) {
        case P_LOR: a.v = a.v || b.v; truth = 1; break;
        case P_LAND: a.v = a.v && b.v; truth = 1; break;
        case '|': a.v |= b.v; break;
        case '^': a.v ^= b.v; break;
        case '&': a.v &= b.v; break;
        case P_EQ: a.v = a.v == b.v; truth = 1; break;
        case P_NE: a.v = a.v != b.v; truth = 1; break;
        case '<': a.v = u ? a.v < b.v : x < y; truth = 1; break;
        case '>': a.v = u ? a.v > b.v : x > y; truth = 1; break;
        case P_LE: a.v = u ? a.v <= b.v : x <= y; truth = 1; break;
        case P_GE: a.v = u ? a.v >= b.v : x >= y; truth = 1; break;
        case P_SHL: a.v <<= b.v & 31; u = a.is_unsigned; break;
        case P_SHR: u = a.is_unsigned; a.v = u ? a.v >> (b.v & 31) : (unsigned long)(x >> (b.v & 31)); break;
        case '+': a.v += b.v; break;
        case '-': a.v -= b.v; break;
        case '*': a.v *= b.v; break;
        case '/': a.v = u ? a.v / b.v : y == -1 ? -a.v : (unsigned long)(x / y); break;
        case '%': a.v = u ? a.v % b.v : y == -1 ? 0 : (unsigned long)(x % y); break;
        }
        a.is_unsigned = truth ? 0 : u;
    }
}
static Tok *take_line(Tok **t) { // cuts the rest of the line off
    Tok head, *cur = &head;
    while (!(*t)->bol && (*t)->kind != T_EOF) cur = cur->next = *t, *t = (*t)->next;
    cur->next = end_tok(*t);
    return head.next;
}
static int if_value(Tok **t, Tok *where) {
    Tok *line = take_line(t), head, *cur = &head;
    for (; line->kind != T_EOF; line = line->next) { // "defined" comes before macros
        if (line->kind == T_NAME && !strcmp(line->name->s, "defined")) {
            int paren = is(line->next, '(');
            Tok *n = paren ? line->next->next : line->next;
            if (n->kind != T_NAME || (paren && !is(n->next, ')'))) { error_at(line, "\"defined\" needs a name"); return 0; }
            cur = cur->next = from_text(n->name->macro ? "1" : "0", line);
            line = paren ? n->next : n;
        } else cur = cur->next = line;
    }
    cur->next = line;
    at = expand_all(head.next);
    if (at->kind == T_EOF) { error_at(where, "#if without an expression"); return 0; }
    struct value v = if_expr(0, 1);
    if (at->kind != T_EOF) error_at(at, "\"%.*s\" does not belong here", at->len, at->s);
    return v.v != 0;
}

// ---- directives ------------------------------------------------------------------------------------
static const char *dirs[32];
static int ndirs, depth;
struct branch { int taken, had_else; Tok *tok; struct branch *outer; };
static struct branch *branches;
void pp_include_dir(const char *dir) { if (ndirs < LEN(dirs)) dirs[ndirs++] = dir; }

static int same_macro(struct macro *a, struct macro *b) {
    if (a->is_function != b->is_function || a->builtin) return 0;
    struct arg *p = a->params, *q = b->params;
    for (; p && q; p = p->next, q = q->next) if (p->name != q->name) return 0;
    if (p || q) return 0;
    Tok *s = a->body, *t = b->body;
    for (; s->kind != T_EOF && t->kind != T_EOF; s = s->next, t = t->next)
        if (s->len != t->len || memcmp(s->s, t->s, s->len) || (s != a->body && s->space != t->space)) return 0;
    return s->kind == t->kind;
}
static void define(Tok *t) { // the line after #define
    if (t->kind != T_NAME) { error_at(t, "#define needs a name"); return; }
    Name *n = t->name;
    Tok *where = t;
    struct macro *m = alloc(sizeof *m);
    if (!strcmp(n->s, "defined")) { error_at(t, "\"defined\" cannot be a macro"); return; }
    t = t->next;
    if (is(t, '(') && !t->space) {
        struct arg **p = &m->params;
        m->is_function = 1;
        t = t->next;
        while (!is(t, ')')) {
            if (p != &m->params) { if (!is(t, ',')) { error_at(t, "expected \",\" or \")\""); return; } t = t->next; }
            if (t->kind != T_NAME && !is(t, P_DOTS)) { error_at(t, "expected the name of a parameter"); return; }
            if (find_arg(m->params, t)) error_at(t, "there are two parameters called \"%s\"", t->name->s);
            *p = alloc(sizeof **p);
            (*p)->is_rest = is(t, P_DOTS);
            (*p)->name = is(t, P_DOTS) ? intern("__VA_ARGS__", 11) : t->name;
            p = &(*p)->next;
            t = t->next;
        }
        t = t->next;
        for (Tok *i = t; i->kind != T_EOF; i = i->next) if (is(i, '#') && !find_arg(m->params, i->next)) error_at(i, "\"#\" must stand before a parameter");
    }
    m->body = t;
    if (is(t, P_PASTE)) error_at(t, "\"##\" cannot come first");
    for (; t->kind != T_EOF; t = t->next) if (is(t, P_PASTE) && t->next->kind == T_EOF) error_at(t, "\"##\" cannot come last");
    if (n->macro && n->macro->builtin) error_at(where, "\"%s\" cannot be changed", n->s);
    else if (n->macro && !same_macro(n->macro, m)) warn_at(where, "\"%s\" is defined again, differently", n->s);
    n->macro = m;
}
static Tok *load(const char *path, Tok *rest) { // the file's tokens, followed by rest
    char *text = read_file(path, NULL);
    if (!text) return NULL;
    Tok *last, *t = tokenize(clean(text), path, &last);
    if (!rest) return t;
    if (t == last) return rest;
    Tok *p = t;
    while (p->next != last) p = p->next;
    p->next = rest;
    return t;
}
static Tok *include(Tok *line, Tok *rest, Tok *where) {
    char *name = NULL;
    int quoted = 0;
    if (line->kind != T_STR && !is(line, '<')) line = expand_all(line);
    if (line->kind == T_STR) name = copy_text(line->s + 1, line->len - 2), quoted = 1;
    else if (is(line, '<')) {
        name = "";
        for (line = line->next; line->kind != T_EOF && !is(line, '>'); line = line->next) name = format("%s%s%.*s", name, *name && line->space ? " " : "", line->len, line->s);
        if (line->kind == T_EOF) name = NULL;
    }
    if (!name) { error_at(where, "#include needs a \"file\" or a <file>"); return rest; }
    if (++depth > 5000) fail("%s: files include each other without end", where->file); // counts all of them
    Tok *t = NULL;
    const char *slash = strrchr(where->file, '/');
    if (name[0] == '/') t = load(name, rest);
    else {
        if (quoted) t = load(slash ? format("%.*s/%s", (int)(slash - where->file), where->file, name) : name, rest);
        for (int i = 0; i < ndirs && !t; i++) t = load(format("%s/%s", dirs[i], name), rest);
    }
    if (!t) { error_at(where, "there is no file \"%s\" to include", name); return rest; }
    return t;
}
static Tok *skip_branch(Tok *t) { // to the #elif, #else or #endif that belongs here
    int inner = 0;
    for (; t->kind != T_EOF; t = t->next) {
        if (!t->bol || !is(t, '#') || t->next->bol || t->next->kind != T_NAME) continue;
        const char *d = t->next->name->s;
        if (!strncmp(d, "if", 2) && (!d[2] || !strcmp(d, "ifdef") || !strcmp(d, "ifndef"))) inner++;
        else if (!inner && (!strcmp(d, "elif") || !strcmp(d, "else") || !strcmp(d, "endif"))) return t;
        else if (!strcmp(d, "endif")) inner--;
    }
    return t;
}
static Tok *directive(Tok *hash) {
    Tok *t = hash->next;
    if (t->bol) return t; // a lone #
    const char *d = t->kind == T_NAME ? t->name->s : "";
    Tok *where = t, *rest = t->next;
    if (!strcmp(d, "if") || !strcmp(d, "ifdef") || !strcmp(d, "ifndef")) {
        struct branch *b = alloc(sizeof *b);
        b->tok = where;
        b->outer = branches;
        branches = b;
        if (d[2]) {
            Tok *line = take_line(&rest);
            if (line->kind != T_NAME) error_at(where, "#%s needs a name", d);
            else b->taken = (line->name->macro != NULL) == (d[2] == 'd');
        } else b->taken = if_value(&rest, where);
        return b->taken ? rest : skip_branch(rest);
    }
    if (!strcmp(d, "elif") || !strcmp(d, "else") || !strcmp(d, "endif")) {
        struct branch *b = branches;
        if (!b) { error_at(where, "#%s without #if", d); take_line(&rest); return rest; }
        if (d[1] == 'n') { take_line(&rest); branches = b->outer; return rest; }
        if (b->had_else) error_at(where, "#%s after #else", d);
        if (d[2] == 's') {
            take_line(&rest);
            b->had_else = 1;
            if (b->taken) return skip_branch(rest);
            b->taken = 1;
            return rest;
        }
        if (b->taken) { take_line(&rest); return skip_branch(rest); }
        b->taken = if_value(&rest, where);
        return b->taken ? rest : skip_branch(rest);
    }
    Tok *line = take_line(&rest);
    if (!strcmp(d, "include")) return include(line, rest, where);
    if (!strcmp(d, "define")) define(line);
    else if (!strcmp(d, "undef")) {
        if (line->kind != T_NAME) error_at(where, "#undef needs a name");
        else if (line->name->macro && line->name->macro->builtin) error_at(line, "\"%s\" cannot be removed", line->name->s);
        else line->name->macro = NULL;
    } else if (!strcmp(d, "error") || !strcmp(d, "warning")) {
        char *s = "";
        for (; line->kind != T_EOF; line = line->next) s = format("%s%s%.*s", s, *s && line->space ? " " : "", line->len, line->s);
        if (*d == 'e') error_at(where, "%s", *s ? s : "#error");
        else warn_at(where, "%s", s);
    } else if (!strcmp(d, "line") || where->kind == T_NUM) {
        line = expand_all(*d ? line : where);
        if (line->kind != T_NUM) { error_at(where, "#line needs a number"); return rest; }
        int by = atoi(line->s) - rest->line, first = rest->line;
        const char *old = rest->file, *file = line->next->kind == T_STR ? copy_text(line->next->s + 1, line->next->len - 2) : old;
        by += rest->line - where->line - 1; // blank lines count too
        for (Tok *i = rest; i && i->file == old && i->line >= first; i = i->next) i->line += by, i->file = file;
    } else if (strcmp(d, "pragma")) error_at(where, "\"#%.*s\" is not a directive", where->len, where->s);
    return rest;
}
Tok *preprocess(const char *path) {
    Tok *t = load(path, NULL), head, *cur = &head;
    if (!t) fail("cannot read %s", path);
    branches = NULL;
    depth = 0;
    while (t->kind != T_EOF) {
        if (expand(&t)) continue;
        if (t->bol && is(t, '#') && !t->hide) { t = directive(t); continue; }
        if (t->kind == T_NAME && t->name->keyword) t->op = t->name->keyword;
        cur = cur->next = t;
        t = t->next;
    }
    cur->next = t;
    if (branches) error_at(branches->tok, "this #%s has no #endif", branches->tok->name->s);
    return head.next;
}
void pp_define(const char *text) { // "NAME" or "NAME=VALUE"
    static Tok none;
    const char *eq = strchr(text, '=');
    none.file = "command line";
    none.text = none.s = "";
    none.at = &none;
    define(from_text(eq ? format("%.*s %s", (int)(eq - text), text, eq + 1) : format("%s 1", text), &none));
}
void pp_reset(void) { // for the next file
    for (int i = 0; i < LEN(names); i++) for (Name *n = names[i]; n; n = n->link) n->macro = NULL, n->sym = n->tag = NULL;
    pp_init();
}
void pp_undef(const char *name) { intern(name, strlen(name))->macro = NULL; }
void pp_init(void) {
    static const char *const keywords[] = {"auto", "break", "case", "char", "const", "continue", "default", "do", "double", "else", "enum", "extern",
        "float", "for", "goto", "if", "int", "long", "register", "return", "short", "signed", "sizeof", "static", "struct", "switch", "typedef", "union",
        "unsigned", "void", "volatile", "while"};
    static const char *const builtins[] = {"__LINE__", "__FILE__"};
    time_t now = time(NULL);
    char b[40], *s = ctime(&now);
    for (int i = 0; i < LEN(keywords); i++) intern(keywords[i], strlen(keywords[i]))->keyword = K_AUTO + i;
    for (int i = 0; i < LEN(builtins); i++) {
        Name *n = intern(builtins[i], strlen(builtins[i]));
        n->macro = alloc(sizeof *n->macro);
        n->macro->builtin = B_LINE + i;
    }
    pp_define("__STDC__");
    pp_define("__i386__");
    pp_define("__sub1inear__");
    sprintf(b, "__DATE__=\"%.6s %.4s\"", s + 4, s + 20);
    pp_define(b);
    sprintf(b, "__TIME__=\"%.8s\"", s + 11);
    pp_define(b);
}
void print_tokens(Tok *t, FILE *f) { // for -E
    int line = 1;
    const char *file = NULL;
    for (; t->kind != T_EOF; t = t->next) {
        Tok *w = t->at;
        if (w->file != file || w->line < line || w->line > line + 8) fprintf(f, "%s#line %d \"%s\"\n", file ? "\n" : "", w->line, w->file), line = w->line, file = w->file;
        else if (w->line > line) while (line < w->line) fputc('\n', f), line++;
        else if (t->space || t->kind != T_PUNCT || t->at != t) fputc(' ', f);
        fprintf(f, "%.*s", t->len, t->s);
    }
    fputc('\n', f);
}

// ---- characters in literals ---------------------------------------------------------------------------
int read_char(const char **p, const char *end, Tok *t) {
    const char *s = *p;
    int c = (unsigned char)*s++, v = 0;
    if (c == '\\' && s < end) {
        const char *from = "abfnrtv", *k;
        c = (unsigned char)*s++;
        if (c >= '0' && c <= '7') {
            v = c - '0';
            for (int i = 0; i < 2 && s < end && *s >= '0' && *s <= '7'; i++) v = v * 8 + *s++ - '0';
            c = v;
        } else if (c == 'x') {
            if (!(s < end && isxdigit((unsigned char)*s))) error_at(t, "\\x needs hexadecimal digits");
            for (; s < end && isxdigit((unsigned char)*s); s++) v = v * 16 + (isdigit((unsigned char)*s) ? *s - '0' : (*s | 32) - 'a' + 10);
            c = v;
        } else if ((k = strchr(from, c))) c = "\a\b\f\n\r\t\v"[k - from];
        else if (!strchr("'\"?\\", c)) warn_at(t, "\"\\%c\" means nothing special", c);
    }
    *p = s;
    return c;
}
