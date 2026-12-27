// Calculator: types and shows whole expressions.
#include "os.h"

struct calc { struct field f; char result[40]; double answer; bool bad, done; char past[8][72]; int npast; };
static const char *p;
static bool bad;
static double answer;
static double sum(void);
static double x87(char what, double x) {
    double r = x;
    switch (what) {
    case 's': __asm__("fsin" : "+t"(r)); break;
    case 'c': __asm__("fcos" : "+t"(r)); break;
    case 'r': __asm__("fsqrt" : "+t"(r)); break;
    case 'l': __asm__("fldln2; fxch; fyl2x" : "+t"(r)); break;
    case 'g': __asm__("fldlg2; fxch; fyl2x" : "+t"(r)); break;
    }
    return r;
}
static double power(double a, double b) {
    if (b == (int)b && ABS((int)b) < 100000) { // exact for whole exponents
        double r = 1;
        for (u32 n = ABS((int)b); n; n >>= 1, a *= a) if (n & 1) r *= a;
        return b < 0 ? 1 / r : r;
    }
    if (a <= 0) { if (a < 0) bad = true; return 0; }
    double x = b, whole, r; // 2^(b log2 a), split into a whole part and a fraction
    __asm__("fxch; fyl2x" : "+t"(x) : "u"(a) : "st(1)");
    __asm__("frndint" : "=t"(whole) : "0"(x));
    __asm__("f2xm1" : "=t"(r) : "0"(x - whole));
    r += 1;
    __asm__("fscale" : "+t"(r) : "u"(whole));
    return r;
}
static void space(void) { while (*p == ' ') p++; }
static bool take(const char *s) { space(); if (!starts(p, s)) return false; p += strlen(s); return true; }
static double unary(void);
static double atom(void) {
    static const struct { const char *name; char what; } functions[] = {{"sqrt", 'r'}, {"√", 'r'}, {"sin", 's'}, {"cos", 'c'}, {"tan", 't'}, {"ln", 'l'}, {"log", 'g'}};
    space();
    if (take("(")) { double v = sum(); if (!take(")") && *p) bad = true; return v; }
    for (int i = 0; i < LEN(functions); i++)
        if (take(functions[i].name)) {
            double x = unary();
            if ((functions[i].what == 'r' && x < 0) || ((functions[i].what == 'g' || functions[i].what == 'l') && x <= 0)) bad = true;
            return functions[i].what == 't' ? x87('s', x) / x87('c', x) : x87(functions[i].what, x);
        }
    if (take("pi")) return 3.14159265358979323846;
    if (take("ans")) return answer;
    if (!(*p >= '0' && *p <= '9') && *p != '.') {
        if (*p == 'e') { p++; return 2.71828182845904523536; }
        bad = true;
        return 0;
    }
    double v = 0, scale = 1;
    for (; *p >= '0' && *p <= '9'; p++) v = v * 10 + (*p - '0');
    if (*p == '.') for (p++; *p >= '0' && *p <= '9'; p++) v = v * 10 + (*p - '0'), scale *= 10;
    return v / scale;
}
static double raised(void) {
    double v = atom();
    while (take("%")) v /= 100;
    return take("^") ? power(v, unary()) : v;
}
static double unary(void) { return take("-") || take("–") ? -unary() : take("+") ? unary() : raised(); }
static double product(void) {
    for (double v = unary();;) {
        if (bad) return v; // nothing more was read, so do not try again
        if (take("*") || take("×")) v *= unary();
        else if (take("/")) { double d = unary(); if (d == 0) bad = true; else v /= d; }
        else if (space(), *p == '(' || (*p >= 'a' && *p <= 'z')) v *= raised(); // 2pi, 3(4+5)
        else return v;
    }
}
static double sum(void) {
    for (double v = product();;) {
        if (take("+")) v += product();
        else if (take("-") || take("–")) v -= product();
        else return v;
    }
}
static void format(double v, char *b, int cap) { // up to 12 digits
    char digits[16], *at = b;
    int e = 0, n = 0;
    if (v != v || v > 1e300 || v < -1e300) { strlcpy(b, v != v ? "not a number" : "too large", cap); return; }
    if (v < 0) *at++ = '-', v = -v;
    if (v == 0) { strlcpy(b, "0", cap); return; }
    while (v >= 1e10) v /= 1e10, e += 10;
    while (v >= 10) v /= 10, e++;
    while (v < 1e-9) v *= 1e10, e -= 10;
    while (v < 1) v *= 10, e--;
    v += 5e-12;
    if (v >= 10) v /= 10, e++;
    for (; n < 12; n++) { int d = MIN((int)v, 9); digits[n] = '0' + d; v = (v - d) * 10; }
    while (n > 1 && digits[n - 1] == '0') n--;
    if (e > 14 || e < -7) {
        *at++ = digits[0];
        if (n > 1) *at++ = '.', memcpy(at, digits + 1, n - 1), at += n - 1;
        snprintf(at, cap - (at - b), "e%d", e);
        return;
    }
    if (e < 0) { *at++ = '0'; *at++ = '.'; for (int i = -1; i > e; i--) *at++ = '0'; }
    for (int i = 0; i < n || i <= e; i++) {
        *at++ = i < n ? digits[i] : '0';
        if (i == e && n > e + 1) *at++ = '.';
    }
    *at = 0;
}
static void work_out(struct calc *c) {
    bad = false;
    answer = c->answer;
    p = c->f.s;
    double v = sum();
    space();
    c->bad = bad || *p;
    if (c->bad) c->result[0] = 0;
    else format(v, c->result, sizeof c->result), bad = false;
    if (c->done && !c->bad) c->answer = v;
}
static void enter(struct calc *c) {
    if (!c->f.s[0]) return;
    c->done = true;
    work_out(c);
    if (c->bad) { strlcpy(c->result, "?", sizeof c->result); c->done = false; return; }
    if (c->npast == LEN(c->past)) memmove(c->past, c->past + 1, sizeof c->past - sizeof c->past[0]), c->npast--;
    snprintf(c->past[c->npast++], sizeof c->past[0], "%.40s = %s", c->f.s, c->result);
    field_set(&c->f, c->result);
    c->f.all = false;
}
static void put(struct calc *c, const char *s) {
    if (c->done && ((*s >= '0' && *s <= '9') || *s == '.' || *s == '(' || (*s >= 'a' && *s <= 'z'))) field_set(&c->f, ""); // a new calculation
    c->done = false;
    for (; *s; s++) field_key(&c->f, *s);
    work_out(c);
}
static void clear(struct calc *c) { field_set(&c->f, ""); c->result[0] = 0; c->done = false; }
static void key(Win *w, int k) {
    struct calc *c = w->data;
    if (k == '\n' || k == '=') enter(c);
    else if (k == '\033') clear(c);
    else if (k == (K_CTRL | 'c')) clipboard_set(c->result, strlen(c->result));
    else if (k >= ' ' && k < 127) { char s[2] = {k}; put(c, s); }
    else field_key(&c->f, k), c->done = false, work_out(c);
}
static void draw(Win *w) {
    static const char *const keys[] = {"C", "(", ")", "←", "7", "8", "9", "/", "4", "5", "6", "×", "1", "2", "3", "–", "0", ".", "=", "+", "sqrt", "^", "pi", "ans"};
    struct calc *c = w->data;
    Surf *s = &w->s;
    int gap = 6, top = 116, bw = (w->w - 5 * gap) / 4, bh = (w->h - top - 7 * gap) / 6;
    fill(s, 0, 0, w->w, w->h, C_BG);
    for (int i = 0; i < 2; i++) {
        int k = c->npast - 2 + i;
        if (k >= 0) text(s, &F_TEXT, 14, 10 + i * 18, c->past[k], C_EDGE);
    }
    ui_field(w, 10, 50, w->w - 20, &c->f, true);
    int cols = text_cols(c->result);
    bool big = cols * F_HEAD.w < w->w - 24;
    if (!c->done) text(s, big ? &F_HEAD : &F_TEXT, w->w - 14 - cols * (big ? F_HEAD.w : 8), 84, c->result, C_ACCENT);
    else text(s, &F_TEXT, 14, 88, "Enter keeps going from here.", C_EDGE);
    for (int i = 0; i < LEN(keys); i++) {
        int x = gap + i % 4 * (bw + gap), y = top + i / 4 * (bh + gap);
        bool hot = ui_hover(w, x, y, bw, bh), equals = keys[i][0] == '=', digit = keys[i][0] >= '0' && keys[i][0] <= '9';
        fill_round(s, x, y, bw, bh, 6, equals ? (hot ? accent_hot : C_ACCENT) : hot ? C_EDGE : digit ? C_RAISED : C_PANEL);
        text(s, &F_BOLD, x + (bw - text_cols(keys[i]) * 8) / 2, y + (bh - 18) / 2, keys[i], equals ? C_BG : digit ? C_WHITE : C_TEXT);
        if (!hot || !w->clicked) continue;
        if (equals) enter(c);
        else if (i == 0) clear(c);
        else if (i == 3) field_key(&c->f, '\b'), c->done = false, work_out(c);
        else put(c, i == 11 ? "*" : i == 15 ? "-" : keys[i]);
        w->dirty = true;
    }
}
static void closed(Win *w) { kfree(w->data); }
void open_calc(void) {
    Win *w = win_new("calc", "", 280, 420, draw);
    if (!w) return;
    w->data = kmalloc(sizeof(struct calc));
    w->key = key;
    w->closed = closed;
}
