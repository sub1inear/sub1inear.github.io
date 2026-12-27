// Declarations and statements.
#include "cc.h"
#include <setjmp.h>

Tok *tok;
Sym *globals;
int file_number;
static Sym **last_global = &globals, *locals, **last_local;
static int scope, nlabels;
static Sym *current; // the function being read
static int outermost; // about to read its body
static int break_label, continue_label;
static struct switch_ { Node *node; Type *type; struct switch_ *outer; } *switches;
static struct goto_label { Name *name; int label, defined; Tok *tok; struct goto_label *next; } *goto_labels;

// ---- scopes ---------------------------------------------------------------------------------
static struct undo { Name *name; Sym *old; int tag, scope; struct undo *next; } *undos;
static void bind(Name *n, Sym *s, int tag) { // s is what n means from here to the end of the scope
    struct undo *u = alloc(sizeof *u);
    Sym **at = tag ? &n->tag : &n->sym;
    u->name = n;
    u->tag = tag;
    u->scope = scope;
    u->old = s->outer = *at;
    u->next = undos;
    undos = u;
    s->scope = scope;
    *at = s;
}
static void leave(int to) { // forgets what was declared further in
    for (; undos && undos->scope > to; undos = undos->next) *(undos->tag ? &undos->name->tag : &undos->name->sym) = undos->old;
    scope = to;
}
static Sym *new_sym(int kind, Name *name, Type *type, Tok *t) {
    Sym *s = alloc(sizeof *s);
    s->kind = kind;
    s->name = name;
    s->type = type;
    s->tok = t;
    s->reg = -1;
    return s;
}
static Sym *new_global(Name *name, Type *type, Tok *t) {
    Sym *s = new_sym(S_GLOBAL, name, type, t);
    *last_global = s;
    last_global = &s->next;
    return s;
}
static Sym *add_local(Name *name, Type *type, Tok *t) {
    Sym *s = new_sym(S_LOCAL, name, type, t);
    *last_local = s;
    last_local = &s->next;
    return s;
}
Sym *new_local(Type *t) { return add_local(NULL, qualified(t, 0), NULL); }
Sym *new_static(Type *t, int section) { // an object without a name
    Sym *s = new_global(NULL, t, NULL);
    s->is_static = s->defined = 1;
    s->section = section;
    s->pos = place(section, size_of(t), align_of(t));
    return s;
}
int new_label(void) { return nlabels++; }

// ---- errors -----------------------------------------------------------------------------------
static jmp_buf recover;
void syntax(const char *fmt, ...) { // gives up on the statement or declaration
    char b[400];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(b, sizeof b, fmt, ap);
    va_end(ap);
    // A missing ";" or ")" is best shown where it should have been.
    error_at(tok, "%s", b);
    longjmp(recover, 1);
}
static int is(int op) { return tok->op == op && (tok->kind == T_PUNCT || tok->kind == T_NAME); }
static void skip(void) { // to where it probably goes on
    for (int depth = 0; tok->kind != T_EOF; tok = tok->next) {
        if (is(';') && !depth) { tok = tok->next; return; }
        if (is('}') && !depth && scope) return; // the end of the block we are in
        if (is('}') && (!depth || !--depth)) { tok = tok->next; return; }
        if (is('{')) depth++;
    }
}
static Node *guarded(Node *(*f)(void)) {
    jmp_buf outer;
    Node *volatile r = NULL;
    volatile int level = scope;
    memcpy(outer, recover, sizeof outer);
    if (!setjmp(recover)) r = f();
    else { leave(level); skip(); }
    memcpy(recover, outer, sizeof outer);
    return r;
}

// ---- types --------------------------------------------------------------------------------------
int lookup_type(Tok *t) {
    if (t->kind != T_NAME) return 0;
    switch (t->op) {
    case K_CHAR: case K_CONST: case K_DOUBLE: case K_ENUM: case K_FLOAT: case K_INT: case K_LONG: case K_SHORT: case K_SIGNED: case K_STRUCT:
    case K_UNION: case K_UNSIGNED: case K_VOID: case K_VOLATILE: return 1;
    case 0: return t->name->sym && t->name->sym->kind == S_TYPEDEF;
    }
    return 0;
}
static int is_inline(Tok *t) { return !strict && t->kind == T_NAME && !t->op && !strcmp(t->name->s, "inline"); }
int starts_type(void) {
    return lookup_type(tok) || (tok->kind == T_NAME && (tok->op == K_AUTO || tok->op == K_EXTERN || tok->op == K_REGISTER || tok->op == K_STATIC || tok->op == K_TYPEDEF)) || is_inline(tok);
}
static Type *declarator(Type *t, Name **name, Tok **where);
static Type *specifiers(int *storage);
static int inside_record(Sym *tag, int want) { return tag && tag->scope == scope && tag->value == want; }
static Type *record(int is_union) {
    Tok *t = tok;
    Name *name = NULL;
    if (tok->kind == T_NAME && !tok->op) name = tok->name, tok = tok->next;
    else if (!is('{')) syntax("expected a name or \"{\"");
    Sym *s = name ? name->tag : NULL;
    int kind = is_union ? K_UNION : K_STRUCT;
    if (s && s->scope == scope && s->value != kind) error_at(t, "\"%s\" is another kind of type", name->s), s = NULL;
    if (!s || ((is('{') || is(';')) && !inside_record(s, kind))) {
        s = new_sym(S_TYPEDEF, name, alloc(sizeof *s->type), t);
        s->value = kind;
        s->type->kind = RECORD;
        s->type->rec = alloc(sizeof *s->type->rec);
        s->type->rec->tag = name;
        s->type->rec->is_union = is_union;
        if (name) bind(name, s, 1);
    }
    if (!accept('{')) return s->type;
    struct record *r = s->type->rec;
    struct member **last = &r->members;
    int bits = 0, align = 1, size = 0; // bits: the next free one
    if (r->complete) { error_at(t, "\"%s\" is defined twice", name->s); r = alloc(sizeof *r); r->tag = name; s->type = alloc(sizeof *s->type); s->type->kind = RECORD; s->type->rec = r; last = &r->members; }
    while (!accept('}')) {
        int storage;
        if (!starts_type()) syntax("expected a member or \"}\"");
        Type *base = specifiers(&storage);
        if (storage) error_at(tok, "a member cannot have a storage class");
        do {
            struct member *m = alloc(sizeof *m);
            Tok *where = tok;
            m->type = is(':') ? base : declarator(base, &m->name, &where);
            if (!m->name && !is(':')) { if (is(';') && base->kind == RECORD && !strict) error_at(where, "this member has no name"); else syntax("expected the name of a member"); }
            for (struct member *o = r->members; o && m->name; o = o->next) if (o->name == m->name) error_at(where, "there are two members called \"%s\"", m->name->s);
            if (!is_complete(m->type)) { error_at(where, "\"%s\" is incomplete here", type_name(m->type)); m->type = t_int; }
            int a = align_of(m->type), n = size_of(m->type), unit = n * 8;
            if (accept(':')) {
                int w = constant("the width");
                if (!is_int(m->type)) { error_at(where, "a bit-field must be a whole number"); w = 1; }
                else if (w < 0 || w > unit || (!w && m->name)) { error_at(where, "a width of %d does not work", w); w = 1; }
                if (is_union) bits = 0;
                if (!w) { bits = (bits + unit - 1) / unit * unit; continue; }
                if (bits / unit != (bits + w - 1) / unit) bits = (bits + unit - 1) / unit * unit;
                m->off = bits / unit * n;
                m->pos = bits % unit;
                m->width = w;
                bits += w;
                size = MAX(size, (bits + 7) / 8);
                if (!m->name) continue;
            } else {
                m->off = is_union ? 0 : ((bits + 7) / 8 + a - 1) / a * a;
                bits = (m->off + n) * 8;
                size = MAX(size, m->off + n);
            }
            align = MAX(align, a);
            *last = m;
            last = &m->next;
        } while (accept(','));
        if (!accept(';')) syntax("expected \";\"");
    }
    if (!r->members) error_at(t, "there is nothing in it");
    r->align = align;
    r->size = (size + align - 1) / align * align;
    r->complete = 1;
    return s->type;
}
static Type *enumeration(void) {
    Tok *t = tok;
    Name *name = NULL;
    int v = 0;
    if (tok->kind == T_NAME && !tok->op) name = tok->name, tok = tok->next;
    else if (!is('{')) syntax("expected a name or \"{\"");
    if (!is('{')) {
        if (!name->tag || name->tag->value != K_ENUM) error_at(t, "there is no enum \"%s\"", name->s);
        return t_int;
    }
    if (name) {
        if (name->tag && name->tag->scope == scope) error_at(t, "\"%s\" is defined twice", name->s);
        Sym *s = new_sym(S_TYPEDEF, name, t_int, t);
        s->value = K_ENUM;
        bind(name, s, 1);
    }
    accept('{');
    do {
        if (is('}')) break;
        if (tok->kind != T_NAME || tok->op) syntax("expected a name");
        Tok *where = tok;
        tok = tok->next;
        if (accept('=')) v = constant("its value");
        if (where->name->sym && where->name->sym->scope == scope) error_at(where, "\"%s\" already means something here", where->name->s);
        Sym *s = new_sym(S_CONST, where->name, t_int, where);
        s->value = v++;
        bind(where->name, s, 0);
    } while (accept(','));
    if (!accept('}')) syntax("expected \",\" or \"}\"");
    return t_int;
}
static Type *specifiers(int *storage) {
    int cv = 0, longs = 0, shorts = 0, sign = 0, word = 0;
    Type *type = NULL;
    Tok *first = tok;
    *storage = 0;
    for (;; tok = tok->next) {
        int k = tok->kind == T_NAME ? tok->op : -1;
        if (k == K_CONST) cv |= CONST;
        else if (k == K_VOLATILE) cv |= VOLATILE;
        else if (k == K_LONG) longs++;
        else if (k == K_SHORT) shorts++;
        else if (k == K_SIGNED || k == K_UNSIGNED) { if (sign) error_at(tok, "signed or unsigned, once"); sign = k; }
        else if (k == K_AUTO || k == K_REGISTER || k == K_STATIC || k == K_EXTERN || k == K_TYPEDEF) {
            if (*storage) error_at(tok, "only one storage class fits");
            *storage = k;
        } else if (k == K_VOID || k == K_CHAR || k == K_INT || k == K_FLOAT || k == K_DOUBLE) {
            if (word || type) error_at(tok, "two types at once");
            word = k;
        } else if (k == K_STRUCT || k == K_UNION || k == K_ENUM) {
            if (word || type) error_at(tok, "two types at once");
            tok = tok->next;
            type = k == K_ENUM ? enumeration() : record(k == K_UNION);
            Tok *back = alloc(sizeof *back); // so that the loop's step ends up here
            back->next = tok;
            tok = back;
        } else if (is_inline(tok)) continue;
        else if (k == 0 && lookup_type(tok) && !type && !word && !longs && !shorts && !sign) type = tok->name->sym->type;
        else break;
    }
    if (longs > 1) error_at(first, "there is no \"long long\" in ANSI C");
    if (type) {
        if (longs || shorts || sign) error_at(first, "this combination of types does not exist");
    } else {
        int k = INT;
        if (!word && !longs && !shorts && !sign && !no_warnings) warn_at(first, "no type given; taken as int");
        if (word == K_VOID) k = VOID;
        if (word == K_CHAR) k = sign == K_SIGNED ? SCHAR : sign ? UCHAR : CHAR;
        if (word == K_FLOAT) k = FLOAT;
        if (word == K_DOUBLE) k = longs ? LDOUBLE : DOUBLE;
        if (shorts) k = SHORT;
        if (longs && word != K_DOUBLE) k = LONG;
        if (sign == K_UNSIGNED && k >= SHORT && k <= LONG) k++;
        if ((shorts && longs) || shorts > 1 || ((shorts || (longs && word != K_DOUBLE)) && word && word != K_INT) ||
            (sign && (word == K_VOID || word == K_FLOAT || word == K_DOUBLE))) error_at(first, "this combination of types does not exist");
        type = basic(k);
    }
    return cv ? qualified(type, type->cv | cv) : type;
}
static Type *parameters(Type *ret) { // behind the "("
    Type *f = function(ret);
    struct param **last = &f->params;
    if (accept(')')) { f->old = 1; return f; }
    if (is(K_VOID) && tok->next->kind == T_PUNCT && tok->next->op == ')') { tok = tok->next->next; return f; }
    int outer = scope;
    if (tok->kind == T_NAME && !tok->op && !lookup_type(tok)) { // only names, whose types follow
        f->old = 1;
        do {
            if (tok->kind != T_NAME || tok->op) syntax("expected the name of a parameter");
            struct param *p = *last = alloc(sizeof *p);
            last = &p->next;
            p->name = tok->name;
            p->tok = tok;
            p->type = t_int;
            tok = tok->next;
        } while (accept(','));
        if (!accept(')')) syntax("expected \",\" or \")\"");
        return f;
    }
    scope++;
    do {
        int storage;
        if (accept(P_DOTS)) { f->dots = 1; break; }
        if (!starts_type()) syntax("expected the type of a parameter");
        struct param *p = *last = alloc(sizeof *p);
        last = &p->next;
        p->tok = tok;
        Type *t = specifiers(&storage);
        if (storage && storage != K_REGISTER) error_at(p->tok, "a parameter cannot have this storage class");
        t = declarator(t, &p->name, &p->tok);
        p->type = t->kind == ARRAY ? pointer_to(t->base) : t->kind == FUNC ? pointer_to(t) : t;
        if (p->type->kind == VOID) error_at(p->tok, "a parameter cannot be void"), p->type = t_int;
    } while (accept(','));
    if (!accept(')')) syntax("expected \",\" or \")\"");
    leave(outer);
    return f;
}
static Type *suffixes(Type *t) { // [] and () behind a declarator
    if (accept('[')) {
        Tok *at = tok;
        int n = is(']') ? -1 : constant("the size of an array");
        if (!accept(']')) syntax("expected \"]\"");
        if (n == 0 || n < -1) error_at(at, "an array cannot have %d elements", n), n = 1;
        t = suffixes(t);
        if (t->kind == FUNC) error_at(at, "an array cannot hold functions"), t = t_int;
        else if (t->kind == ARRAY && t->n < 0) error_at(at, "only the first size may be left out"), t = array_of(t->base, 1);
        else if (t->kind == VOID) error_at(at, "an array cannot hold nothing"), t = t_int;
        return array_of(t, n);
    }
    if (accept('(')) {
        Tok *at = tok;
        Type *f = parameters(t), *ret = suffixes(t);
        if (ret->kind == FUNC || ret->kind == ARRAY) error_at(at, "a function cannot return %s", ret->kind == FUNC ? "a function" : "an array"), ret = t_int;
        f->base = ret;
        return f;
    }
    return t;
}
static Type *declarator(Type *t, Name **name, Tok **where) { // *name stays as it is if there is none
    while (accept('*')) {
        int cv = 0;
        for (;;) if (accept(K_CONST)) cv |= CONST; else if (accept(K_VOLATILE)) cv |= VOLATILE; else break;
        t = pointer_to(t);
        if (cv) t = qualified(t, cv);
    }
    if (is('(') && !lookup_type(tok->next) && !(tok->next->kind == T_PUNCT && tok->next->op == ')')) {
        Type *hole = alloc(sizeof *hole); // filled in when we know what is behind the parentheses
        hole->kind = VOID;
        tok = tok->next;
        Type *outer = declarator(hole, name, where);
        if (!accept(')')) syntax("expected \")\"");
        t = suffixes(t);
        if (outer == hole) return t;
        if (outer->kind == ARRAY && outer->base == hole && t->kind == FUNC) error_at(tok, "an array cannot hold functions"), t = t_int;
        *hole = *t;
        return outer;
    }
    if (tok->kind == T_NAME && !tok->op) { *name = tok->name; *where = tok; tok = tok->next; }
    return suffixes(t);
}
Type *type_in_parentheses(void) {
    int storage;
    Name *name = NULL;
    Tok *where = tok = tok->next;
    Type *t = specifiers(&storage);
    t = declarator(t, &name, &where);
    if (name || storage) error_at(where, "only a type belongs here");
    if (!accept(')')) syntax("expected \")\"");
    return t;
}

// ---- initial values --------------------------------------------------------------------------------
struct init { int off, n; Type *type; struct member *bits; Node *value; char *bytes; Tok *tok; struct init *next; };
static struct init *inits, **last_init;
static Node *held; // an expression that has been read, but whose place is not known yet
static struct init *add_init(int off, Type *t, Tok *at) {
    struct init *i = *last_init = alloc(sizeof *i);
    last_init = &i->next;
    i->off = off;
    i->type = qualified(t, 0);
    i->tok = at;
    return i;
}
static int more(int braced, int room) { // is there another element?
    if (!room) {
        if (braced && accept(',') && !is('}')) syntax("too many initial values");
        return 0;
    }
    if (!is(',')) return 0;
    if (tok->next->kind == T_PUNCT && tok->next->op == '}') { if (braced) tok = tok->next; return 0; }
    tok = tok->next;
    return 1;
}
static int initialize(Type *t, int off, struct member *bits) { // returns the number of elements of an array
    Tok *at = tok;
    if (t->kind == ARRAY) {
        int size = size_of(t->base), n = 0, wrapped = is('{') && tok->next->kind == T_STR && is_int(t->base);
        if (!held && is_int(t->base) && (tok->kind == T_STR || wrapped) && (*(wrapped ? tok->next : tok)->s == 'L' ? size == 4 : size == 1)) {
            Type *e;
            if (wrapped) tok = tok->next;
            char *b = read_string(&n, &e);
            if (t->n >= 0 && n > t->n) { if (n > t->n + 1) error_at(at, "the text is too long for %d elements", t->n); n = t->n; }
            struct init *i = add_init(off, t, at);
            i->bytes = b;
            i->n = n * size;
            if (wrapped) { accept(','); if (!accept('}')) syntax("expected \"}\""); }
            return n;
        }
        int braced = !held && accept('{');
        if (!braced && t->n < 0) syntax("expected \"{\"");
        do {
            if (t->n >= 0 && n >= t->n) syntax("too many initial values");
            initialize(t->base, off + n++ * size, NULL);
        } while (more(braced, t->n < 0 || n < t->n));
        if (braced && !accept('}')) syntax("expected \",\" or \"}\"");
        return n;
    }
    if (t->kind == RECORD) {
        if (!t->rec->complete) syntax("\"%s\" is incomplete", type_name(t));
        int braced = !held && accept('{');
        if (!braced) {
            if (!held && tok->kind != T_STR) held = decay(assignment());
            if (held && held->type->kind == RECORD && held->type->rec == t->rec) { add_init(off, t, at)->value = held; held = NULL; return 0; }
        }
        struct member *m = t->rec->members;
        do {
            initialize(m->type, off + m->off, m->width ? m : NULL);
            m = t->rec->is_union ? NULL : m->next;
        } while (more(braced, m != NULL));
        if (braced && !accept('}')) syntax("expected \",\" or \"}\"");
        return 0;
    }
    int braced = !held && accept('{');
    Node *n = held ? held : assignment();
    held = NULL;
    struct init *i = add_init(off, t, at);
    i->value = convert(n, i->type, at, "this initial value");
    i->bits = bits;
    if (braced) { accept(','); if (!accept('}')) syntax("expected \"}\""); }
    return 0;
}
static struct init *read_inits(Type **t) {
    inits = NULL;
    last_init = &inits;
    held = NULL;
    int n = initialize(*t, 0, NULL);
    if ((*t)->kind == ARRAY && (*t)->n < 0) *t = array_of((*t)->base, n);
    return inits;
}
static int is_fixed(struct init *i) { // known before the program runs
    Sym *s;
    int off;
    return i->bytes || i->value->op == N_FNUM || (i->value->type->kind != RECORD && constant_address(i->value, &s, &off));
}
static void store(Sym *s, struct init *list) { // into a static object
    for (struct init *i = list; i; i = i->next) {
        int pos = s->pos + i->off, size = size_of(i->type), v = 0;
        Sym *to = NULL;
        if (!is_fixed(i)) { error_at(i->tok, "this is not known before the program runs"); continue; }
        unsigned char *p = sections[s->section].p + pos;
        if (i->bytes) memcpy(p, i->bytes, i->n);
        else if (i->value->op == N_FNUM) {
            float f = i->value->fval;
            if (size == 4) memcpy(p, &f, 4);
            else memcpy(p, &i->value->fval, 8);
        } else {
            constant_address(i->value, &to, &v);
            if (i->bits) {
                unsigned mask = i->bits->width == 32 ? ~0u : (1u << i->bits->width) - 1, old = 0;
                memcpy(&old, p, size);
                v = (old & ~(mask << i->bits->pos)) | ((unsigned)v & mask) << i->bits->pos;
            }
            memcpy(p, &v, size);
            if (to) add_reloc(s->section, pos, to, 0);
        }
    }
}
static Node *append(Node *list, Node *n) { // onto the end of a list; returns the new end
    list->next = n;
    while (list->next) list = list->next;
    return list;
}
static Node *statement_of(Node *e) { Node *n = new_node(N_EXPR, NULL, e, NULL); n->tok = e->tok; return n; }
static Node *initialize_local(Sym *s, Tok *t) {
    Type *type = qualified(s->type, 0);
    if (type->kind != ARRAY && !(type->kind == RECORD && is('{'))) {
        int braced = accept('{');
        Node *e = assign(var(s, t), convert(assignment(), type, t, "this initial value"), t);
        if (braced) { accept(','); if (!accept('}')) syntax("expected \"}\""); }
        return statement_of(e);
    }
    struct init *list = read_inits(&s->type);
    int count = 0, fixed = 1;
    type = qualified(s->type, 0);
    for (struct init *i = list; i; i = i->next) count += i->bytes ? 9 : 1, fixed &= is_fixed(i);
    if (fixed && count > 8) { // copied from a picture of it
        Sym *image = new_static(type, SEC_RODATA);
        store(image, list);
        Node *n = new_node(N_ASSIGN, type, var(s, t), var(image, t));
        return statement_of(n);
    }
    Node head, *last = &head;
    head.next = new_node(N_ZERO, type, NULL, NULL);
    head.next->sym = s;
    s->used = 1;
    last = head.next;
    for (struct init *i = list; i; i = i->next) {
        struct member m;
        Node *value = i->value;
        memset(&m, 0, sizeof m);
        if (i->bits) m = *i->bits;
        m.type = i->type;
        m.off = i->off;
        if (i->bytes) {
            Sym *image = new_static(i->type, SEC_RODATA);
            memcpy(sections[SEC_RODATA].p + image->pos, i->bytes, i->n);
            value = var(image, t);
        }
        Node *whole = var(s, t);
        if (whole->type->cv) { Node *plain = alloc(sizeof *plain); *plain = *whole; plain->type = type; whole = plain; }
        last = append(last, statement_of(assign(member(whole, &m, t), value, t)));
    }
    return head.next;
}

// ---- declarations -------------------------------------------------------------------------------------
Sym *declare_implicit(Name *n, Tok *t) {
    static const char *const known[][2] = {{"printf", "stdio"}, {"puts", "stdio"}, {"putchar", "stdio"}, {"getchar", "stdio"}, {"fopen", "stdio"},
        {"fgets", "stdio"}, {"scanf", "stdio"}, {"sprintf", "stdio"}, {"fprintf", "stdio"}, {"NULL", "stddef"}, {"malloc", "stdlib"}, {"free", "stdlib"},
        {"exit", "stdlib"}, {"atoi", "stdlib"}, {"rand", "stdlib"}, {"qsort", "stdlib"}, {"strlen", "string"}, {"strcmp", "string"}, {"strcpy", "string"},
        {"memcpy", "string"}, {"memset", "string"}, {"sqrt", "math"}, {"sin", "math"}, {"cos", "math"}, {"pow", "math"}, {"floor", "math"},
        {"isdigit", "ctype"}, {"isalpha", "ctype"}, {"toupper", "ctype"}, {"time", "time"}, {"stdout", "stdio"}, {"stderr", "stdio"}, {"stdin", "stdio"}};
    char *hint = "";
    int is_call = tok->kind == T_PUNCT && tok->op == '(';
    for (int i = 0; i < LEN(known); i++) if (!strcmp(known[i][0], n->s)) hint = format("; add #include <%s.h>", known[i][1]);
    Sym *s = NULL;
    for (s = globals; s && (s->name != n || s->inner); s = s->next) ;
    if (is_call) warn_at(t, "\"%s\" has not been declared%s", n->s, hint);
    else error_at(t, "\"%s\" has not been declared%s", n->s, hint);
    if (!s || s->type->kind != FUNC) {
        Type *type = is_call ? function(t_int) : t_int;
        type->old = is_call;
        s = is_call ? new_global(n, type, t) : new_sym(S_LOCAL, n, type, t);
    }
    int here = scope; // known to the rest of the file, so that it is mentioned once
    if (!n->sym) scope = 0, bind(n, s, 0), scope = here;
    return s;
}
Sym *declare_helper(const char *name) {
    Name *n = intern(name, strlen(name));
    Sym *s = globals;
    while (s && s->name != n) s = s->next;
    if (!s) s = new_global(n, function(t_int), NULL);
    s->used = 1;
    return s;
}
static Sym *file_scope(Name *n) {
    Sym *s = n->sym;
    while (s && (s->scope || s->kind == S_ALIAS)) s = s->outer;
    if (!s) for (s = globals; s && (s->name != n || s->inner); s = s->next) ; // declared inside a function that has ended
    return s;
}
static Sym *declare_global(Name *name, Type *type, int storage, Tok *t) {
    Sym *s = file_scope(name);
    if (s && s->kind != S_GLOBAL) { error_at(t, "\"%s\" already means something else", name->s); s = NULL; }
    if (s) {
        if (!compatible(s->type, type)) error_at(t, "\"%s\" was \"%s\" and is now \"%s\"", name->s, type_name(s->type), type_name(type));
        else s->type = composite(s->type, type);
        if (storage == K_STATIC && !s->is_static && s->tok) error_at(t, "\"%s\" was not static before", name->s);
    } else {
        s = new_global(name, type, t);
        s->is_static = storage == K_STATIC;
    }
    if (name->sym == s) return s;
    if (name->sym && name->sym->scope == scope && scope) error_at(t, "\"%s\" already means something here", name->s);
    if (scope) { // seen through a stand-in, as it may be known further out too
        Sym *seen = alloc(sizeof *seen);
        seen->kind = S_ALIAS;
        seen->name = name;
        seen->type = type;
        seen->value_of = s;
        bind(name, seen, 0);
    } else bind(name, s, 0);
    return s;
}
static void define_global(Sym *s, Tok *t) { // behind the "="
    if (s->defined) error_at(t, "\"%s\" is defined twice", s->name ? s->name->s : "");
    struct init *list = read_inits(&s->type);
    if (!is_complete(s->type)) { error_at(t, "\"%s\" is incomplete", type_name(s->type)); return; }
    Type *e = s->type;
    while (e->kind == ARRAY) e = e->base;
    s->defined = 1;
    s->section = e->cv == CONST ? SEC_RODATA : SEC_DATA;
    s->pos = place(s->section, size_of(s->type), align_of(s->type));
    store(s, list);
}
static Node *compound(void);
static void function_body(Sym *f, Type *type, Tok *t) {
    int storage;
    if (f->defined) error_at(t, "\"%s\" is defined twice", f->name->s);
    if (type->base->kind != VOID && !is_complete(type->base)) error_at(t, "\"%s\" is incomplete", type_name(type->base));
    f->defined = f->used = 1;
    current = f;
    locals = NULL;
    last_local = &locals;
    goto_labels = NULL;
    nlabels = 0;
    loop_weight = 1;
    break_label = continue_label = -1;
    switches = NULL;
    scope = 1;
    while (!is('{')) { // the types of old-style parameters
        if (!type->old || !starts_type()) syntax("expected \"{\"");
        Type *base = specifiers(&storage);
        do {
            Name *name = NULL;
            Tok *at = tok;
            Type *p = declarator(base, &name, &at);
            struct param *q = type->params;
            while (q && q->name != name) q = q->next;
            if (!name || !q) error_at(at, "this is not a parameter");
            else q->type = p->kind == ARRAY ? pointer_to(p->base) : p->kind == FUNC ? pointer_to(p) : p;
        } while (accept(','));
        if (!accept(';')) syntax("expected \";\"");
    }
    int off = type->base->kind == RECORD ? 12 : 8;
    Node head, *last = &head;
    head.next = NULL;
    for (struct param *p = type->params; p; p = p->next) {
        if (!p->name) { error_at(p->tok, "this parameter needs a name"); continue; }
        if (!is_complete(p->type)) { error_at(p->tok, "\"%s\" is incomplete", type_name(p->type)); continue; }
        if (p->name->sym && p->name->sym->scope == scope) error_at(p->tok, "there are two parameters called \"%s\"", p->name->s);
        int wide = type->old && p->type->kind == FLOAT; // arrives as a double
        Sym *s = add_local(p->name, wide ? t_double : p->type, p->tok);
        s->is_param = 1;
        s->off = off;
        off += (size_of(s->type) + 3) & ~3;
        if (wide) {
            Sym *in = s;
            s = add_local(p->name, p->type, p->tok);
            last = append(last, statement_of(assign(var(s, p->tok), cast(var(in, p->tok), t_float), p->tok)));
        }
        bind(p->name, s, 0);
    }
    outermost = 1;
    Node *body = guarded(compound);
    append(last, body);
    leave(0);
    for (struct goto_label *l = goto_labels; l; l = l->next) if (!l->defined) error_at(l->tok, "there is no label \"%s\"", l->name->s);
    if (!nerrors) gen_function(f, head.next, locals, nlabels);
    current = NULL;
}
static Node *declaration(void) { // of anything, anywhere; returns the statements for initial values
    int storage;
    Node head, *last = &head;
    Tok *first = tok;
    head.next = NULL;
    Type *base = specifiers(&storage);
    if (accept(';')) { if (base->kind != RECORD && !(first->kind == T_NAME && first->op == K_ENUM)) warn_at(first, "this declares nothing"); return NULL; }
    for (int count = 0; ; count++) {
        Name *name = NULL;
        Tok *t = tok;
        Type *type = declarator(base, &name, &t);
        if (!name) syntax("expected a name");
        if (storage == K_TYPEDEF) {
            if (name->sym && name->sym->scope == scope) { if (name->sym->kind != S_TYPEDEF || !compatible(name->sym->type, type)) error_at(t, "\"%s\" already means something here", name->s); }
            else bind(name, new_sym(S_TYPEDEF, name, type, t), 0);
        } else if (type->kind == FUNC) {
            Sym *s = declare_global(name, type, storage, t);
            if (!count && !scope && !is(',') && !is(';')) { function_body(s, type, t); return NULL; }
        } else if (!scope || storage == K_EXTERN) {
            if (type->kind == VOID) { error_at(t, "\"%s\" cannot be void", name->s); type = t_int; }
            Sym *s = declare_global(name, type, storage, t);
            if (accept('=')) define_global(s, t);
            else if (storage != K_EXTERN) s->value = 1; // defined, unless there is a better definition
        } else {
            if (name->sym && name->sym->scope == scope) error_at(t, "\"%s\" already means something here", name->s);
            if (storage == K_STATIC) {
                Sym *s = new_global(name, type, t);
                s->is_static = s->inner = 1;
                bind(name, s, 0);
                if (accept('=')) define_global(s, t);
                else s->value = 1;
                if (!is_complete(s->type)) error_at(t, "\"%s\" has no known size", name->s);
            } else {
                Sym *s = add_local(name, type, t);
                bind(name, s, 0);
                if (accept('=')) last = append(last, initialize_local(s, t));
                if (!is_complete(s->type)) { error_at(t, "\"%s\" is \"%s\", which has no known size", name->s, type_name(s->type)); s->type = t_int; }
            }
        }
        if (!accept(',')) break;
    }
    if (!accept(';')) syntax("expected \"=\", \",\" or \";\"");
    return head.next;
}

// ---- statements ------------------------------------------------------------------------------------------
static Node *statement(void);
static Node *label_node(int op, int label) { Node *n = new_node(op, NULL, NULL, NULL); n->val = label; return n; }
static Node *goto_node(Name *name, Tok *t, int define) {
    struct goto_label *l = goto_labels;
    while (l && l->name != name) l = l->next;
    if (!l) {
        l = alloc(sizeof *l);
        l->name = name;
        l->label = new_label();
        l->tok = t;
        l->next = goto_labels;
        goto_labels = l;
    }
    if (define && l->defined) error_at(t, "there are two labels \"%s\"", name->s);
    l->defined |= define;
    return label_node(define ? N_LABEL : N_GOTO, l->label);
}
static Node *body_of(int *done) { // of a loop; done: gets the label behind it
    int b = break_label, c = continue_label, w = loop_weight;
    *done = break_label = new_label();
    continue_label = new_label();
    if (loop_weight < 4096) loop_weight *= 8;
    Node *n = new_node(N_LOOP, NULL, NULL, NULL);
    n->label = continue_label;
    n->c = statement();
    break_label = b;
    continue_label = c;
    loop_weight = w;
    return n;
}
static Node *block_of(Node *list) { return new_node(N_BLOCK, NULL, list, NULL); }
static Node *weighty(Node *(*f)(void)) { // the parts of a loop that run every time
    int w = loop_weight;
    if (loop_weight < 4096) loop_weight *= 8;
    Node *n = f();
    loop_weight = w;
    return n;
}
static Node *in_parentheses(Node *(*f)(void)) {
    if (!accept('(')) syntax("expected \"(\"");
    Node *n = f();
    if (!accept(')')) syntax("expected \")\"");
    return n;
}
static Node *condition_in_parentheses(void) { return in_parentheses(condition); }
static Node *statement(void) {
    Tok *t = tok;
    Node *n, *m;
    int done;
    if (accept('{')) { tok = t; return compound(); }
    if (accept(';')) return block_of(NULL);
    if (tok->kind == T_NAME && !tok->op && tok->next->kind == T_PUNCT && tok->next->op == ':') {
        tok = tok->next->next;
        n = goto_node(t->name, t, 1);
        n->next = statement();
        return block_of(n);
    }
    switch (tok->kind == T_NAME ? tok->op : 0) {
    case K_IF:
        tok = tok->next;
        n = new_node(N_IF, NULL, NULL, NULL);
        n->c = in_parentheses(condition);
        n->a = statement();
        if (accept(K_ELSE)) n->b = statement();
        return n;
    case K_WHILE:
        tok = tok->next;
        m = weighty(condition_in_parentheses);
        n = body_of(&done);
        n->a = m;
        n->next = label_node(N_LABEL, done);
        return block_of(n);
    case K_DO:
        tok = tok->next;
        n = body_of(&done);
        n->val = 1; // the body comes first
        if (!accept(K_WHILE)) syntax("expected \"while\"");
        n->a = weighty(condition_in_parentheses);
        if (!accept(';')) syntax("expected \";\"");
        n->next = label_node(N_LABEL, done);
        return block_of(n);
    case K_FOR: {
        int outer = scope;
        Node *step = NULL, *test = NULL, head, *last = &head;
        head.next = NULL;
        tok = tok->next;
        if (!accept('(')) syntax("expected \"(\"");
        if (starts_type() && !strict) { scope++; last = append(last, declaration()); }
        else if (!accept(';')) { last = append(last, statement_of(expression())); if (!accept(';')) syntax("expected \";\""); }
        if (!is(';')) test = weighty(condition);
        if (!accept(';')) syntax("expected \";\"");
        if (!is(')')) step = weighty(expression);
        if (!accept(')')) syntax("expected \")\"");
        n = body_of(&done);
        n->a = test;
        n->b = step;
        n->next = label_node(N_LABEL, done);
        append(last, n);
        leave(outer);
        return block_of(head.next);
    }
    case K_SWITCH: {
        struct switch_ s;
        int b = break_label;
        tok = tok->next;
        n = new_node(N_SWITCH, NULL, in_parentheses(expression), NULL);
        n->a = decay(n->a);
        if (!is_int(n->a->type)) { error_at(t, "switch needs a whole number"); n->a = number(0, t_int); }
        s.type = promoted(qualified(n->a->type, 0));
        n->a = cast(n->a, s.type);
        s.node = n;
        s.outer = switches;
        switches = &s;
        n->label = break_label = new_label();
        n->label2 = -1;
        n->b = statement();
        switches = s.outer;
        break_label = b;
        return n;
    }
    case K_CASE: case K_DEFAULT: {
        tok = tok->next;
        int is_case = t->op == K_CASE, label = new_label(), v = is_case ? constant("a case") : 0;
        if (!accept(':')) syntax("expected \":\"");
        if (!switches) error_at(t, "\"%s\" outside of a switch", t->name->s);
        else if (is_case) {
            struct cases *c = alloc(sizeof *c), **p = &switches->node->cases;
            c->value = v;
            c->label = label;
            for (; *p && (*p)->value < v; p = &(*p)->next) ; // kept in order
            if (*p && (*p)->value == v) error_at(t, "there is another case %d", v);
            c->next = *p;
            *p = c;
        } else if (switches->node->label2 >= 0) error_at(t, "there is another default");
        else switches->node->label2 = label;
        n = label_node(N_LABEL, label);
        if (!is('}')) n->next = statement();
        else if (strict) error_at(tok, "a statement must follow");
        return block_of(n);
    }
    case K_BREAK: case K_CONTINUE: {
        int to = t->op == K_BREAK ? break_label : continue_label;
        tok = tok->next;
        if (to < 0) error_at(t, "there is nothing to %s here", t->name->s);
        if (!accept(';')) syntax("expected \";\"");
        return label_node(N_GOTO, MAX(to, 0));
    }
    case K_GOTO:
        tok = tok->next;
        if (tok->kind != T_NAME || tok->op) syntax("expected a label");
        n = goto_node(tok->name, tok, 0);
        tok = tok->next;
        if (!accept(';')) syntax("expected \";\"");
        return n;
    case K_RETURN: {
        Type *type = current->type->base;
        tok = tok->next;
        n = new_node(N_RETURN, NULL, NULL, NULL);
        if (!is(';')) {
            Tok *at = tok;
            Node *e = expression();
            if (type->kind != VOID) n->a = convert(e, qualified(type, 0), at, "return");
            else if (e->type->kind != VOID) error_at(at, "\"%s\" returns nothing", current->name->s);
            else n->a = e;
        } else if (type->kind != VOID) warn_at(t, "\"%s\" should return a value", current->name->s);
        if (!accept(';')) syntax("expected \";\"");
        return n;
    }
    case K_ELSE: syntax("this else belongs to no if");
    }
    n = statement_of(expression());
    if (!accept(';')) syntax(tok->kind == T_NAME || tok->bol ? "expected \";\" before this" : "expected \";\"");
    return n;
}
static Node *block_item(void) { return starts_type() && !(tok->next->kind == T_PUNCT && tok->next->op == ':') ? declaration() : statement(); }
static Node *compound(void) {
    int outer = scope;
    Node head, *last = &head;
    Tok *open = tok;
    head.next = NULL;
    if (!outermost) scope++; // a function's parameters and its outermost variables share a scope
    outermost = 0;
    if (!accept('{')) syntax("expected \"{\"");
    while (!is('}')) {
        if (tok->kind == T_EOF) { error_at(open, "this \"{\" is never closed"); longjmp(recover, 1); }
        last = append(last, guarded(block_item));
    }
    leave(outer);
    tok = tok->next;
    return block_of(head.next);
}
void parse(Tok *t) {
    tok = t;
    scope = 0;
    file_number++;
    globals = NULL;
    last_global = &globals;
    undos = NULL;
    while (tok->kind != T_EOF) {
        if (is(';')) { if (strict) warn_at(tok, "a lone \";\""); tok = tok->next; continue; }
        guarded(declaration);
    }
    for (Sym *s = globals; s; s = s->next)
        if (s->value && !s->defined && s->type->kind != FUNC) { // defined after all
            if (s->type->kind == ARRAY && s->type->n < 0) s->type = array_of(s->type->base, 1);
            if (!is_complete(s->type)) { error_at(s->tok, "\"%s\" is incomplete", type_name(s->type)); continue; }
            s->defined = 1;
            s->section = SEC_BSS;
            s->pos = place(SEC_BSS, size_of(s->type), align_of(s->type));
        }
}
