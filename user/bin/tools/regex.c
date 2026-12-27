// Regular expressions, extended syntax: . [] * + ? {m,n} ^ $ ( ) | \b \w \d \s and \1 in replacements.
// Compiled to a small program that is run with backtracking.
#include "tools.h"

enum { CHAR, ANY, SET, SPLIT, JUMP, SAVE, START, END, EDGE, MATCH, MARK, CHECK };
struct op { int type, x, y; unsigned char *set; };
struct regex { struct op *ops; int n, cap, groups, marks; bool fold, bad; const char *p; };

static int emit(struct regex *r, struct op o) {
    if (r->n == r->cap) r->ops = need(realloc(r->ops, (r->cap = r->cap * 2 + 32) * sizeof *r->ops));
    if (r->n > 20000) r->bad = true;
    r->ops[r->n] = o;
    return r->n++;
}
static void open_gap(struct regex *r, int at) { // room for one op; jumps behind it move along
    emit(r, (struct op){0});
    memmove(r->ops + at + 1, r->ops + at, (r->n - at - 1) * sizeof *r->ops);
    for (int i = at + 1; i < r->n; i++)
        if (r->ops[i].type == SPLIT || r->ops[i].type == JUMP) {
            if (r->ops[i].x >= at) r->ops[i].x++;
            if (r->ops[i].type == SPLIT && r->ops[i].y >= at) r->ops[i].y++;
        }
}
static bool in(const unsigned char *set, int c) { return set[c >> 3] >> (c & 7) & 1; }
static void put_in(unsigned char *set, int c) { set[c >> 3] |= 1 << (c & 7); }
static bool class_of(char k, unsigned char *set) { // \d \w \s and their opposites
    int (*f)(int) = tolower(k) == 'd' ? isdigit : tolower(k) == 'w' ? isalnum : tolower(k) == 's' ? isspace : NULL;
    if (!f) return false;
    for (int c = 0; c < 256; c++) if ((f(c) || (tolower(k) == 'w' && c == '_')) != !!isupper((unsigned char)k)) put_in(set, c);
    return true;
}
static void alternatives(struct regex *r);
static void atom(struct regex *r) {
    char c = *r->p++;
    if (c == '(') {
        int g = ++r->groups;
        if (g < 10) emit(r, (struct op){.type = SAVE, .x = g * 2});
        alternatives(r);
        if (*r->p++ != ')') { r->bad = true; r->p--; }
        if (g < 10) emit(r, (struct op){.type = SAVE, .x = g * 2 + 1});
    } else if (c == '[') {
        unsigned char *set = need(calloc(1, 32));
        bool not = *r->p == '^';
        r->p += not;
        const char *first = r->p;
        for (; *r->p && (*r->p != ']' || r->p == first); r->p++) {
            static const struct { const char *name; int (*f)(int); } names[] = {{"[:alpha:]", isalpha}, {"[:digit:]", isdigit}, {"[:alnum:]", isalnum},
                {"[:space:]", isspace}, {"[:upper:]", isupper}, {"[:lower:]", islower}, {"[:punct:]", ispunct}, {"[:xdigit:]", isxdigit}};
            bool named = false;
            for (int i = 0; i < 8; i++)
                if (!strncmp(r->p, names[i].name, strlen(names[i].name))) {
                    for (int k = 0; k < 128; k++) if (names[i].f(k)) put_in(set, k);
                    r->p += strlen(names[i].name) - 1;
                    named = true;
                    break;
                }
            if (named) continue;
            int lo = (unsigned char)*r->p, hi = lo;
            if (lo == '\\' && r->p[1]) {
                if (class_of(r->p[1], set)) { r->p++; continue; }
                lo = hi = (unsigned char)*++r->p;
                if (lo == 'n') lo = hi = '\n';
                if (lo == 't') lo = hi = '\t';
            }
            if (r->p[1] == '-' && r->p[2] && r->p[2] != ']') hi = (unsigned char)r->p[2], r->p += 2;
            for (; lo <= hi; lo++) {
                put_in(set, lo);
                if (r->fold) put_in(set, tolower(lo)), put_in(set, toupper(lo));
            }
        }
        if (*r->p) r->p++;
        else r->bad = true;
        if (not) for (int i = 0; i < 32; i++) set[i] = ~set[i];
        emit(r, (struct op){.type = SET, .set = set});
    } else if (c == '.') emit(r, (struct op){.type = ANY});
    else if (c == '^') emit(r, (struct op){.type = START});
    else if (c == '$') emit(r, (struct op){.type = END});
    else if (c == '\\' && *r->p) {
        unsigned char *set = need(calloc(1, 32));
        c = *r->p++;
        if (c == 'b' || c == '<' || c == '>') emit(r, (struct op){.type = EDGE, .x = c});
        else if (class_of(c, set)) emit(r, (struct op){.type = SET, .set = set});
        else emit(r, (struct op){.type = CHAR, .x = c == 'n' ? '\n' : c == 't' ? '\t' : (unsigned char)c});
    } else emit(r, (struct op){.type = CHAR, .x = r->fold ? tolower((unsigned char)c) : (unsigned char)c});
}
static void star(struct regex *r, int from) { // whatever is from there on, any number of times
    int m = r->marks++; // a turn that takes nothing would go on forever
    open_gap(r, from);
    r->ops[from] = (struct op){.type = MARK, .x = m};
    open_gap(r, from);
    emit(r, (struct op){.type = CHECK, .x = m});
    int j = emit(r, (struct op){.type = JUMP, .x = from});
    r->ops[from] = (struct op){.type = SPLIT, .x = from + 1, .y = j + 1};
}
static void sequence(struct regex *r) {
    while (*r->p && *r->p != '|' && *r->p != ')' && !r->bad) {
        int from = r->n, groups = r->groups;
        const char *start = r->p;
        atom(r);
        const char *after = r->p;
        for (;;) {
            if (*r->p == '*') star(r, from);
            else if (*r->p == '+') {
                const char *here = r->p;
                int copy = r->n;
                r->p = start;
                r->groups = groups;
                atom(r);
                r->p = here;
                star(r, copy);
            } else if (*r->p == '?') {
                open_gap(r, from);
                r->ops[from] = (struct op){.type = SPLIT, .x = from + 1, .y = r->n};
            } else if (*r->p == '{' && isdigit((unsigned char)r->p[1])) {
                char *end;
                int lo = strtol(r->p + 1, &end, 10), hi = lo;
                if (*end == ',') hi = isdigit((unsigned char)*++end) ? strtol(end, &end, 10) : -1;
                if (*end != '}' || lo > 200 || hi > 200 || (hi >= 0 && hi < lo)) { r->bad = true; return; }
                r->n = from;
                for (int i = 0; i < lo || i < hi; i++) {
                    int one = r->n;
                    r->p = start;
                    r->groups = groups;
                    atom(r);
                    if (i >= lo) { open_gap(r, one); r->ops[one] = (struct op){.type = SPLIT, .x = one + 1, .y = r->n}; }
                }
                if (hi < 0) { int one = r->n; r->p = start; r->groups = groups; atom(r); star(r, one); }
                r->p = end;
            } else break;
            r->p++;
            after = r->p;
        }
        r->p = after;
    }
}
static void alternatives(struct regex *r) {
    int from = r->n;
    sequence(r);
    while (*r->p == '|' && !r->bad) {
        r->p++;
        open_gap(r, from);
        int j = emit(r, (struct op){.type = JUMP});
        r->ops[from] = (struct op){.type = SPLIT, .x = from + 1, .y = j + 1};
        int second = r->n;
        alternatives(r);
        (void)second;
        r->ops[j].x = r->n;
    }
}
struct regex *regex_new(const char *pattern, bool fold) {
    struct regex *r = need(calloc(1, sizeof *r));
    r->fold = fold;
    r->p = pattern;
    alternatives(r);
    if (*r->p) r->bad = true;
    emit(r, (struct op){.type = MATCH});
    return r->bad ? NULL : r;
}
static bool word(const char *s, int i) { return i >= 0 && (isalnum((unsigned char)s[i]) || s[i] == '_'); }
static bool go(struct regex *r, const char *s, int pc, int at, int *caps, int *marks) {
    for (;; pc++) {
        struct op *o = &r->ops[pc];
        int c = (unsigned char)s[at];
        switch (o->type) {
        case CHAR: if ((r->fold ? tolower(c) : c) != o->x || !c) return false; at++; break;
        case ANY: if (!c) return false; at++; break;
        case SET: if (!c || !in(o->set, c)) return false; at++; break;
        case SPLIT: if (go(r, s, o->x, at, caps, marks)) return true; pc = o->y - 1; break;
        case JUMP: pc = o->x - 1; break;
        case SAVE: {
            int old = caps[o->x];
            caps[o->x] = at;
            if (go(r, s, pc + 1, at, caps, marks)) return true;
            caps[o->x] = old;
            return false;
        }
        case MARK: {
            int old = marks[o->x];
            marks[o->x] = at;
            if (go(r, s, pc + 1, at, caps, marks)) return true;
            marks[o->x] = old;
            return false;
        }
        case CHECK: if (marks[o->x] == at) return false; break;
        case START: if (at) return false; break;
        case END: if (c) return false; break;
        case EDGE: {
            bool a = word(s, at - 1), b = word(s, at);
            if (o->x == '<' ? a || !b : o->x == '>' ? !a || b : a == b) return false;
            break;
        }
        case MATCH: caps[1] = at; return true;
        }
    }
}
bool regex_find(struct regex *r, const char *s, int from, int caps[20]) {
    int marks[r->marks + 1];
    // Most patterns begin with a plain character, which is quick to look for.
    int first = r->ops[0].type == CHAR && !r->fold ? r->ops[0].x : 0;
    for (int at = from;; at++) {
        if (first) { const char *p = strchr(s + at, first); if (!p) return false; at = p - s; }
        for (int i = 0; i < 20; i++) caps[i] = -1;
        for (int i = 0; i < r->marks; i++) marks[i] = -1;
        caps[0] = at;
        if (go(r, s, 0, at, caps, marks)) return true;
        if (!s[at]) return false;
    }
}
