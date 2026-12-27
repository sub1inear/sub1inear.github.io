// Expressions, to trees. Constants are worked out here.
#include "cc.h"
#include <errno.h>

int loop_weight = 1;

// ---- building trees -----------------------------------------------------------------------
Node *new_node(int op, Type *type, Node *a, Node *b) {
    Node *n = alloc(sizeof *n);
    n->op = op;
    n->type = type;
    n->a = a;
    n->b = b;
    n->tok = a ? a->tok : NULL;
    return n;
}
Node *number(int v, Type *type) { Node *n = new_node(N_NUM, type, NULL, NULL); n->val = v; return n; }
static Node *real(double v, Type *type) { Node *n = new_node(N_FNUM, type, NULL, NULL); n->fval = type->kind == FLOAT ? (float)v : v; return n; }
Node *var(Sym *s, Tok *t) {
    Node *n = new_node(N_VAR, s->type, NULL, NULL);
    n->sym = s;
    n->tok = t;
    s->used = 1;
    s->weight += loop_weight;
    return n;
}
static int fits(int v, int kind) { // v as a value of that type
    switch (kind) {
    case CHAR: case SCHAR: return (signed char)v;
    case UCHAR: return (unsigned char)v;
    case SHORT: return (short)v;
    case USHORT: return (unsigned short)v;
    }
    return v;
}
Node *cast(Node *n, Type *t) {
    Type *f = n->type;
    if (t->cv) t = qualified(t, 0);
    if (f->kind == t->kind && (t->kind != PTR || n->op != N_NUM) && t->kind != RECORD && !f->cv) {
        if (t->kind != PTR) return n;
        if (f->base == t->base) return n;
    }
    Node *r = NULL;
    if (n->op == N_NUM && (is_int(t) || t->kind == PTR)) r = number(fits(n->val, t->kind), t);
    else if (n->op == N_NUM && is_float(t)) r = real(is_unsigned(f) ? (double)(unsigned)n->val : (double)n->val, t);
    else if (n->op == N_FNUM && is_float(t)) r = real(n->fval, t);
    else if (n->op == N_FNUM && is_int(t) && n->fval > -2147483649.0 && n->fval < 4294967296.0)
        r = number(fits(n->fval < 0 ? (int)n->fval : (int)(unsigned)n->fval, t->kind), t);
    if (!r) r = new_node(N_CAST, t, n, NULL);
    r->tok = n->tok;
    return r;
}
static int divide(int a, int b, int u, int rest) {
    if (u) return rest ? (unsigned)a % (unsigned)b : (unsigned)a / (unsigned)b;
    if (b == -1) return rest ? 0 : (int)-(unsigned)a;
    return rest ? a % b : a / b;
}
static Node *fold(Node *n, Tok *t) { // n: an operator whose operands have their final types
    Node *a = n->a, *b = n->b, *r = NULL;
    int ia = a->op == N_NUM, ib = b && b->op == N_NUM, u = is_unsigned(a->type);
    n->tok = t;
    if (ia && (ib || !b)) {
        int x = a->val, y = b ? b->val : 0, v = 0;
        switch (n->op) {
        case N_ADD: v = (unsigned)x + y; break;
        case N_SUB: v = (unsigned)x - y; break;
        case N_MUL: v = (unsigned)x * y; break;
        case N_DIV: case N_MOD:
            if (!y) { warn_at(t, "division by zero"); return n; }
            v = divide(x, y, u, n->op == N_MOD);
            break;
        case N_SHL: v = (unsigned)x << (y & 31); break;
        case N_SHR: v = u ? (int)((unsigned)x >> (y & 31)) : x >> (y & 31); break;
        case N_AND: v = x & y; break;
        case N_OR: v = x | y; break;
        case N_XOR: v = x ^ y; break;
        case N_EQ: v = x == y; break;
        case N_NE: v = x != y; break;
        case N_LT: v = u ? (unsigned)x < (unsigned)y : x < y; break;
        case N_LE: v = u ? (unsigned)x <= (unsigned)y : x <= y; break;
        case N_NEG: v = -(unsigned)x; break;
        case N_COM: v = ~x; break;
        case N_NOT: v = !x; break;
        default: return n;
        }
        r = number(v, n->type);
    } else if (a->op == N_FNUM && (!b || b->op == N_FNUM)) {
        double x = a->fval, y = b ? b->fval : 0;
        switch (n->op) {
        case N_ADD: r = real(x + y, n->type); break;
        case N_SUB: r = real(x - y, n->type); break;
        case N_MUL: r = real(x * y, n->type); break;
        case N_DIV: if (y == 0) return n; r = real(x / y, n->type); break;
        case N_NEG: r = real(-x, n->type); break;
        case N_EQ: r = number(x == y, n->type); break;
        case N_NE: r = number(x != y, n->type); break;
        case N_LT: r = number(x < y, n->type); break;
        case N_LE: r = number(x <= y, n->type); break;
        case N_NOT: r = number(x == 0, n->type); break;
        default: return n;
        }
    } else if (b && !is_float(a->type) && !is_float(b->type)) {
        if (ia && (n->op == N_ADD || n->op == N_MUL || n->op == N_AND || n->op == N_OR || n->op == N_XOR)) { // constants go right
            n->a = b;
            n->b = a;
            a = n->a;
            b = n->b;
            ib = 1;
        }
        if (!ib) return n;
        if (n->op == N_SUB) n->op = N_ADD, b = n->b = number(-(unsigned)b->val, b->type);
        if (n->op == N_ADD && a->op == N_ADD && a->b->op == N_NUM) b = n->b = number((unsigned)b->val + a->b->val, b->type), a = n->a = a->a;
        if (n->op == N_MUL && a->op == N_MUL && a->b->op == N_NUM) b = n->b = number((unsigned)b->val * a->b->val, b->type), a = n->a = a->a;
        int v = b->val;
        if ((v == 0 && (n->op == N_ADD || n->op == N_OR || n->op == N_XOR || n->op == N_SHL || n->op == N_SHR)) ||
            (v == 1 && (n->op == N_MUL || n->op == N_DIV)) || (v == -1 && n->op == N_AND)) {
            r = new_node(N_CAST, n->type, a, NULL); // the same value, but nothing to assign to
        } else if ((n->op == N_DIV || n->op == N_MOD) && !v) warn_at(t, "division by zero");
    }
    if (!r) return n;
    r->tok = t;
    return r;
}
static Node *op_node(int op, Type *type, Node *a, Node *b, Tok *t) { return fold(new_node(op, type, a, b), t); }
Node *deref(Node *p, Tok *t) {
    Node *n;
    if (p->op == N_ADDR && p->a->type->kind == p->type->base->kind && size_of(p->a->type) == size_of(p->type->base) && p->a->type->cv == p->type->base->cv) return p->a;
    n = new_node(N_DEREF, p->type->base, p, NULL);
    n->tok = t;
    return n;
}
Node *address(Node *n, Tok *t) {
    Node *r;
    if (n->op == N_DEREF) { r = n->a->type->base == n->type ? new_node(N_CAST, n->a->type, n->a, NULL) : cast(n->a, pointer_to(n->type)); r->tok = t; return r; }
    if (n->op == N_VAR) n->sym->addressed = 1;
    r = new_node(N_ADDR, pointer_to(n->type), n, NULL);
    r->tok = t;
    return r;
}
Node *decay(Node *n) { // arrays and functions turn into pointers, and small bit-fields into int
    Node *p;
    if (n->width && n->width < 32) return cast(n, t_int);
    if (n->type->kind == FUNC) return address(n, n->tok);
    if (n->type->kind != ARRAY) return n;
    p = address(n, n->tok);
    return cast(p, pointer_to(n->type->base));
}
Node *member(Node *s, struct member *m, Tok *t) {
    Node *p = cast(address(s, t), pointer_to(t_char)), *n;
    Type *type = m->type;
    if (s->type->cv) type = qualified(type, type->cv | s->type->cv);
    p = cast(op_node(N_ADD, p->type, p, number(m->off, t_int), t), pointer_to(type));
    n = new_node(N_DEREF, type, p, NULL);
    n->tok = t;
    n->pos = m->pos;
    n->width = m->width;
    return n;
}
static int is_lvalue(Node *n) { return (n->op == N_VAR || n->op == N_DEREF) && n->type->kind != FUNC; }
static int is_null(Node *n) { return n->op == N_NUM && !n->val && (is_int(n->type) || (n->type->kind == PTR && n->type->base->kind == VOID)); }

// ---- conversions -----------------------------------------------------------------------------
Node *convert(Node *n, Type *t, Tok *at, const char *what) { // as if by assignment
    n = decay(n);
    Type *f = n->type;
    if (t->kind == RECORD || f->kind == RECORD || t->kind == VOID || f->kind == VOID) {
        if (t->kind == RECORD && f->kind == RECORD && t->rec == f->rec) return n;
        error_at(at, "%s needs a value of type \"%s\", not \"%s\"", what, type_name(qualified(t, 0)), type_name(qualified(f, 0)));
        return t->kind == RECORD || t->kind == VOID ? n : number(0, t);
    }
    if (t->kind == PTR && f->kind == PTR) {
        Type *x = t->base, *y = f->base;
        if (!is_null(n) && x->kind != VOID && y->kind != VOID && !compatible(qualified(x, 0), qualified(y, 0)) &&
            !(is_int(x) && is_int(y) && size_of(x) == 1 && size_of(y) == 1)) // char and unsigned char: too common to mention
            warn_at(at, "%s turns \"%s\" into \"%s\"", what, type_name(f), type_name(qualified(t, 0)));
        else if (y->cv & ~x->cv) warn_at(at, "%s loses \"%s\"", what, y->cv & ~x->cv & CONST ? "const" : "volatile");
    } else if (t->kind == PTR ? !is_null(n) : f->kind == PTR) {
        if (is_float(t) || is_float(f)) { error_at(at, "%s cannot turn \"%s\" into \"%s\"", what, type_name(f), type_name(t)); return number(0, t); }
        warn_at(at, "%s turns \"%s\" into \"%s\" without a cast", what, type_name(f), type_name(qualified(t, 0)));
    }
    return cast(n, t);
}
static int check_assignable(Node *a, Tok *t) {
    if (!is_lvalue(a) || a->type->kind == ARRAY) { error_at(t, "the left side cannot be assigned to"); return 0; }
    if (a->type->cv & CONST) { error_at(t, a->op == N_VAR ? "\"%s\" is const" : "this is const", a->op == N_VAR ? a->sym->name->s : ""); return 0; }
    if (!is_complete(a->type)) { error_at(t, "\"%s\" is incomplete", type_name(a->type)); return 0; }
    return 1;
}
Node *assign(Node *a, Node *b, Tok *t) {
    Node *n = new_node(N_ASSIGN, qualified(a->type, 0), a, b);
    n->tok = t;
    return n;
}
static int wrong(int op, Node *a, Node *b, Tok *t) {
    static const char *const names[] = {"+", "-", "*", "/", "%", "<<", ">>", "&", "|", "^", "==", "!=", "<", "<=", "&&", "||", "!", "-", "~"};
    if (b) error_at(t, "\"%s\" cannot be used on \"%s\" and \"%s\"", t->kind == T_PUNCT ? format("%.*s", t->len, t->s) : names[op - N_ADD], type_name(a->type), type_name(b->type));
    else error_at(t, "\"%s\" cannot be used on \"%s\"", names[op - N_ADD], type_name(a->type));
    return 0;
}
static Node *scaled(Node *i, Type *p, int sign, Tok *t) { // an index, in bytes
    Type *b = p->base;
    if (!is_complete(b) && b->kind != VOID && b->kind != FUNC) error_at(t, "\"%s\" has no known size", type_name(b));
    i = cast(i, is_unsigned(promoted(i->type)) ? t_uint : t_int);
    return op_node(N_MUL, i->type, i, number(sign * size_of(b), i->type), t);
}
Node *binary(int op, Node *a, Node *b, Tok *t) {
    a = decay(a);
    b = decay(b);
    Type *x = a->type, *y = b->type, *type;
    int numbers = is_arith(x) && is_arith(y), ints = is_int(x) && is_int(y);
    switch (op) {
    case N_ADD:
        if (is_int(x) && y->kind == PTR) { Node *s = a; a = b; b = s; x = a->type; y = b->type; }
        // fall through
    case N_SUB:
        if (x->kind == PTR && is_int(y)) return op_node(N_ADD, qualified(x, 0), a, scaled(b, x, op == N_ADD ? 1 : -1, t), t);
        if (op == N_SUB && x->kind == PTR && y->kind == PTR) {
            if (!compatible(qualified(x->base, 0), qualified(y->base, 0))) return wrong(op, a, b, t), number(0, t_int);
            Node *d = op_node(N_SUB, t_int, cast(a, t_int), cast(b, t_int), t);
            return op_node(N_DIV, t_int, d, number(MAX(size_of(x->base), 1), t_int), t);
        }
        // fall through
    case N_MUL: case N_DIV:
        if (!numbers) return wrong(op, a, b, t), number(0, t_int);
        break;
    case N_MOD: case N_AND: case N_OR: case N_XOR: case N_SHL: case N_SHR:
        if (!ints) return wrong(op, a, b, t), number(0, t_int);
        if (op == N_SHL || op == N_SHR) {
            type = promoted(qualified(x, 0));
            if (b->op == N_NUM && (unsigned)b->val > 31) warn_at(t, "shifting by %d is undefined", b->val);
            return op_node(op, type, cast(a, type), cast(b, t_int), t);
        }
        break;
    case N_EQ: case N_NE: case N_LT: case N_LE:
        if (x->kind == PTR || y->kind == PTR) {
            int equality = op == N_EQ || op == N_NE;
            if (x->kind == PTR && y->kind == PTR) {
                int any = x->base->kind == VOID || y->base->kind == VOID || is_null(a) || is_null(b);
                if (!any && !compatible(qualified(x->base, 0), qualified(y->base, 0))) warn_at(t, "comparing \"%s\" with \"%s\"", type_name(x), type_name(y));
            } else if (!is_scalar(x) || !is_scalar(y) || is_float(x) || is_float(y)) return wrong(op, a, b, t), number(0, t_int);
            else if (!(equality && (is_null(a) || is_null(b)))) warn_at(t, "comparing a pointer with a number");
            return op_node(op, t_int, cast(a, t_uint), cast(b, t_uint), t);
        }
        if (!numbers) return wrong(op, a, b, t), number(0, t_int);
        type = arithmetic(x, y);
        return op_node(op, t_int, cast(a, type), cast(b, type), t);
    case N_LAND: case N_LOR:
        if (!is_scalar(x) || !is_scalar(y)) return wrong(op, a, b, t), number(0, t_int);
        if (a->op == N_NUM) {
            if (!a->val == (op == N_LAND)) return number(op == N_LOR, t_int);
            return op_node(N_NE, t_int, b, is_float(y) ? real(0, y) : number(0, y), t);
        }
        a = new_node(op, t_int, a, b);
        a->tok = t;
        return a;
    }
    type = arithmetic(x, y);
    return op_node(op, type, cast(a, type), cast(b, type), t);
}
static int steady(Node *p) { // working it out twice costs little and changes nothing
    while (p->op == N_CAST || (p->op == N_ADD && p->b->op == N_NUM)) p = p->a;
    return p->op == N_NUM || (p->op == N_ADDR && p->a->op == N_VAR) || (p->op == N_VAR && !(p->type->cv & VOLATILE));
}
static Node *comma(Node *a, Node *b) { Node *n = new_node(N_COMMA, b->type, a, b); n->tok = b->tok; return n; }
static Node *pin(Node **a, Tok *t) { // makes *a safe to use twice; returns what to do first, or NULL
    if ((*a)->op != N_DEREF || steady((*a)->a)) return NULL;
    Sym *s = new_local((*a)->a->type);
    Node *first = assign(var(s, t), (*a)->a, t), *copy = alloc(sizeof *copy);
    *copy = **a;
    copy->a = var(s, t);
    *a = copy;
    return first;
}
static Node *assign_op(int op, Node *a, Node *b, Tok *t) {
    if (!check_assignable(a, t)) return a;
    b = decay(b);
    Type *x = qualified(a->type, 0);
    if (!a->width && (is_int(x) || x->kind == PTR) && is_int(b->type) && (op == N_ADD || op == N_SUB || op == N_AND || op == N_OR || op == N_XOR)) {
        if (x->kind == PTR) {
            if (op != N_ADD && op != N_SUB) return wrong(op, a, b, t), a;
            b = scaled(b, x, op == N_ADD ? 1 : -1, t);
            op = N_ADD;
        }
        Node *n = new_node(N_ASSIGNOP, x, a, cast(b, is_unsigned(promoted(b->type)) ? t_uint : t_int));
        n->val = op;
        n->tok = t;
        return n;
    }
    Node *first = pin(&a, t), *n = assign(a, convert(binary(op, a, b, t), x, t, "this assignment"), t);
    return first ? comma(first, n) : n;
}
static Node *post_step(Node *a, int by, Tok *t) {
    if (!check_assignable(a, t)) return a;
    Type *x = qualified(a->type, 0);
    if (!is_scalar(x)) { error_at(t, "only numbers and pointers can be counted up or down"); return a; }
    if (!a->width && !is_float(x)) {
        Node *n = new_node(N_POSTINC, x, a, NULL);
        n->val = x->kind == PTR ? scaled(number(by, t_int), x, 1, t)->val : by;
        n->tok = t;
        return n;
    }
    Node *first = pin(&a, t);
    Sym *old = new_local(x);
    Node *n = comma(assign(var(old, t), a, t), comma(assign(a, convert(binary(N_ADD, var(old, t), number(by, t_int), t), x, t, "this"), t), cast(var(old, t), x)));
    return first ? comma(first, n) : n;
}

// ---- literals -------------------------------------------------------------------------------------
static Node *read_number(Tok *t) {
    const char *end = t->s + t->len, *s = t->s;
    char *stop;
    int hex = s[0] == '0' && (s[1] | 32) == 'x', real_ = 0;
    for (const char *p = s; p < end; p++) real_ |= *p == '.' || (!hex && (*p | 32) == 'e');
    char *copy = copy_text(s, t->len);
    errno = 0;
    if (real_) {
        double v = strtod(copy, &stop);
        int k = (*stop | 32) == 'f' ? FLOAT : (*stop | 32) == 'l' ? LDOUBLE : DOUBLE;
        if (k != DOUBLE) stop++;
        if (*stop) error_at(t, "\"%s\" is not a number", copy);
        else if (errno && v != 0) warn_at(t, "%s is too large", copy);
        return real(v, basic(k));
    }
    unsigned long v = strtoul(copy, &stop, 0);
    int u = 0, l = 0;
    if (errno) error_at(t, "%s does not fit into 32 bits", copy);
    for (; *stop; stop++)
        if ((*stop | 32) == 'u' && !u) u = 1;
        else if ((*stop | 32) == 'l' && l < 2) l++;
        else { error_at(t, "\"%s\" is not a number", copy); break; }
    if (l == 2) error_at(t, "there is no \"long long\" in ANSI C");
    if (v > 0x7fffffff && !u) { u = 1; if (*s != '0') l = 1; }
    return number(v, basic(l ? u ? ULONG : LONG : u ? UINT : INT));
}
static Node *read_char_constant(Tok *t) {
    const char *p = t->s + 1, *end = t->s + t->len - 1;
    int v = 0, n = 0, wide = *t->s == 'L';
    if (wide) p++;
    for (; p < end; n++) { int c = read_char(&p, end, t); v = n ? v << 8 | (c & 255) : wide ? c : (signed char)c; }
    if (!n) error_at(t, "there is nothing between the quotes");
    if (n > 1) warn_at(t, "more than one character between the quotes");
    return number(v, t_int);
}
char *read_string(int *n, Type **element) { // literals next to each other are one
    int wide = 0, room = 1, k = 0;
    for (Tok *t = tok; t->kind == T_STR; t = t->next) wide |= *t->s == 'L', room += t->len;
    char *b = alloc(room * (wide ? 4 : 1));
    for (; tok->kind == T_STR; tok = tok->next) {
        const char *p = tok->s + 1 + (*tok->s == 'L'), *end = tok->s + tok->len - 1;
        while (p < end) {
            int c = read_char(&p, end, tok);
            if (wide) ((int *)(void *)b)[k++] = c;
            else b[k++] = c;
        }
    }
    *n = k + 1;
    *element = wide ? t_wchar : t_char;
    return b;
}
static Node *string(void) {
    Tok *t = tok;
    Type *e;
    int n;
    char *b = read_string(&n, &e);
    Sym *s = new_static(array_of(e, n), SEC_RODATA);
    memcpy(sections[SEC_RODATA].p + s->pos, b, n * size_of(e));
    return var(s, t);
}

// ---- parsing ----------------------------------------------------------------------------------------
int accept(int op) {
    if (tok->op != op || (tok->kind != T_PUNCT && tok->kind != T_NAME)) return 0;
    tok = tok->next;
    return 1;
}
void expect(int op) {
    if (!accept(op)) syntax("expected \"%c\"", op);
}
static Node *unary(void);
static Node *cast_expr(void);
static Node *call(Node *f, Tok *t) {
    Type *ft = f->type->kind == PTR ? f->type->base : f->type;
    if (ft->kind != FUNC) { error_at(t, "this is not a function"); ft = function(t_int); ft->old = 1; }
    Node *n = new_node(N_CALL, qualified(ft->base, 0), decay(f), NULL), *last = NULL;
    struct param *p = ft->old ? NULL : ft->params;
    int count = 0;
    n->tok = t;
    if (!accept(')'))
        do {
            Tok *at = tok;
            Node *a = decay(assignment());
            count++;
            if (p) a = convert(a, p->type, at, format("argument %d", count)), p = p->next;
            else {
                if (!ft->old && !ft->dots) { error_at(at, "too many arguments"); while (tok->kind != T_EOF && !(tok->op == ')' && tok->kind == T_PUNCT)) tok = tok->next; break; }
                if (a->type->kind == VOID) error_at(at, "argument %d has no value", count), a = number(0, t_int);
                a = a->type->kind == FLOAT ? cast(a, t_double) : is_int(a->type) ? cast(a, promoted(qualified(a->type, 0))) : a;
            }
            if (a->type->kind == RECORD && !is_complete(a->type)) error_at(at, "argument %d is incomplete", count);
            // The list goes from the last argument to the first, the order they are pushed in.
            Node *item = new_node(N_EXPR, a->type, a, NULL);
            item->next = last;
            last = item;
        } while (accept(','));
    if (count && !accept(')')) syntax("expected \",\" or \")\"");
    if (p) error_at(t, "%s needs more arguments", f->op == N_VAR ? format("\"%s\"", f->sym->name->s) : "the function");
    if (ft->base->kind != VOID && !is_complete(ft->base)) error_at(t, "the function returns an incomplete type");
    n->b = last;
    return n;
}
static Node *primary(void) {
    Tok *t = tok;
    Node *n;
    tok = tok->next;
    switch (t->kind) {
    case T_NUM: n = read_number(t); break;
    case T_CHAR: n = read_char_constant(t); break;
    case T_STR: tok = t; return string();
    case T_NAME:
        if (!t->name->keyword) {
            Sym *s = t->name->sym;
            if (!s) s = declare_implicit(t->name, t);
            if (s->kind == S_ALIAS) s = s->value_of;
            if (s->kind == S_TYPEDEF) { tok = t; syntax("\"%s\" is a type, and a value belongs here", t->name->s); }
            if (s->kind != S_CONST) return var(s, t);
            n = number(s->value, t_int);
            break;
        }
        // fall through
    default:
        if (t->kind == T_PUNCT && t->op == '(') { n = expression(); expect(')'); return n; }
        tok = t;
        if (t->kind == T_EOF) syntax("the file ends in the middle of something");
        syntax("\"%.*s\" was not expected here", t->len, t->s);
        return NULL;
    }
    n->tok = t;
    return n;
}
static Node *postfix(void) {
    Node *n = primary();
    for (;;) {
        Tok *t = tok;
        if (accept('[')) {
            n = binary(N_ADD, n, expression(), t);
            expect(']');
            if (n->type->kind != PTR) { error_at(t, "this is neither an array nor a pointer"); n = number(0, pointer_to(t_int)); }
            n = deref(n, t);
        } else if (accept('(')) n = call(n, t);
        else if (accept('.') || accept(P_ARROW)) {
            if (t->op == P_ARROW) {
                n = decay(n);
                if (n->type->kind != PTR) error_at(t, "\"->\" needs a pointer, not \"%s\"", type_name(n->type));
                else n = deref(n, t);
            }
            Tok *name = tok;
            if (tok->kind != T_NAME) syntax("expected the name of a member");
            tok = tok->next;
            if (n->type->kind != RECORD) {
                error_at(t, n->type->kind == PTR && n->type->base->kind == RECORD ? "this is a pointer: use \"->\"" : "\"%s\" has no members", type_name(n->type));
                n = number(0, t_int);
                continue;
            }
            struct member *m = find_member(n->type, name->name);
            if (!m) { error_at(name, n->type->rec->complete ? "\"%s\" has no member \"%s\"" : "\"%s\" is incomplete", type_name(qualified(n->type, 0)), name->name->s); n = number(0, t_int); }
            else n = member(n, m, name);
        } else if (accept(P_INC)) n = post_step(n, 1, t);
        else if (accept(P_DEC)) n = post_step(n, -1, t);
        else return n;
    }
}
static Node *truth(Node *n, Tok *t) { // checks that n can be a condition
    n = decay(n);
    if (!is_scalar(n->type)) { error_at(t, "\"%s\" is neither true nor false", type_name(n->type)); return number(0, t_int); }
    return n;
}
static Node *unary(void) {
    Tok *t = tok;
    Node *n;
    if (accept(P_INC) || accept(P_DEC)) return assign_op(t->op == P_INC ? N_ADD : N_SUB, unary(), number(1, t_int), t);
    if (accept(K_SIZEOF)) {
        Type *type;
        if (tok->kind == T_PUNCT && tok->op == '(' && lookup_type(tok->next)) type = type_in_parentheses();
        else { n = unary(); type = n->type; if (n->width) error_at(t, "a bit-field has no size"); }
        if (!is_complete(type)) error_at(t, "\"%s\" has no known size", type_name(type));
        n = number(size_of(type), t_uint);
        n->tok = t;
        return n;
    }
    if (accept('&')) {
        n = cast_expr();
        if (n->type->kind != FUNC && !is_lvalue(n)) { error_at(t, "\"&\" needs something that is in memory"); return n; }
        if (n->width) error_at(t, "a bit-field has no address");
        return address(n, t);
    }
    if (accept('*')) {
        n = decay(cast_expr());
        if (n->type->kind != PTR) { error_at(t, "\"*\" needs a pointer, not \"%s\"", type_name(n->type)); return n; }
        return deref(n, t);
    }
    if (accept('!')) {
        n = truth(cast_expr(), t);
        return op_node(N_NOT, t_int, n, NULL, t);
    }
    if (accept('-') || accept('+') || accept('~')) {
        n = decay(cast_expr());
        if (t->op == '~' ? !is_int(n->type) : !is_arith(n->type)) return wrong(t->op == '~' ? N_COM : N_NEG, n, NULL, t), n;
        Type *type = promoted(qualified(n->type, 0));
        n = cast(n, type);
        if (t->op == '+') { n = n->op == N_NUM || n->op == N_FNUM ? n : new_node(N_CAST, type, n, NULL); return n; }
        return op_node(t->op == '~' ? N_COM : N_NEG, type, n, NULL, t);
    }
    return postfix();
}
static Node *cast_expr(void) {
    Tok *t = tok;
    if (!(tok->kind == T_PUNCT && tok->op == '(' && lookup_type(tok->next))) return unary();
    Type *type = type_in_parentheses();
    Node *n = decay(cast_expr());
    if (type->kind == VOID) return new_node(N_CAST, t_void, n, NULL);
    if (!is_scalar(type) || !is_scalar(n->type) || (is_float(type) && n->type->kind == PTR) || (type->kind == PTR && is_float(n->type))) {
        error_at(t, "\"%s\" cannot be turned into \"%s\"", type_name(n->type), type_name(type));
        return n;
    }
    Node *r = cast(n, type);
    if (r == n && is_lvalue(n)) r = new_node(N_CAST, qualified(type, 0), n, NULL); // a value, not a place
    return r;
}
static Node *binary_expr(int level) {
    static const struct { int op, level, node; } ops[] = {{P_LOR, 1, N_LOR}, {P_LAND, 2, N_LAND}, {'|', 3, N_OR}, {'^', 4, N_XOR}, {'&', 5, N_AND},
        {P_EQ, 6, N_EQ}, {P_NE, 6, N_NE}, {'<', 7, N_LT}, {'>', 7, N_LT}, {P_LE, 7, N_LE}, {P_GE, 7, N_LE}, {P_SHL, 8, N_SHL}, {P_SHR, 8, N_SHR},
        {'+', 9, N_ADD}, {'-', 9, N_SUB}, {'*', 10, N_MUL}, {'/', 10, N_DIV}, {'%', 10, N_MOD}};
    Node *a = cast_expr();
    for (;;) {
        int i = 0;
        Tok *t = tok;
        if (tok->kind != T_PUNCT) return a;
        while (i < LEN(ops) && ops[i].op != tok->op) i++;
        if (i == LEN(ops) || ops[i].level < level) return a;
        tok = tok->next;
        Node *b = binary_expr(ops[i].level + 1);
        a = t->op == '>' || t->op == P_GE ? binary(ops[i].node, b, a, t) : binary(ops[i].node, a, b, t);
    }
}
static Node *conditional(void) {
    Node *c = binary_expr(1);
    Tok *t = tok;
    if (!accept('?')) return c;
    c = truth(c, t);
    Node *a = decay(expression());
    expect(':');
    Node *b = decay(conditional());
    Type *x = qualified(a->type, 0), *y = qualified(b->type, 0), *type;
    if (is_arith(x) && is_arith(y)) type = arithmetic(x, y);
    else if (x->kind == VOID && y->kind == VOID) type = x;
    else if (x->kind == RECORD && y->kind == RECORD && x->rec == y->rec) type = x;
    else if (x->kind == PTR && is_null(b)) type = x;
    else if (y->kind == PTR && is_null(a)) type = y;
    else if (x->kind == PTR && y->kind == PTR) {
        int cv = x->base->cv | y->base->cv;
        if (x->base->kind == VOID || y->base->kind == VOID) type = pointer_to(qualified(x->base->kind == VOID ? x->base : y->base, cv));
        else {
            Type *p = qualified(x->base, 0), *q = qualified(y->base, 0);
            if (!compatible(p, q)) warn_at(t, "the two sides are \"%s\" and \"%s\"", type_name(x), type_name(y)), type = pointer_to(t_void);
            else type = pointer_to(qualified(composite(p, q), cv));
        }
    } else {
        error_at(t, "the two sides are \"%s\" and \"%s\"", type_name(x), type_name(y));
        return a;
    }
    if (type->kind != VOID && type->kind != RECORD) a = cast(a, type), b = cast(b, type);
    if (c->op == N_NUM) return is_lvalue(c->val ? a : b) ? new_node(N_CAST, type, c->val ? a : b, NULL) : c->val ? a : b;
    Node *n = new_node(N_COND, type, a, b);
    n->c = c;
    n->tok = t;
    return n;
}
Node *assignment(void) {
    static const struct { int op, node; } ops[] = {{P_ADDEQ, N_ADD}, {P_SUBEQ, N_SUB}, {P_MULEQ, N_MUL}, {P_DIVEQ, N_DIV}, {P_MODEQ, N_MOD}, {P_SHLEQ, N_SHL},
        {P_SHREQ, N_SHR}, {P_ANDEQ, N_AND}, {P_XOREQ, N_XOR}, {P_OREQ, N_OR}};
    Node *a = conditional();
    Tok *t = tok;
    if (accept('=')) {
        Node *b = assignment();
        if (!check_assignable(a, t)) return a;
        return assign(a, convert(b, a->type, t, "this assignment"), t);
    }
    if (t->kind == T_PUNCT) for (int i = 0; i < LEN(ops); i++) if (t->op == ops[i].op) { tok = tok->next; return assign_op(ops[i].node, a, assignment(), t); }
    return a;
}
Node *expression(void) {
    Node *a = assignment();
    while (accept(',')) a = comma(a, decay(assignment()));
    return a;
}
Node *condition(void) { Tok *t = tok; return truth(expression(), t); }

// ---- constants ----------------------------------------------------------------------------------------
int constant(const char *what) {
    Tok *t = tok;
    Node *n = conditional();
    while (n->op == N_CAST && is_int(n->type) && n->a->op == N_NUM) n = n->a;
    if (n->op == N_NUM && is_int(n->type)) return n->val;
    error_at(t, "%s must be a constant whole number", what);
    return 1;
}
int constant_address(Node *n, Sym **sym, int *off) {
    *sym = NULL;
    *off = 0;
    for (;; n = n->a) {
        if (n->op == N_NUM) { *off += n->val; return 1; }
        if (n->op == N_ADD && n->b->op == N_NUM) { *off += n->b->val; continue; }
        if (n->op == N_CAST && !is_float(n->type) && !is_float(n->a->type) && is_scalar(n->type) && size_of(n->type) == 4) continue;
        if (n->op == N_ADDR && n->a->op == N_VAR && n->a->sym->kind == S_GLOBAL) { *sym = n->a->sym; return 1; }
        if (n->op == N_ADDR && n->a->op == N_DEREF) { n = n->a; continue; }
        return 0;
    }
}
