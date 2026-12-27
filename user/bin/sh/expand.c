#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "sh.h"

struct var *vars;
char **params;
int nparams;
bool opt_errexit, opt_nounset, opt_xtrace, opt_noglob, opt_pipefail;

// ---- variables ----------------------------------------------------------------------------
struct var *var_find(const char *name, bool create) {
    struct var *v = vars;
    while (v && strcmp(v->name, name)) v = v->next;
    if (v || !create) return v;
    v = xmalloc(sizeof *v);
    *v = (struct var){.name = xstrdup(name), .next = vars};
    return vars = v;
}
const char *var_get(const char *name) {
    static char b[16];
    if (!strcmp(name, "RANDOM")) return sprintf(b, "%d", rand()), b;
    if (!strcmp(name, "SECONDS")) return sprintf(b, "%lu", ticks() / 1000), b;
    struct var *v = var_find(name, false);
    return v ? v->value : NULL;
}
bool var_set(const char *name, const char *value) {
    struct var *v = var_find(name, true);
    if (v->readonly) { complain("%s: read-only", name); return false; }
    char *old = v->value;
    v->value = xstrdup(value);
    free(old);
    if (!strcmp(name, "PATH")) setenv("PATH", value, 1);
    return true;
}
void var_unset(const char *name) {
    for (struct var **p = &vars; *p; p = &(*p)->next) {
        struct var *v = *p;
        if (strcmp(v->name, name) || v->readonly) continue;
        *p = v->next;
        free(v->name);
        free(v->value);
        free(v);
        return;
    }
}
char **var_environ(void) {
    int n = 0;
    for (struct var *v = vars; v; v = v->next) n += v->exported && v->value;
    char **e = alloc((n + 1) * sizeof *e);
    n = 0;
    for (struct var *v = vars; v; v = v->next)
        if (v->exported && v->value) {
            e[n] = alloc(strlen(v->name) + strlen(v->value) + 2);
            sprintf(e[n++], "%s=%s", v->name, v->value);
        }
    return e;
}
void push(struct list *l, char *s) {
    if (l->n + 2 > l->cap) l->v = xrealloc(l->v, (l->cap = l->cap * 2 + 8) * sizeof *l->v);
    l->v[l->n++] = s;
    l->v[l->n] = NULL;
}

// ---- patterns -------------------------------------------------------------------------------
// * ? [a-z] [!a]; a backslash makes the next character ordinary.
bool match(const char *p, const char *s) {
    for (; *p; p++, s++) {
        if (*p == '*') {
            while (*p == '*') p++;
            if (!*p) return true;
            for (; *s; s++)
                if (match(p, s)) return true;
            return match(p, s);
        }
        if (!*s) return false;
        if (*p == '?') continue;
        if (*p == '[') {
            const char *q = p + 1;
            bool not = *q == '!' || *q == '^', hit = false;
            q += not;
            const char *first = q;
            for (; *q && (*q != ']' || q == first); q++) {
                if (!strncmp(q, "[:", 2) && strstr(q, ":]")) {
                    static const struct { const char *name; int (*f)(int); } classes[] = {
                        {"alpha", isalpha}, {"digit", isdigit}, {"alnum", isalnum}, {"space", isspace}, {"upper", isupper},
                        {"lower", islower}, {"punct", ispunct}, {"xdigit", isxdigit}};
                    for (int i = 0; i < 8; i++)
                        if (!strncmp(q + 2, classes[i].name, strlen(classes[i].name))) hit |= !!classes[i].f((unsigned char)*s);
                    q = strstr(q, ":]") + 1;
                    continue;
                }
                if (*q == '\\' && q[1]) q++;
                unsigned char lo = *q, hi = lo;
                if (q[1] == '-' && q[2] && q[2] != ']') q += 2, hi = *q;
                hit |= (unsigned char)*s >= lo && (unsigned char)*s <= hi;
            }
            if (*q) {
                if (hit == not) return false;
                p = q;
                continue;
            }
        }
        if (*p == '\\' && p[1]) p++;
        if (*p != *s) return false;
    }
    return !*s;
}
static int by_name(const void *a, const void *b) { return strcmp(*(char *const *)a, *(char *const *)b); }
static bool magic(const char *p, int n) {
    for (; n > 0; p++, n--)
        if (*p == '\\') p++, n--;
        else if (strchr("*?[", *p)) return true;
    return false;
}
static char *plain(const char *p, int n) { // without the backslashes
    char *s = alloc(n + 1);
    int k = 0;
    for (int i = 0; i < n; i++) {
        if (p[i] == '\\' && i + 1 < n) i++;
        s[k++] = p[i];
    }
    return s;
}
static void glob_at(const char *dir, const char *p, struct list *out) { // dir ends in / or is empty
    int n = strcspn(p, "/"), after = n + strspn(p + n, "/");
    struct stat st;
    char *path;
    if (!magic(p, n)) {
        char *part = plain(p, n);
        path = alloc(strlen(dir) + strlen(part) + after - n + 1);
        sprintf(path, "%s%s%.*s", dir, part, after - n, p + n);
        if (p[after]) glob_at(path, p + after, out);
        else if (!stat(path, &st)) push(out, path);
        return;
    }
    char *pattern = copy(p, n);
    DIR *d = opendir(*dir ? dir : ".");
    if (!d) return;
    for (struct dirent *e; (e = readdir(d));) {
        if ((*e->d_name == '.' && *pattern != '.') || !match(pattern, e->d_name) || (after > n && !e->d_isdir)) continue;
        path = alloc(strlen(dir) + strlen(e->d_name) + 2);
        sprintf(path, "%s%s%s", dir, e->d_name, after > n ? "/" : "");
        if (p[after]) glob_at(path, p + after, out);
        else push(out, path);
    }
    closedir(d);
}

// ---- arithmetic -------------------------------------------------------------------------------
static const char *ap;
static bool abad;
static int adepth;
static long expr(int level);
static void blank(void) { while (isspace((unsigned char)*ap)) ap++; }
static bool op(const char *s) {
    int n = strlen(s);
    blank();
    if (strncmp(ap, s, n)) return false;
    if (n == 1 && strchr("<>&|=!", *s) && (ap[1] == *s || (ap[1] == '=' && *s != '='))) return false;
    if (n == 1 && strchr("+-*/%^", *s) && ap[1] == '=') return false;
    if (n == 2 && (!strcmp(s, "<<") || !strcmp(s, ">>")) && ap[2] == '=') return false;
    ap += n;
    return true;
}
static long variable(const char *name) {
    const char *v = var_get(name);
    long r;
    if (!v || !*v) return 0;
    if (++adepth > 30) { abad = true; adepth--; return 0; }
    const char *save = ap;
    bool ok = arith(v, &r);
    ap = save;
    adepth--;
    if (!ok) abad = true;
    return ok ? r : 0;
}
static long apply(char o, long a, long b) {
    switch (o) {
    case '+': return (long)((unsigned long)a + b);
    case '-': return (long)((unsigned long)a - b);
    case '*': return (long)((unsigned long)a * b);
    case '/': case '%':
        if (!b) { if (!abad) complain("division by zero"); abad = true; return 0; }
        if (b == -1) return o == '/' ? (long)-(unsigned long)a : 0;
        return o == '/' ? a / b : a % b;
    case '&': return a & b;
    case '|': return a | b;
    case '^': return a ^ b;
    case 'l': return (long)((unsigned long)a << (b & 31));
    case 'r': return a >> (b & 31);
    }
    return b;
}
static void store(const char *name, long v) {
    char b[16];
    sprintf(b, "%ld", v);
    if (!var_set(name, b)) abad = true;
}
static long unary(void) {
    blank();
    if (!strncmp(ap, "++", 2) || !strncmp(ap, "--", 2)) {
        int by = *ap == '+' ? 1 : -1;
        ap += 2;
        blank();
        int n = 0;
        while (isalnum((unsigned char)ap[n]) || ap[n] == '_') n++;
        if (is_name(ap, n)) {
            char *name = copy(ap, n);
            ap += n;
            long v = variable(name) + by;
            store(name, v);
            return v;
        }
        return by == 1 ? unary() : unary(); // two signs
    }
    if (op("!")) return !unary();
    if (op("~")) return ~unary();
    if (op("-")) return (long)-(unsigned long)unary();
    if (op("+")) return unary();
    if (op("(")) {
        long v = expr(0);
        if (!op(")")) abad = true;
        return v;
    }
    if (isdigit((unsigned char)*ap)) {
        char *end;
        long v = strtoul(ap, &end, 0);
        if (*end == '#' && v >= 2 && v <= 36) v = strtoul(end + 1, &end, v); // 2#1010
        ap = end;
        if (isalnum((unsigned char)*ap)) abad = true;
        return v;
    }
    int n = 0;
    while (isalnum((unsigned char)ap[n]) || ap[n] == '_') n++;
    if (!n) { abad = true; return 0; }
    char *name = copy(ap, n);
    ap += n;
    blank();
    if (!strncmp(ap, "++", 2) || !strncmp(ap, "--", 2)) {
        long v = variable(name);
        store(name, v + (*ap == '+' ? 1 : -1));
        ap += 2;
        return v;
    }
    static const struct { const char *s; char o; } sets[] = {{"<<=", 'l'}, {">>=", 'r'}, {"+=", '+'}, {"-=", '-'}, {"*=", '*'},
        {"/=", '/'}, {"%=", '%'}, {"&=", '&'}, {"|=", '|'}, {"^=", '^'}, {"=", '='}};
    for (int i = 0; i < 11; i++) {
        int k = strlen(sets[i].s);
        if (strncmp(ap, sets[i].s, k) || (k == 1 && ap[1] == '=')) continue;
        ap += k;
        long b = expr(1), v = sets[i].o == '=' ? b : apply(sets[i].o, variable(name), b);
        store(name, v);
        return v;
    }
    return variable(name);
}
static long expr(int level) { // 0: comma, 1: ?:, then by precedence
    static const struct { int level; const char *s; char o; } ops[] = {
        {2, "||", 'O'}, {3, "&&", 'A'}, {4, "|", '|'}, {5, "^", '^'}, {6, "&", '&'}, {7, "==", 'e'}, {7, "!=", 'n'},
        {8, "<=", 'L'}, {8, ">=", 'G'}, {8, "<", '<'}, {8, ">", '>'}, {9, "<<", 'l'}, {9, ">>", 'r'}, {10, "+", '+'},
        {10, "-", '-'}, {11, "**", 'p'}, {11, "*", '*'}, {11, "/", '/'}, {11, "%", '%'}};
    if (level == 0) {
        long v = expr(1);
        while (op(",")) v = expr(1);
        return v;
    }
    if (level == 1) {
        long c = expr(2);
        if (!op("?")) return c;
        long a = expr(1);
        if (!op(":")) abad = true;
        long b = expr(1);
        return c ? a : b;
    }
    if (level == 12) return unary();
    long v = expr(level + 1);
    for (int i = 0; i < (int)(sizeof ops / sizeof *ops) && !abad; i++) {
        if (ops[i].level != level || !op(ops[i].s)) continue;
        long b = expr(ops[i].o == 'p' ? level : level + 1);
        switch (ops[i].o) {
        case 'O': v = v || b; break;
        case 'A': v = v && b; break;
        case 'e': v = v == b; break;
        case 'n': v = v != b; break;
        case 'L': v = v <= b; break;
        case 'G': v = v >= b; break;
        case '<': v = v < b; break;
        case '>': v = v > b; break;
        case 'p': { long r = 1; while (b-- > 0) r = apply('*', r, v); v = r; break; }
        default: v = apply(ops[i].o, v, b);
        }
        i = -1; // look for another operator of this level
    }
    return v;
}
bool arith(const char *s, long *v) {
    bool outer = abad;
    abad = false;
    ap = s;
    blank();
    *v = *ap ? expr(0) : 0;
    blank();
    if (*ap && !abad) abad = true;
    bool ok = !abad;
    if (!ok && !adepth) complain("%s: bad arithmetic", s);
    abad = outer;
    return ok;
}

// ---- words into fields ----------------------------------------------------------------------------
// Expanded text, with a note for each character on where it came from.
enum { LITERAL, QUOTED, VALUE, EMPTY, BREAK }; // EMPTY: "" keeps a field alive; BREAK: next of "$@"
struct text { struct str s, how; };
static bool bad;
static void put(struct text *t, const char *s, int n, char how) {
    addn(&t->s, s, n);
    for (; n--;) add(&t->how, how);
}
static void puts_(struct text *t, const char *s, bool quoted) { put(t, s, strlen(s), quoted ? QUOTED : VALUE); }
static void expand(struct text *t, const char *p, const char *end, bool quoted, bool here);

static const char *skip_quotes(const char *p, const char *end, char stop) { // finds stop outside quotes and brackets
    for (int depth = 0; p < end; p++) {
        if (*p == '\\') { p++; continue; }
        if (*p == stop && !depth) return p;
        if (*p == '\'' && stop != '"') { while (++p < end && *p != '\'') {} }
        else if (*p == '"' && stop != '"') { p = skip_quotes(p + 1, end, '"'); }
        else if (*p == '`') { while (++p < end && *p != '`') if (*p == '\\') p++; }
        else if (*p == '$' && (p[1] == '{' || p[1] == '(')) {
            p = p[1] == '{' ? skip_quotes(p + 2, end, '}') : p[2] == '(' ? skip_quotes(p + 2, end, ')') : command_end(p + 2, end);
        } else if (stop == ')' && *p == '(') depth++;
        else if (stop == ')' && *p == ')') depth--;
    }
    return end;
}
static char *text_string(struct text *t, bool pattern) { // frees t
    struct str b = {0};
    adds(&b, "");
    for (int i = 0; i < t->s.n; i++) {
        char how = t->how.s[i];
        if (how == EMPTY) continue;
        if (how == BREAK) { add(&b, ' '); continue; }
        if (pattern && how == QUOTED && strchr("*?[]\\-!", t->s.s[i])) add(&b, '\\');
        add(&b, t->s.s[i]);
    }
    char *r = copy(b.s, b.n);
    free(b.s);
    free(t->s.s);
    free(t->how.s);
    return r;
}
static char *sub_string(const char *p, const char *end, bool quoted, bool pattern) {
    struct text t = {0};
    expand(&t, p, end, quoted, false);
    return text_string(&t, pattern);
}
static const char *value_of(const char *name) { // of anything but $@ and $*
    static char b[32];
    if (!name[1]) switch (*name) {
        case '?': return sprintf(b, "%d", last_status), b;
        case '$': return sprintf(b, "%d", shell_pid), b;
        case '#': return sprintf(b, "%d", nparams), b;
        case '!': return last_background ? sprintf(b, "%d", last_background), b : NULL;
        case '-': return sprintf(b, "%s%s%s%s%s", interactive ? "i" : "", opt_errexit ? "e" : "", opt_nounset ? "u" : "",
                                 opt_xtrace ? "x" : "", opt_noglob ? "f" : ""), b;
        case '0': return shell_name;
    }
    if (isdigit((unsigned char)*name)) return atoi(name) <= nparams ? params[atoi(name) - 1] : NULL;
    return var_get(name);
}
static void put_params(struct text *t, bool quoted, bool star) {
    const char *ifs = var_get("IFS");
    for (int i = 0; i < nparams; i++) {
        if (i && star && quoted) { if (!ifs) puts_(t, " ", true); else if (*ifs) put(t, ifs, 1, QUOTED); }
        else if (i) put(t, " ", 1, BREAK);
        if (quoted) put(t, "", 1, EMPTY);
        puts_(t, params[i], quoted);
    }
}
static char *cut(const char *v, const char *pattern, char side, bool longest) { // ${v#p} and ${v%p}
    int n = strlen(v);
    char *b = copy(v, n);
    for (int k = 0; k <= n; k++) {
        int i = longest ? n - k : k; // characters to remove
        if (side == '#') {
            char c = b[i];
            b[i] = 0;
            bool hit = match(pattern, b);
            b[i] = c;
            if (hit) return b + i;
        } else if (match(pattern, b + n - i)) { b[n - i] = 0; return b; }
    }
    return b;
}
static char *replace(const char *v, const char *pattern, const char *with, bool all, char anchor) {
    struct str b = {0};
    char *s = copy(v, strlen(v)), *p = s;
    adds(&b, "");
    while (*p || p == s) {
        int n = strlen(p), k = n;
        for (; k >= (*pattern ? 1 : n + 1); k--) { // the longest match here
            char c = p[k];
            p[k] = 0;
            bool hit = (anchor != '%' || k == n) && match(pattern, p);
            p[k] = c;
            if (hit) break;
        }
        if (k >= 1 && *pattern) {
            adds(&b, with);
            p += k;
            if (!all) break;
        } else if (*p) add(&b, *p++);
        if (anchor == '#' || !*p) break;
    }
    adds(&b, p);
    char *r = copy(b.s, b.n);
    free(b.s);
    return r;
}
static void braces(struct text *t, const char *p, const char *end, bool quoted) { // inside ${ }
    bool length = *p == '#' && p + 1 < end && !strchr(":-=?+#%/", p[1]);
    if (length) p++;
    const char *q = p;
    if (isalpha((unsigned char)*q) || *q == '_') while (isalnum((unsigned char)*q) || *q == '_') q++;
    else if (isdigit((unsigned char)*q)) while (isdigit((unsigned char)*q)) q++;
    else if (*q && strchr("@*#?-$!", *q)) q++;
    char *name = copy(p, q - p);
    bool list = !strcmp(name, "@") || !strcmp(name, "*");
    if (!*name) goto wrong;
    if (length) {
        char b[16];
        const char *v = list ? NULL : value_of(name);
        if (q != end) goto wrong;
        sprintf(b, "%d", list ? nparams : v ? (int)strlen(v) : 0);
        puts_(t, b, quoted);
        return;
    }
    const char *v = list ? (nparams ? "x" : NULL) : value_of(name);
    if (q == end) {
        if (list) put_params(t, quoted, *name == '*');
        else if (v) puts_(t, v, quoted);
        else if (opt_nounset) complain("%s: not set", name), bad = true;
        return;
    }
    bool colon = *q == ':';
    if (colon && !(q[1] && strchr("-=?+", q[1]))) { // ${v:offset:length}
        const char *mid = skip_quotes(++q, end, ':');
        long from, n = -1;
        if (!arith(sub_string(q, mid, true, false), &from) || (mid < end && !arith(sub_string(mid + 1, end, true, false), &n))) { bad = true; return; }
        long size = v ? strlen(v) : 0;
        if (from < 0) from += size;
        if (from < 0 || from > size) return;
        if (mid == end || n > size - from) n = size - from;
        if (n < 0) n += size - from;
        if (n > 0) put(t, v + from, n, quoted ? QUOTED : VALUE);
        return;
    }
    q += colon;
    char o = *q++;
    if (strchr("-=?+", o)) {
        bool set = v && !(colon && !*v);
        if (o == '+' ? !set : set) {
            if (o != '+' && list) put_params(t, quoted, *name == '*');
            else if (o != '+') puts_(t, v, quoted);
            return;
        }
        if (o == '-' || o == '+') { expand(t, q, end, quoted, false); return; }
        char *w = sub_string(q, end, quoted, false);
        if (o == '=') { if (!is_name(name, strlen(name)) || !var_set(name, w)) bad = true; puts_(t, w, quoted); }
        else complain("%s: %s", name, *w ? w : "not set"), bad = true;
        return;
    }
    if (!v) v = "";
    if (o == '#' || o == '%') {
        bool twice = *q == o;
        puts_(t, cut(v, sub_string(q + twice, end, false, true), o, twice), quoted);
    } else if (o == '/') {
        bool all = *q == '/';
        char anchor = *q == '#' || *q == '%' ? *q : 0;
        q += all || anchor;
        const char *mid = skip_quotes(q, end, '/');
        char *with = mid < end ? sub_string(mid + 1, end, false, false) : "";
        puts_(t, replace(v, sub_string(q, mid, false, true), with, all, anchor), quoted);
    } else if (o == '^' || o == ',') {
        char *b = copy(v, strlen(v));
        bool all = *q == o;
        for (char *c = b; *c && (all || c == b); c++) *c = o == '^' ? toupper((unsigned char)*c) : tolower((unsigned char)*c);
        puts_(t, b, quoted);
    } else goto wrong;
    return;
wrong:
    complain("${%.*s}: bad substitution", (int)(end - p), p);
    bad = true;
}
static const char *escape(const char *p, char *c) { // after a backslash in $'...'
    static const char from[] = "abefnrtv\\'\"", to[] = "\a\b\033\f\n\r\t\v\\'\"";
    const char *hit = *p ? strchr(from, *p) : NULL;
    if (hit) { *c = to[hit - from]; return p + 1; }
    if (*p == 'x') { char *e; *c = strtoul(p + 1, &e, 16); return e; }
    if (*p >= '0' && *p <= '7') { int v = 0; for (int i = 0; i < 3 && *p >= '0' && *p <= '7'; i++) v = v * 8 + *p++ - '0'; *c = v; return p; }
    *c = '\\';
    return p;
}
static void expand(struct text *t, const char *p, const char *end, bool quoted, bool here) {
    char lit = quoted ? QUOTED : LITERAL;
    if (!quoted && *p == '~' && p < end) {
        const char *home = var_get("HOME");
        if (home && (p + 1 == end || p[1] == '/')) puts_(t, home, true), p++;
    }
    while (p < end && !bad) {
        char c = *p;
        if (c == '\\' && p + 1 < end) {
            if (quoted && !strchr("$`\\\n", p[1]) && (here || p[1] != '"')) { put(t, p++, 1, QUOTED); continue; }
            if (p[1] != '\n') put(t, p + 1, 1, QUOTED);
            p += 2;
        } else if (c == '\'' && !quoted) {
            const char *q = memchr(p + 1, '\'', end - p - 1);
            if (!q) q = end;
            put(t, "", 1, EMPTY);
            put(t, p + 1, q - p - 1, QUOTED);
            p = q + 1;
        } else if (c == '"' && !here && !(quoted && end[0] == '"')) {
            const char *q = skip_quotes(p + 1, end, '"');
            bool at = q - p == 3 && p[1] == '$' && p[2] == '@';
            if (!at) put(t, "", 1, EMPTY);
            expand(t, p + 1, q, true, false);
            p = q + 1;
        } else if (c == '`') {
            struct str b = {0};
            adds(&b, "");
            for (p++; p < end && *p != '`'; p++) {
                if (*p == '\\' && p[1] && strchr("$`\\", p[1])) p++;
                add(&b, *p);
            }
            p++;
            puts_(t, capture(b.s), quoted);
            free(b.s);
        } else if (c == '$' && p + 1 < end) {
            char n = p[1];
            if (n == '{') {
                const char *q = skip_quotes(p + 2, end, '}');
                braces(t, p + 2, q, quoted);
                p = q + 1;
            } else if (n == '(' && p[2] == '(') {
                const char *q = skip_quotes(p + 3, end, ')');
                char b[16];
                long v;
                if (!arith(sub_string(p + 3, q, true, false), &v)) { bad = true; return; }
                sprintf(b, "%ld", v);
                puts_(t, b, quoted);
                p = q + 2;
            } else if (n == '(') {
                const char *q = command_end(p + 2, end);
                puts_(t, capture(copy(p + 2, q - p - 2)), quoted);
                p = q + 1;
            } else if (n == '\'' && !quoted) {
                put(t, "", 1, EMPTY);
                for (p += 2; p < end && *p != '\'';) {
                    char ch = *p++;
                    if (ch == '\\') p = escape(p, &ch);
                    put(t, &ch, 1, QUOTED);
                }
                p++;
            } else {
                const char *q = p + 1;
                if (isalpha((unsigned char)n) || n == '_') while (q < end && (isalnum((unsigned char)*q) || *q == '_')) q++;
                else if (strchr("@*#?-$!0123456789", n)) q++;
                if (q == p + 1) put(t, p++, 1, lit);
                else braces(t, p + 1, q, quoted), p = q;
            }
        } else
            put(t, p++, 1, lit);
    }
}
// Cuts expanded text into fields where values had spaces, then looks for files.
static void split(struct text *t, struct list *out) {
    const char *ifs = var_get("IFS");
    if (!ifs) ifs = " \t\n";
    struct str f = {0};
    bool alive = false, wild = false;
    adds(&f, "");
    for (int i = 0; i <= t->s.n; i++) {
        char c = i < t->s.n ? t->s.s[i] : 0, how = i < t->s.n ? t->how.s[i] : BREAK;
        bool cut_here = how == BREAK || (how == VALUE && c && strchr(ifs, c));
        if (!cut_here) {
            alive = true;
            if (how == EMPTY) continue;
            if (how != QUOTED && strchr("*?[", c)) wild = true;
            if (how == QUOTED && strchr("*?[]\\-!", c)) add(&f, '\\');
            else if (c == '\\') add(&f, '\\');
            add(&f, c);
            continue;
        }
        if (how == VALUE && !isspace((unsigned char)c)) alive = true; // a:b::c keeps the empty one
        if (alive) {
            int before = out->n;
            if (wild && !opt_noglob) {
                glob_at("", f.s, out);
                if (out->n > before) qsort(out->v + before, out->n - before, sizeof *out->v, by_name);
            }
            if (out->n == before) push(out, plain(f.s, f.n));
        }
        f.n = 0;
        f.s[0] = 0;
        alive = wild = false;
    }
    free(f.s);
    free(t->s.s);
    free(t->how.s);
}
// {a,b} and {1..5}, before anything else.
static void brace_expand(const char *w, struct list *out) {
    int n = strlen(w);
    for (const char *p = w; *p; p++) {
        if (*p == '\\') { if (p[1]) p++; continue; }
        if (*p == '\'') { while (p[1] && *++p != '\'') {} continue; }
        if (*p == '"') { p = skip_quotes(p + 1, w + n, '"'); if (!*p) break; continue; }
        if (*p == '$' && (p[1] == '{' || p[1] == '(')) { p = p[1] == '{' ? skip_quotes(p + 2, w + n, '}') : p[2] == '(' ? skip_quotes(p + 2, w + n, ')') : command_end(p + 2, w + n); if (!*p) break; continue; }
        if (*p != '{') continue;
        const char *end = NULL, *cuts[64];
        int depth = 0, ncuts = 0;
        for (const char *q = p; *q; q++) {
            if (*q == '\\' && q[1]) q++;
            else if (*q == '{') depth++;
            else if (*q == '}' && !--depth) { end = q; break; }
            else if (*q == ',' && depth == 1 && ncuts < 63) cuts[ncuts++] = q;
        }
        if (!end) continue;
        long a, b, by = 1;
        char x, y, tail;
        int k = 0;
        char *inner = copy(p + 1, end - p - 1), *part;
        if (ncuts) {
            cuts[ncuts++] = end;
            const char *from = p + 1;
            for (int i = 0; i < ncuts; from = cuts[i++] + 1) {
                part = alloc(n + 1);
                sprintf(part, "%.*s%.*s%s", (int)(p - w), w, (int)(cuts[i] - from), from, end + 1);
                brace_expand(part, out);
            }
            return;
        }
        k = sscanf(inner, "%ld..%ld..%ld%c", &a, &b, &by, &tail);
        bool letters = k < 2 && sscanf(inner, "%c..%c%c", &x, &y, &tail) == 2 && isalpha((unsigned char)x) && isalpha((unsigned char)y);
        if ((k != 2 && k != 3 && !letters) || strspn(inner, letters ? inner : "0123456789-.") != strlen(inner)) continue;
        if (letters) a = x, b = y, by = 1;
        if (by < 0) by = -by;
        if (!by) by = 1;
        for (long v = a; a <= b ? v <= b : v >= b; v += a <= b ? by : -by) {
            part = alloc(n + 14);
            if (letters) sprintf(part, "%.*s%c%s", (int)(p - w), w, (int)v, end + 1);
            else sprintf(part, "%.*s%ld%s", (int)(p - w), w, v, end + 1);
            brace_expand(part, out);
            if (interrupted || out->n > 100000) return;
        }
        return;
    }
    push(out, (char *)w);
}
bool expand_words(char **words, int n, struct list *out) {
    bad = false;
    for (int i = 0; i < n && !bad; i++) {
        struct list some = {0};
        if (strchr(words[i], '{')) brace_expand(words[i], &some);
        else push(&some, words[i]);
        for (int k = 0; k < some.n && !bad; k++) {
            struct text t = {0};
            adds(&t.s, "");
            expand(&t, some.v[k], some.v[k] + strlen(some.v[k]), false, false);
            split(&t, out);
        }
        free(some.v);
    }
    if (bad) last_status = 1;
    return !bad;
}
static char *whole(const char *raw, bool quoted, bool here, bool pattern) {
    struct text t = {0};
    bad = false;
    expand(&t, raw, raw + strlen(raw), quoted, here);
    char *s = text_string(&t, pattern);
    if (bad) last_status = 1;
    return bad ? NULL : s;
}
char *expand_string(const char *raw, bool here) { return whole(raw, here, here, false); }
char *expand_pattern(const char *raw) { return whole(raw, false, false, true); }
