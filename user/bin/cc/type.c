// Types, and what may be converted to what.
#include "cc.h"

static Type basics[LDOUBLE + 1];
Type *t_void = &basics[VOID], *t_char = &basics[CHAR], *t_int = &basics[INT], *t_uint = &basics[UINT], *t_long = &basics[LONG], *t_ulong = &basics[ULONG],
     *t_double = &basics[DOUBLE], *t_float = &basics[FLOAT], *t_wchar = &basics[INT];
Type *basic(int kind) { basics[kind].kind = kind; return &basics[kind]; }
static Type *derived(int kind, Type *base) {
    Type *t = alloc(sizeof *t);
    t->kind = kind;
    t->base = base;
    return t;
}
Type *pointer_to(Type *t) { return derived(PTR, t); }
Type *array_of(Type *t, int n) { Type *a = derived(ARRAY, t); a->n = n; return a; }
Type *function(Type *ret) { return derived(FUNC, ret); }
Type *qualified(Type *t, int cv) {
    if (t->kind == ARRAY) return array_of(qualified(t->base, cv), t->n); // its elements are
    if (t->cv == cv) return t;
    Type *q = alloc(sizeof *q);
    *q = *t;
    q->cv = cv;
    return q;
}
int is_int(Type *t) { return t->kind >= CHAR && t->kind <= ULONG; }
int is_float(Type *t) { return t->kind >= FLOAT && t->kind <= LDOUBLE; }
int is_arith(Type *t) { return t->kind >= CHAR && t->kind <= LDOUBLE; }
int is_scalar(Type *t) { return t->kind >= CHAR && t->kind <= PTR; }
int is_unsigned(Type *t) { return t->kind == UCHAR || t->kind == USHORT || t->kind == UINT || t->kind == ULONG || t->kind == PTR; }
int is_complete(Type *t) {
    if (t->kind == ARRAY) return t->n >= 0 && is_complete(t->base);
    return t->kind == RECORD ? t->rec->complete : t->kind != VOID && t->kind != FUNC;
}
int size_of(Type *t) {
    static const char sizes[] = {1, 1, 1, 1, 2, 2, 4, 4, 4, 4, 4, 8, 8, 4};
    if (t->kind == ARRAY) return t->n < 0 ? 0 : t->n * size_of(t->base);
    return t->kind == RECORD ? t->rec->size : t->kind == FUNC ? 1 : sizes[t->kind];
}
int align_of(Type *t) {
    if (t->kind == ARRAY) return align_of(t->base);
    return t->kind == RECORD ? MAX(t->rec->align, 1) : MIN(size_of(t), 4);
}
Type *promoted(Type *t) { return is_int(t) && t->kind < INT ? t_int : t; }
Type *arithmetic(Type *a, Type *b) { // the type two numbers are brought to
    a = promoted(a);
    b = promoted(b);
    int k = MAX(a->kind, b->kind);
    if (k == LONG && MIN(a->kind, b->kind) == UINT) k = ULONG; // a long cannot hold every unsigned
    return basic(k);
}
static int same_params(Type *a, Type *b) {
    struct param *p = a->params, *q = b->params;
    if (a->old && b->old) return 1;
    if (a->old || b->old) { // the other one's must be what a call without a prototype passes
        if ((a->old ? b : a)->dots) return 0;
        for (p = a->old ? q : p; p; p = p->next) if (p->type->kind == FLOAT || promoted(p->type)->kind != p->type->kind) return 0;
        return 1;
    }
    for (; p && q; p = p->next, q = q->next) if (!compatible(qualified(p->type, 0), qualified(q->type, 0))) return 0;
    return !p && !q && a->dots == b->dots;
}
int compatible(Type *a, Type *b) {
    if (a == b) return 1;
    if (a->kind != b->kind || a->cv != b->cv) return 0;
    switch (a->kind) {
    case PTR: return compatible(a->base, b->base);
    case ARRAY: return compatible(a->base, b->base) && (a->n < 0 || b->n < 0 || a->n == b->n);
    case FUNC: return compatible(a->base, b->base) && same_params(a, b);
    case RECORD: return a->rec == b->rec;
    }
    return 1;
}
Type *composite(Type *a, Type *b) { // of two compatible types: what both together say
    if (a->kind == ARRAY) return array_of(composite(a->base, b->base), a->n < 0 ? b->n : a->n);
    if (a->kind == FUNC) return a->old && !b->old ? b : a;
    if (a->kind == PTR) return qualified(pointer_to(composite(a->base, b->base)), a->cv);
    return a;
}
struct member *find_member(Type *t, Name *name) {
    struct member *m = t->rec->members;
    while (m && m->name != name) m = m->next;
    return m;
}
static char *describe(Type *t, char *inner) { // as C writes it
    static const char *const words[] = {"void", "char", "signed char", "unsigned char", "short", "unsigned short", "int", "unsigned", "long", "unsigned long",
        "float", "double", "long double"};
    const char *cv = t->cv == CONST ? "const " : t->cv == VOLATILE ? "volatile " : t->cv ? "const volatile " : "";
    if (t->kind == PTR) return describe(t->base, format(t->base->kind == ARRAY || t->base->kind == FUNC ? "(*%s%s)" : "*%s%s", cv, inner));
    if (t->kind == ARRAY) return describe(t->base, t->n < 0 ? format("%s[]", inner) : format("%s[%d]", inner, t->n));
    if (t->kind == FUNC) {
        char *s = format("%s(", inner);
        for (struct param *p = t->old ? NULL : t->params; p; p = p->next) s = format("%s%s%s", s, describe(p->type, ""), p->next || t->dots ? ", " : "");
        return describe(t->base, format("%s%s)", s, t->dots ? "..." : t->old || t->params ? "" : "void"));
    }
    const char *space = *inner ? " " : "";
    if (t->kind == RECORD) return format("%s%s %s%s%s", cv, t->rec->is_union ? "union" : "struct", t->rec->tag ? t->rec->tag->s : "(without a name)", space, inner);
    return format("%s%s%s%s", cv, words[t->kind], space, inner);
}
char *type_name(Type *t) { return describe(t, ""); }
