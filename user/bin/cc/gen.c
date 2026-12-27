// Trees to 386 machine code.
//
// A whole number or a pointer is worked out in EAX, a fraction on top of the
// FPU's stack, and of a struct or array the address, in EAX. char and short are
// always widened. ECX and EDX are free to use in between. The up to three
// variables of a function that are used most live in EBX, ESI and EDI.
#include "cc.h"

enum { EAX, ECX, EDX, EBX, ESP, EBP, ESI, EDI };
enum { CC_B = 2, CC_AE, CC_E, CC_NE, CC_BE, CC_A, CC_P = 10, CC_NP, CC_L, CC_GE, CC_LE, CC_G };
struct mem { int reg, base, index, scale, off; Sym *sym; }; // reg: not memory at all; base, index: -1 for none

static struct buf *const text = &sections[SEC_TEXT];
static int *labels, nlabels, cap_labels; // where each label is, -1: not known yet
static struct fix { int pos, label, section; struct fix *next; } *fixes; // section: of a table of addresses, or 0 for a jump
static int frame, exit_label;
static Sym *self;
static void gen(Node *n), effect(Node *n), branch(Node *n, int label, int when);

// ---- writing instructions -------------------------------------------------------------------
static void byte(int b) { unsigned char c = b; put(text, &c, 1); }
static void bytes(const char *hex) { // "8b 45 08"
    for (; *hex; hex += hex[2] ? 3 : 2) byte((hex[0] <= '9' ? hex[0] - '0' : hex[0] - 'a' + 10) << 4 | (hex[1] <= '9' ? hex[1] - '0' : hex[1] - 'a' + 10));
}
static void word(int v) { put(text, &v, 4); }
static void address_word(Sym *s, int off) { if (s) add_reloc(SEC_TEXT, text->n, s, 0); word(off); }
static struct mem at(int base, int off) { struct mem m; m.reg = m.index = -1; m.scale = 1; m.base = base; m.off = off; m.sym = NULL; return m; }
static struct mem in_reg(int reg) { struct mem m = at(-1, 0); m.reg = reg; return m; }
static void modrm(int r, struct mem m) {
    static const char log[] = {0, 0, 1, 0, 2, 0, 0, 0, 3};
    if (m.reg >= 0) { byte(0xc0 | r << 3 | m.reg); return; }
    if (m.base < 0) {
        if (m.index < 0) byte(r << 3 | 5);
        else byte(r << 3 | 4), byte(log[m.scale] << 6 | m.index << 3 | 5);
        address_word(m.sym, m.off);
        return;
    }
    int mod = m.sym ? 2 : !m.off && m.base != EBP ? 0 : m.off >= -128 && m.off < 128 ? 1 : 2;
    if (m.index >= 0 || m.base == ESP) byte(mod << 6 | r << 3 | 4), byte(log[m.scale] << 6 | (m.index < 0 ? 4 : m.index) << 3 | m.base);
    else byte(mod << 6 | r << 3 | m.base);
    if (mod == 1) byte(m.off);
    else if (mod == 2) address_word(m.sym, m.off);
}
static void op(int code, int r, struct mem m) { byte(code); modrm(r, m); }
static void move(int to, int from) { if (to != from) op(0x89, from, in_reg(to)); }
static void push(int r) { byte(0x50 + r); }
static void pop(int r) { byte(0x58 + r); }
static void set_reg(int r, int v) { if (v) byte(0xb8 + r), word(v); else op(0x31, r, in_reg(r)); }
static void arith_imm(int which, struct mem m, int v) { // which: 0 add, 1 or, 4 and, 5 sub, 6 xor, 7 cmp
    if (v >= -128 && v < 128) op(0x83, which, m), byte(v);
    else op(0x81, which, m), word(v);
}
static void drop(int n) { if (n) arith_imm(0, in_reg(ESP), n); } // from the stack
static void lea(int r, struct mem m) {
    if (m.base < 0 && m.index < 0) { byte(0xb8 + r); address_word(m.sym, m.off); }
    else if (m.index < 0 && !m.off && !m.sym) move(r, m.base);
    else op(0x8d, r, m);
}
static void widen(int r, Type *t) { // makes the rest of r agree with its low part
    int size = size_of(t);
    if (size < 4) byte(0x0f), op(0xb6 | (is_unsigned(t) ? 0 : 8) | size >> 1, r, in_reg(r)); // r must be EAX, ECX, EDX or EBX for a char
}
static void load(int r, struct mem m, Type *t) {
    int size = size_of(t);
    if (m.reg >= 0) move(r, m.reg);
    else if (size == 4) op(0x8b, r, m);
    else byte(0x0f), op(0xb6 | (is_unsigned(t) ? 0 : 8) | size >> 1, r, m);
}
static void store(struct mem m, int r, Type *t) {
    int size = size_of(t);
    if (m.reg >= 0) move(m.reg, r); // r is widened already
    else if (size == 1) op(0x88, r, m);
    else { if (size == 2) byte(0x66); op(0x89, r, m); }
}
static void fload(struct mem m, Type *t) { op(size_of(t) == 4 ? 0xd9 : 0xdd, 0, m); }
static void fstore(struct mem m, Type *t, int keep) { op(size_of(t) == 4 ? 0xd9 : 0xdd, keep ? 2 : 3, m); }

// ---- jumps ---------------------------------------------------------------------------------------
static int fresh_label(void) {
    if (nlabels == cap_labels) {
        int *more = alloc((cap_labels = cap_labels * 2 + 64) * sizeof *more);
        if (nlabels) memcpy(more, labels, nlabels * sizeof *more);
        labels = more;
    }
    labels[nlabels] = -1;
    return nlabels++;
}
static void here(int label) { labels[label] = text->n; }
static void add_fix(int section, int pos, int label) {
    struct fix *f = alloc(sizeof *f);
    f->section = section;
    f->pos = pos;
    f->label = label;
    f->next = fixes;
    fixes = f;
}
static void jump(int cc, int label) { // cc: -1 always
    int to = labels[label], by = to - text->n - 2;
    if (to >= 0 && by >= -128) { byte(cc < 0 ? 0xeb : 0x70 + cc); byte(by); return; }
    if (cc < 0) byte(0xe9);
    else byte(0x0f), byte(0x80 + cc);
    add_fix(0, text->n, label);
    word(0);
}

// ---- places in memory ---------------------------------------------------------------------------------
static int is_word(Type *t) { return is_scalar(t) && !is_float(t) && size_of(t) == 4; }
static Node *bare(Node *n) { while (n->op == N_CAST && is_word(n->type) && is_word(n->a->type)) n = n->a; return n; }
static struct mem of_sym(Sym *s) {
    struct mem m;
    if (s->kind == S_GLOBAL) { m = at(-1, 0); m.sym = s; return m; }
    if (s->reg >= 0) return in_reg(s->reg);
    return at(EBP, s->off);
}
static int reg_of(Node *n) { n = bare(n); return n->op == N_VAR && n->sym->kind == S_LOCAL ? n->sym->reg : -1; }
static Node *split_index(Node *n, int *scale, int *off) { // n is the result * scale + off
    n = bare(n);
    *scale = 1;
    if (n->op == N_MUL && n->b->op == N_NUM && (n->b->val == 2 || n->b->val == 4 || n->b->val == 8)) *scale = n->b->val, n = bare(n->a);
    if (n->op == N_ADD && n->b->op == N_NUM) *off += n->b->val * *scale, n = bare(n->a);
    return n;
}
static int try_place(Node *n, struct mem *m);
static int try_pointer(Node *p, struct mem *m) { // where p points, if that takes no instructions
    int off = 0, scale;
    for (p = bare(p); p->op == N_ADD && p->b->op == N_NUM; p = bare(p->a)) off += p->b->val;
    if (p->op == N_NUM) *m = at(-1, p->val);
    else if (reg_of(p) >= 0) *m = at(reg_of(p), 0);
    else if (p->op == N_ADDR) { if (!try_place(p->a, m)) return 0; }
    else if (p->op == N_ADD) {
        if (!try_pointer(p->a, m) || m->index >= 0) return 0;
        Node *i = split_index(p->b, &scale, &off);
        if (reg_of(i) < 0) return 0;
        m->index = reg_of(i);
        m->scale = scale;
    } else return 0;
    m->off += off;
    return 1;
}
static int try_place(Node *n, struct mem *m) {
    if (n->op == N_VAR) { *m = of_sym(n->sym); return 1; }
    return n->op == N_DEREF && try_pointer(n->a, m);
}
static int is_easy(Node *n) { // can go to any register without disturbing the others
    struct mem m;
    n = bare(n);
    if (n->op == N_NUM) return 1;
    if (n->op == N_ADDR) return try_place(n->a, &m);
    return is_scalar(n->type) && !is_float(n->type) && !n->width && try_place(n, &m);
}
static void load_easy(int r, Node *n) {
    struct mem m;
    n = bare(n);
    if (n->op == N_NUM) set_reg(r, n->val);
    else if (n->op == N_ADDR) try_place(n->a, &m), lea(r, m);
    else try_place(n, &m), load(r, m, n->type);
}
static int is_operand(Node *n, struct mem *m) { // can be the second operand as it is
    n = bare(n);
    return is_scalar(n->type) && !is_float(n->type) && !n->width && try_place(n, m) && (m->reg >= 0 || size_of(n->type) == 4);
}
static struct mem pointer(Node *p) { // where p points; may use EAX and ECX
    struct mem m;
    int off = 0, scale;
    if (try_pointer(p, &m)) return m;
    for (p = bare(p); p->op == N_ADD && p->b->op == N_NUM; p = bare(p->a)) off += p->b->val;
    if (p->op == N_ADDR && p->a->op == N_DEREF) m = pointer(p->a->a);
    else if (p->op == N_ADD) {
        Node *i = split_index(p->b, &scale, &off);
        if (try_pointer(p->a, &m) && m.index < 0) { gen(i); m.index = EAX; }
        else if (reg_of(i) >= 0) { gen(p->a); m = at(EAX, 0); m.index = reg_of(i); }
        else {
            if (is_easy(i)) gen(p->a), load_easy(ECX, i);
            else gen(i), push(EAX), gen(p->a), pop(ECX);
            m = at(EAX, 0);
            m.index = ECX;
        }
        m.scale = scale;
    } else gen(p), m = at(EAX, 0);
    m.off += off;
    return m;
}
static struct mem place_of(Node *n) {
    if (n->op == N_VAR) return of_sym(n->sym);
    if (n->op == N_DEREF) return pointer(n->a);
    gen(n); // a struct that something returned
    return at(EAX, 0);
}
static void copy(int size) { // from EAX to ECX; EAX stays
    if (size <= 24) {
        int i = 0;
        for (; i + 4 <= size; i += 4) op(0x8b, EDX, at(EAX, i)), op(0x89, EDX, at(ECX, i));
        for (; i < size; i++) op(0x8a, EDX, at(EAX, i)), op(0x88, EDX, at(ECX, i));
        return;
    }
    push(ESI);
    push(EDI);
    move(ESI, EAX);
    move(EDI, ECX);
    set_reg(ECX, size / 4);
    bytes("f3 a5");
    if (size & 3) set_reg(ECX, size & 3), bytes("f3 a4");
    pop(EDI);
    pop(ESI);
}

// ---- fractions ---------------------------------------------------------------------------------------------
static struct mem constant_mem(double v) {
    static struct known { double v; int file; Sym *sym; struct known *next; } *all;
    struct known *k = all;
    while (k && (k->file != file_number || memcmp(&k->v, &v, sizeof v))) k = k->next;
    if (!k) {
        k = alloc(sizeof *k);
        k->file = file_number;
        k->v = v;
        k->sym = new_static(t_double, SEC_RODATA);
        k->next = all;
        all = k;
        memcpy(sections[SEC_RODATA].p + k->sym->pos, &v, sizeof v);
    }
    return of_sym(k->sym);
}
static int float_mem(Node *n, struct mem *m, Type **type) { // is it in memory already?
    while (n->op == N_CAST && is_float(n->a->type) && size_of(n->type) >= size_of(n->a->type)) n = n->a;
    *type = n->type;
    if (n->op == N_FNUM) { *type = t_double; *m = constant_mem(n->fval); return 1; }
    return is_float(n->type) && try_place(n, m);
}
static void float_op(int which, int reversed, Node *a, Node *b) { // which: 0 add, 1 mul, 4 sub, 6 div
    struct mem m;
    Type *t;
    if (float_mem(b, &m, &t)) gen(a);
    else if (float_mem(a, &m, &t)) { gen(b); if (which >= 4) reversed ^= 1; }
    else {
        gen(b);
        arith_imm(5, in_reg(ESP), 8);
        fstore(at(ESP, 0), t_double, 0);
        gen(a);
        op(0xdc, which + reversed, at(ESP, 0));
        drop(8);
        return;
    }
    op(size_of(t) == 4 ? 0xd8 : 0xdc, which + reversed, m);
}
static void float_compare(Node *a, Node *b) { // flags as if b were compared with a, unsigned
    struct mem m;
    Type *t;
    if (float_mem(b, &m, &t)) gen(a), fload(m, t);
    else if (float_mem(a, &m, &t)) gen(b), fload(m, t), bytes("d9 c9"); // fxch
    else {
        gen(b);
        arith_imm(5, in_reg(ESP), 8);
        fstore(at(ESP, 0), t_double, 0);
        gen(a);
        fload(at(ESP, 0), t_double);
        drop(8);
    }
    bytes("df e9 dd d8"); // fucomip, fstp
}

// ---- whole numbers ---------------------------------------------------------------------------------------------
static struct mem operands(Node *a, Node *b) { // a goes to EAX; returns where b is, never EAX or EDX
    struct mem m;
    if (is_operand(b, &m)) gen(a);
    else if (is_easy(b)) gen(a), load_easy(ECX, b), m = in_reg(ECX);
    else {
        if (is_easy(a)) gen(b), move(ECX, EAX), load_easy(EAX, a);
        else gen(b), push(EAX), gen(a), pop(ECX);
        m = in_reg(ECX);
    }
    return m;
}
static int power(int v) { for (int i = 0; i < 31; i++) if (v == 1 << i) return i; return -1; }
static void shift(int which, int by) { if (by) bytes("c1"), modrm(which, in_reg(EAX)), byte(by); } // which: 4 left, 5 right, 7 right with sign
static void whole_op(Node *n) {
    Node *a = n->a, *b = n->b;
    int u = is_unsigned(n->type), constant = b->op == N_NUM, v = b->val, k = constant ? power(v) : -1;
    struct mem m;
    switch (n->op) {
    case N_ADD: {
        Node *i = bare(b);
        if (constant ? try_pointer(n, &m) : i->op == N_MUL && i->b->op == N_NUM && (i->b->val == 2 || i->b->val == 4 || i->b->val == 8)) {
            m = pointer(n);
            lea(EAX, m);
            return;
        }
    } // fall through
    case N_SUB: case N_AND: case N_OR: case N_XOR: {
        int code = n->op == N_ADD ? 0 : n->op == N_OR ? 1 : n->op == N_AND ? 4 : n->op == N_SUB ? 5 : 6;
        if (constant) gen(a), arith_imm(code, in_reg(EAX), v);
        else m = operands(a, b), op(code << 3 | 3, EAX, m);
        return;
    }
    case N_MUL:
        if (k >= 0) gen(a), shift(4, k);
        else if (constant) {
            if (!is_operand(a, &m)) gen(a), m = in_reg(EAX);
            if (v >= -128 && v < 128) op(0x6b, EAX, m), byte(v);
            else op(0x69, EAX, m), word(v);
        } else m = operands(a, b), byte(0x0f), op(0xaf, EAX, m);
        return;
    case N_DIV: case N_MOD:
        if (k >= 0 && u) {
            gen(a);
            if (n->op == N_DIV) shift(5, k);
            else arith_imm(4, in_reg(EAX), v - 1);
        } else if (k > 0) { // rounds towards zero, so negative numbers get v - 1 added first
            gen(a);
            byte(0x99); // cdq
            arith_imm(4, in_reg(EDX), v - 1);
            op(0x01, EDX, in_reg(EAX));
            if (n->op == N_DIV) shift(7, k);
            else arith_imm(4, in_reg(EAX), v - 1), op(0x29, EDX, in_reg(EAX));
        } else {
            m = operands(a, b);
            if (u) set_reg(EDX, 0);
            else byte(0x99);
            op(0xf7, u ? 6 : 7, m);
            if (n->op == N_MOD) move(EAX, EDX);
        }
        return;
    case N_SHL: case N_SHR: {
        int which = n->op == N_SHL ? 4 : u ? 5 : 7;
        if (constant) { gen(a); shift(which, v & 31); return; }
        if (is_easy(b)) gen(a), load_easy(ECX, b);
        else gen(b), push(EAX), gen(a), pop(ECX);
        op(0xd3, which, in_reg(EAX));
    }
    }
}
static int compare(Node *n) { // sets the flags and returns the condition to look at
    Node *a = n->a, *b = n->b;
    struct mem m;
    int u = is_unsigned(a->type);
    if (b->op == N_NUM) {
        if (is_operand(a, &m) && !(m.reg >= 0 && !b->val)) arith_imm(7, m, b->val);
        else {
            int r = reg_of(a);
            if (r < 0) gen(a), r = EAX;
            if (b->val) arith_imm(7, in_reg(r), b->val);
            else op(0x85, r, in_reg(r));
        }
    } else m = operands(a, b), op(0x3b, EAX, m);
    return n->op == N_EQ ? CC_E : n->op == N_NE ? CC_NE : n->op == N_LT ? u ? CC_B : CC_L : u ? CC_BE : CC_LE;
}
static void set_if(int cc) { byte(0x0f); op(0x90 + cc, 0, in_reg(EAX)); bytes("0f b6 c0"); }
static void branch(Node *n, int label, int when) { // jumps if n is true, or if it is false
    int skip;
    if (n->op == N_NUM) { if (!n->val == !when) jump(-1, label); return; }
    switch (n->op) {
    case N_NOT: branch(n->a, label, !when); return;
    case N_COMMA: effect(n->a); branch(n->b, label, when); return;
    case N_LAND: case N_LOR:
        if ((n->op == N_LOR) == when) { branch(n->a, label, when); branch(n->b, label, when); return; }
        skip = fresh_label();
        branch(n->a, skip, !when);
        branch(n->b, label, when);
        here(skip);
        return;
    case N_EQ: case N_NE: case N_LT: case N_LE:
        if (!is_float(n->a->type)) { int cc = compare(n); jump(when ? cc : cc ^ 1, label); return; }
        float_compare(n->a, n->b);
        if (n->op == N_LT || n->op == N_LE) { int cc = n->op == N_LT ? CC_A : CC_AE; jump(when ? cc : cc ^ 1, label); return; }
        break;
    default:
        if (!is_float(n->type)) {
            struct mem m;
            int r = reg_of(n);
            if (r < 0 && is_operand(n, &m)) arith_imm(7, m, 0);
            else { if (r < 0) gen(n), r = EAX; op(0x85, r, in_reg(r)); }
            jump(when ? CC_NE : CC_E, label);
            return;
        }
        gen(n);
        bytes("d9 ee df e9 dd d8"); // compare with 0
    }
    if ((n->op == N_EQ) == when) { // equal, and neither is "not a number"
        skip = fresh_label();
        jump(CC_P, skip);
        jump(CC_E, label);
        here(skip);
    } else jump(CC_NE, label), jump(CC_P, label);
}

// ---- assignments ---------------------------------------------------------------------------------------------------
static struct mem prepare(Node *a, Node *b) { // works out b; returns where a is, using at most ECX
    struct mem m;
    if (try_place(a, &m)) { gen(b); return m; }
    m = place_of(a);
    lea(EAX, m);
    push(EAX);
    gen(b);
    pop(ECX);
    return at(ECX, 0);
}
static void assign_value(Node *n, int want) {
    Node *a = n->a, *b = n->b;
    Type *t = a->type;
    struct mem m;
    if (t->kind == RECORD || t->kind == ARRAY) { m = prepare(a, b); lea(ECX, m); copy(size_of(t)); return; }
    if (is_float(t)) { m = prepare(a, b); fstore(m, t, want); return; }
    if (a->width) {
        int mask = a->width == 32 ? -1 : (1 << a->width) - 1;
        m = prepare(a, b);
        lea(ECX, m);
        m = at(ECX, 0);
        if (want) push(EAX);
        arith_imm(4, in_reg(EAX), mask);
        shift(4, a->pos);
        load(EDX, m, t);
        arith_imm(4, in_reg(EDX), ~(int)((unsigned)mask << a->pos));
        op(0x09, EAX, in_reg(EDX));
        store(m, EDX, t);
        if (want) { pop(EAX); shift(4, 32 - a->width); shift(is_unsigned(t) ? 5 : 7, 32 - a->width); }
        return;
    }
    if (!want && b->op == N_CAST && is_scalar(b->a->type) && !is_float(b->a->type) && size_of(b->type) <= size_of(b->a->type) && !(try_place(a, &m) && m.reg >= 0)) b = b->a; // the rest is cut off anyway
    if (!want && b->op == N_NUM && try_place(a, &m)) {
        int size = size_of(t);
        if (m.reg >= 0) set_reg(m.reg, b->val);
        else if (size == 1) op(0xc6, 0, m), byte(b->val);
        else if (size == 2) byte(0x66), op(0xc7, 0, m), byte(b->val), byte(b->val >> 8);
        else op(0xc7, 0, m), word(b->val);
        return;
    }
    if (is_easy(b) && !try_place(a, &m)) {
        m = place_of(a);
        load_easy(EDX, b);
        store(m, EDX, t);
        if (want) move(EAX, EDX);
        return;
    }
    m = prepare(a, b);
    store(m, EAX, t);
}
static void change(struct mem m, Type *t, int which, int reg, int v) { // m op= a register, or v if reg is -1
    int size = m.reg >= 0 ? 4 : size_of(t);
    if (size == 2) byte(0x66);
    if (reg >= 0) op(which << 3 | (size > 1), reg, m);
    else if (size == 1) op(0x80, which, m), byte(v);
    else if (v >= -128 && v < 128) op(0x83, which, m), byte(v);
    else { op(0x81, which, m); if (size == 2) byte(v), byte(v >> 8); else word(v); }
    if (m.reg >= 0 && size_of(t) < 4) { // not every register has a low byte
        push(EAX);
        move(EAX, m.reg);
        widen(EAX, t);
        move(m.reg, EAX);
        pop(EAX);
    }
}
static void assign_op(Node *n, int want) {
    int which = n->val == N_ADD ? 0 : n->val == N_OR ? 1 : n->val == N_AND ? 4 : n->val == N_SUB ? 5 : 6;
    Node *b = bare(n->b);
    struct mem m;
    if (b->op == N_NUM) m = place_of(n->a), change(m, n->type, which, -1, b->val);
    else if (is_easy(b)) m = place_of(n->a), load_easy(EDX, b), change(m, n->type, which, EDX, 0);
    else m = prepare(n->a, b), change(m, n->type, which, EAX, 0);
    if (want) load(EAX, m, n->type);
}
static void post_step(Node *n, int want) {
    struct mem m = place_of(n->a);
    int busy = m.reg < 0 && (m.base == EAX || m.index == EAX);
    if (want) load(busy ? EDX : EAX, m, n->type);
    change(m, n->type, 0, -1, n->val);
    if (want && busy) move(EAX, EDX);
}

// ---- calls ---------------------------------------------------------------------------------------------------------------
static int reserve(int size) { return -(frame += (size + 3) & ~3); } // room in the stack frame
static void call(Node *n) {
    int size = 0;
    struct mem m;
    Node *f = bare(n->a);
    for (Node *i = n->b; i; i = i->next) {
        Node *a = i->a;
        int k = size_of(a->type);
        if (a->type->kind == RECORD) {
            gen(a);
            arith_imm(5, in_reg(ESP), (k + 3) & ~3);
            move(ECX, ESP);
            copy(k);
        } else if (is_float(a->type)) {
            gen(a);
            arith_imm(5, in_reg(ESP), k);
            fstore(at(ESP, 0), a->type, 0);
        } else {
            Node *b = bare(a);
            if (b->op == N_NUM) { if (b->val >= -128 && b->val < 128) byte(0x6a), byte(b->val); else byte(0x68), word(b->val); }
            else if (b->op == N_ADDR && try_place(b->a, &m) && m.base < 0 && m.index < 0) byte(0x68), address_word(m.sym, m.off);
            else if (is_operand(b, &m)) { if (m.reg >= 0) push(m.reg); else op(0xff, 6, m); }
            else gen(a), push(EAX);
        }
        size += (k + 3) & ~3;
    }
    if (n->type->kind == RECORD) lea(EAX, at(EBP, reserve(size_of(n->type)))), push(EAX); // the function takes this one off itself
    if (f->op == N_ADDR && f->a->op == N_VAR && f->a->sym->kind == S_GLOBAL) byte(0xe8), add_reloc(SEC_TEXT, text->n, f->a->sym, 1), word(-4);
    else if (is_operand(f, &m)) op(0xff, 2, m);
    else gen(f), op(0xff, 2, in_reg(EAX));
    drop(size);
    if (is_int(n->type)) widen(EAX, n->type); // other compilers may leave the rest undefined
}
static void to_whole(void) { // the top of the FPU's stack, cut off, to EAX
    Sym *helper = declare_helper("__ftoi");
    byte(0xe8);
    add_reloc(SEC_TEXT, text->n, helper, 1);
    word(-4);
}
static void convert_value(Type *f, Type *t, Node *a) {
    if (is_float(f) && is_float(t)) {
        gen(a);
        if (t->kind == FLOAT && f->kind != FLOAT) push(EAX), fstore(at(ESP, 0), t, 0), fload(at(ESP, 0), t), drop(4);
    } else if (is_float(t)) {
        int big = is_unsigned(f) && size_of(f) == 4;
        gen(a);
        if (big) byte(0x6a), byte(0);
        push(EAX);
        if (big) op(0xdf, 5, at(ESP, 0));
        else op(0xdb, 0, at(ESP, 0));
        if (t->kind == FLOAT) fstore(at(ESP, 0), t, 0), fload(at(ESP, 0), t);
        drop(big ? 8 : 4);
    } else if (is_float(f)) {
        gen(a);
        to_whole();
        widen(EAX, t);
    } else {
        gen(a);
        if (size_of(t) < 4 && f->kind != t->kind) widen(EAX, t);
    }
}

// ---- expressions ---------------------------------------------------------------------------------------------------------------
static void gen(Node *n) {
    struct mem m;
    int other, end;
    Type *t = n->type;
    n = bare(n);
    switch (n->op) {
    case N_NUM: set_reg(EAX, n->val); return;
    case N_FNUM:
        if (n->fval == 1) { bytes("d9 e8"); return; }
        fload(constant_mem(n->fval), t_double);
        return;
    case N_VAR: case N_DEREF:
        t = n->type;
        m = place_of(n);
        if (n->width) {
            load(EAX, m, t);
            shift(4, 32 - n->width - n->pos);
            shift(is_unsigned(t) ? 5 : 7, 32 - n->width);
        } else if (is_float(t)) fload(m, t);
        else if (is_scalar(t)) load(EAX, m, t);
        else lea(EAX, m);
        return;
    case N_ADDR: m = place_of(n->a); lea(EAX, m); return;
    case N_ADD: case N_SUB: case N_MUL: case N_DIV:
        if (is_float(n->type)) { float_op(n->op == N_ADD ? 0 : n->op == N_MUL ? 1 : n->op == N_SUB ? 4 : 6, 0, n->a, n->b); return; }
        // fall through
    case N_MOD: case N_SHL: case N_SHR: case N_AND: case N_OR: case N_XOR: whole_op(n); return;
    case N_EQ: case N_NE:
        if (is_float(n->a->type)) {
            float_compare(n->a, n->b);
            bytes(n->op == N_EQ ? "0f 94 c0 0f 9b c1 20 c8" : "0f 95 c0 0f 9a c1 08 c8"); // and "not a number" equals nothing
            bytes("0f b6 c0");
            return;
        }
        // fall through
    case N_LT: case N_LE:
        if (is_float(n->a->type)) float_compare(n->a, n->b), set_if(n->op == N_LT ? CC_A : CC_AE);
        else set_if(compare(n));
        return;
    case N_NOT:
        if (!is_float(n->a->type) && n->a->op != N_LAND && n->a->op != N_LOR) { gen(n->a); op(0x85, EAX, in_reg(EAX)); set_if(CC_E); return; }
        // fall through
    case N_LAND: case N_LOR:
        other = fresh_label();
        end = fresh_label();
        branch(n, other, 0);
        set_reg(EAX, 1);
        jump(-1, end);
        here(other);
        set_reg(EAX, 0);
        here(end);
        return;
    case N_NEG:
        gen(n->a);
        if (is_float(n->type)) bytes("d9 e0");
        else op(0xf7, 3, in_reg(EAX));
        return;
    case N_COM: gen(n->a); op(0xf7, 2, in_reg(EAX)); return;
    case N_CAST:
        if (n->type->kind == VOID) effect(n->a);
        else if (!is_scalar(n->type)) gen(n->a);
        else convert_value(n->a->type, n->type, n->a);
        return;
    case N_ASSIGN: assign_value(n, 1); return;
    case N_ASSIGNOP: assign_op(n, 1); return;
    case N_POSTINC: post_step(n, 1); return;
    case N_COMMA: effect(n->a); gen(n->b); return;
    case N_COND:
        other = fresh_label();
        end = fresh_label();
        branch(n->c, other, 0);
        if (t->kind == VOID) effect(n->a); else gen(n->a);
        jump(-1, end);
        here(other);
        if (t->kind == VOID) effect(n->b); else gen(n->b);
        here(end);
        return;
    case N_CALL: call(n); return;
    }
    fail("internal error: there is no code for tree %d", n->op);
}
static void effect(Node *n) { // like gen, but nobody needs the result
    int end;
    if (!n) return;
    switch (n->op) {
    case N_NUM: case N_FNUM: return;
    case N_VAR: if (n->type->cv & VOLATILE) break; return;
    case N_DEREF: if (n->type->cv & VOLATILE) break; effect(n->a); return;
    case N_ADDR: case N_CAST: effect(n->a); return;
    case N_ASSIGN: assign_value(n, 0); return;
    case N_ASSIGNOP: assign_op(n, 0); return;
    case N_POSTINC: post_step(n, 0); return;
    case N_COMMA: effect(n->a); effect(n->b); return;
    case N_LAND: case N_LOR:
        end = fresh_label();
        branch(n->a, end, n->op == N_LOR);
        effect(n->b);
        here(end);
        return;
    }
    gen(n);
    if (is_float(n->type)) bytes("dd d8");
}

// ---- statements -------------------------------------------------------------------------------------------------------------------
static void statements(Node *n);
static void choose(struct cases **c, int n, int otherwise) { // finds EAX among cases, which are in order
    if (n <= 4) {
        for (int i = 0; i < n; i++) arith_imm(7, in_reg(EAX), c[i]->value), jump(CC_E, c[i]->label);
        jump(-1, otherwise);
        return;
    }
    int low = c[0]->value, span = (unsigned)c[n - 1]->value - low;
    if (span >= 0 && span < n * 3 + 8) { // a table of addresses
        struct mem m = at(-1, 0);
        int pos = place(SEC_RODATA, (span + 1) * 4, 4), k = 0;
        Sym *table = new_static(t_int, SEC_RODATA);
        table->pos = pos;
        for (int i = 0; i <= span; i++) {
            int hit = c[k]->value == low + i;
            add_reloc(SEC_RODATA, pos + i * 4, self, 0);
            add_fix(SEC_RODATA, pos + i * 4, hit ? c[k++]->label : otherwise);
        }
        if (low) arith_imm(5, in_reg(EAX), low);
        arith_imm(7, in_reg(EAX), span);
        jump(CC_A, otherwise);
        m.index = EAX;
        m.scale = 4;
        m.sym = table;
        op(0xff, 4, m);
        return;
    }
    int half = n / 2, right = fresh_label();
    arith_imm(7, in_reg(EAX), c[half]->value);
    jump(CC_GE, right);
    choose(c, half, otherwise);
    here(right);
    choose(c + half, n - half, otherwise);
}
static void statement(Node *n) {
    int other, end, n_cases = 0;
    switch (n->op) {
    case N_EXPR: effect(n->a); return;
    case N_BLOCK: statements(n->a); return;
    case N_IF:
        other = fresh_label();
        if (n->a->op == N_GOTO && !n->b) { branch(n->c, n->a->val, 1); return; }
        branch(n->c, other, 0);
        statement(n->a);
        if (n->b) {
            end = fresh_label();
            jump(-1, end);
            here(other);
            statement(n->b);
            here(end);
        } else here(other);
        return;
    case N_LOOP: { // the condition is at the end, so that each round has one jump
        int top = fresh_label(), test = fresh_label();
        if (n->a && !n->val && n->a->op != N_NUM) jump(-1, n->b ? test : n->label);
        else if (n->a && !n->val && !n->a->val) jump(-1, test);
        here(top);
        statement(n->c);
        here(n->label);
        effect(n->b);
        here(test);
        if (n->a) branch(n->a, top, 1);
        else jump(-1, top);
        return;
    }
    case N_RETURN:
        if (n->a && n->a->type->kind == RECORD) {
            gen(n->a);
            op(0x8b, ECX, at(EBP, 8));
            copy(size_of(n->a->type));
            op(0x8b, EAX, at(EBP, 8));
        } else if (n->a && n->a->type->kind != VOID) gen(n->a);
        else effect(n->a);
        jump(-1, exit_label);
        return;
    case N_GOTO: jump(-1, n->val); return;
    case N_LABEL: here(n->val); return;
    case N_SWITCH: {
        gen(n->a);
        for (struct cases *c = n->cases; c; c = c->next) n_cases++;
        struct cases **list = alloc((n_cases + 1) * sizeof *list);
        n_cases = 0;
        for (struct cases *c = n->cases; c; c = c->next) list[n_cases++] = c;
        choose(list, n_cases, n->label2 < 0 ? n->label : n->label2);
        statement(n->b);
        here(n->label);
        return;
    }
    case N_ZERO: {
        int size = (size_of(n->type) + 3) & ~3;
        if (size <= 16) { for (int i = 0; i < size; i += 4) op(0xc7, 0, at(EBP, n->sym->off + i)), word(0); return; }
        push(EDI);
        lea(EDI, of_sym(n->sym));
        set_reg(EAX, 0);
        set_reg(ECX, size / 4);
        bytes("f3 ab");
        pop(EDI);
        return;
    }
    }
    fail("internal error: there is no code for statement %d", n->op);
}
static void statements(Node *n) { for (; n; n = n->next) statement(n); }

void gen_function(Sym *f, Node *body, Sym *locals, int n) {
    static const int regs[] = {EBX, ESI, EDI};
    int used = 0;
    self = f;
    frame = nlabels = 0;
    fixes = NULL;
    for (int i = 0; i < n; i++) fresh_label();
    exit_label = fresh_label();
    for (; used < LEN(regs); used++) {
        Sym *best = NULL;
        for (Sym *s = locals; s; s = s->next)
            if (s->reg < 0 && !s->addressed && s->weight > (best ? best->weight : 2) && is_scalar(s->type) && !is_float(s->type) && !(s->type->cv & VOLATILE)) best = s;
        if (!best) break;
        best->reg = regs[used];
    }
    for (Sym *s = locals; s; s = s->next) if (!s->is_param && s->reg < 0 && s->used) s->off = reserve(size_of(s->type));
    f->section = SEC_TEXT;
    f->pos = place(SEC_TEXT, 0, 4);
    bytes("55 89 e5 81 ec"); // push ebp; mov ebp, esp; sub esp, frame
    int size_at = text->n;
    word(0);
    for (int i = 0; i < used; i++) push(regs[i]);
    for (Sym *s = locals; s; s = s->next) if (s->is_param && s->reg >= 0) load(s->reg, at(EBP, s->off), s->type);
    statements(body);
    if (!strcmp(f->name->s, "main")) set_reg(EAX, 0); // running off the end of main is fine
    here(exit_label);
    for (int i = used; i--;) pop(regs[i]);
    byte(0xc9); // leave
    if (f->type->base->kind == RECORD) bytes("c2 04 00");
    else byte(0xc3);
    memcpy(text->p + size_at, &frame, 4);
    for (struct fix *x = fixes; x; x = x->next) {
        int v = x->section ? labels[x->label] - f->pos : labels[x->label] - x->pos - 4;
        memcpy(sections[x->section ? x->section : SEC_TEXT].p + x->pos, &v, 4);
    }
}
