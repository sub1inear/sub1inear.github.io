// The line editor: history, completion, suggestions and colours.
#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "sh.h"

struct list history;
static char *line;
static int len, pos, cap;
static int rows, cols, cursor_row; // cursor_row: rows below the start of the prompt
static const char *prompt_text;

// ---- history ---------------------------------------------------------------------------------
#define KEEP 1000
static char *history_path(void) {
    static char p[256];
    snprintf(p, sizeof p, "%s/.history", var_get("HOME") ? var_get("HOME") : "");
    return p;
}
void history_load(void) {
    FILE *f = fopen(history_path(), "r");
    char b[2000];
    if (!f) return;
    while (fgets(b, sizeof b, f)) {
        b[strcspn(b, "\n")] = 0;
        if (*b) push(&history, xstrdup(b));
    }
    fclose(f);
    if (history.n <= KEEP) return;
    memmove(history.v, history.v + history.n - KEEP / 2, KEEP / 2 * sizeof *history.v);
    history.n = KEEP / 2;
    if (!(f = fopen(history_path(), "w"))) return;
    for (int i = 0; i < history.n; i++) fprintf(f, "%s\n", history.v[i]);
    fclose(f);
}
void history_add(const char *s) {
    if (!*s || *s == ' ' || (history.n && !strcmp(history.v[history.n - 1], s))) return;
    push(&history, xstrdup(s));
    FILE *f = fopen(history_path(), "a");
    if (f) fprintf(f, "%s\n", s), fclose(f);
}
static const char *suggestion(void) { // the rest of the latest line that starts like this one
    if (!len || pos != len) return "";
    for (int i = history.n - 1; i >= 0; i--)
        if (!strncmp(history.v[i], line, len) && history.v[i][len]) return history.v[i] + len;
    return "";
}

// ---- drawing ------------------------------------------------------------------------------------
static bool known(const char *name) { // does this command exist?
    struct mark m = mark();
    bool y = find_builtin(name) || find_command(name);
    struct stat st;
    for (struct func *f = funcs; f && !y; f = f->next) y = !strcmp(f->name, name);
    for (struct alias *a = aliases; a && !y; a = a->next) y = !strcmp(a->name, name);
    static const char *const words[] = {"if", "then", "elif", "else", "fi", "for", "in", "do", "done", "while", "until", "case", "esac", "{", "}", "!", "time", "function"};
    for (int i = 0; i < 18 && !y; i++) y = !strcmp(words[i], name);
    if (!y && strchr(name, '/')) y = !stat(name, &st);
    release(m);
    return y || strpbrk(name, "$=~*?`\"'\\") != NULL;
}
static void coloured(struct str *out) {
    bool command = true;
    for (int i = 0; i < len;) {
        char c = line[i];
        int from = i;
        if (c == ' ') { add(out, c); i++; continue; }
        if (strchr("|&;()", c)) { adds(out, "\033[90m"); add(out, c); adds(out, "\033[0m"); i++; command = true; continue; }
        if (c == '<' || c == '>') { adds(out, "\033[90m"); add(out, c); adds(out, "\033[0m"); i++; continue; }
        if (c == '#' && (!i || line[i - 1] == ' ')) { adds(out, "\033[90m"); addn(out, line + i, len - i); adds(out, "\033[0m"); return; }
        char quote = 0;
        for (; i < len && (quote || !strchr(" |&;()<>", line[i])); i++) {
            if (line[i] == '\\' && i + 1 < len && quote != '\'') i++;
            else if (quote ? line[i] == quote : line[i] == '\'' || line[i] == '"') quote = quote ? 0 : line[i];
        }
        struct mark m = mark();
        char *w = copy(line + from, i - from);
        if (command) {
            adds(out, known(w) ? "\033[1;97m" : "\033[91m");
            static const char *const again[] = {"if", "then", "elif", "else", "do", "while", "until", "!", "time", "{"};
            bool keep = strchr(w, '=') && is_name(w, strcspn(w, "="));
            for (int k = 0; k < 10; k++) keep |= !strcmp(w, again[k]);
            command = keep;
        } else if (*w == '\'' || *w == '"') adds(out, "\033[33m");
        else if (*w == '$') adds(out, "\033[94m");
        else if (*w == '-') adds(out, "\033[36m");
        adds(out, w);
        adds(out, "\033[0m");
        release(m);
    }
}
static int width(const char *s) { // of the last line, without colour codes
    int n = 0;
    for (; *s; s++) {
        if (*s == '\033') { while (*s && !isalpha((unsigned char)*s)) s++; if (!*s) break; }
        else if (*s == '\n') n = 0;
        else if ((*s & 0xc0) != 0x80) n++;
    }
    return n;
}
static void draw(bool hint) {
    struct str b = {0};
    char move[40];
    int start = width(prompt_text);
    if (tty_size(1, &rows, &cols)) cols = 80;
    if (cursor_row) sprintf(move, "\033[%dA", cursor_row), adds(&b, move);
    adds(&b, "\r\033[J");
    adds(&b, prompt_text);
    coloured(&b);
    const char *s = hint ? suggestion() : "";
    int shown = strlen(s), room = cols - 1 - (start + len) % cols;
    if (shown > room) shown = room;
    adds(&b, "\033[90m");
    addn(&b, s, shown);
    adds(&b, "\033[0m");
    // The terminal wraps as it goes. Walk back from the end to the cursor.
    int end = start + len + shown, at = start + pos;
    if (end / cols > at / cols) sprintf(move, "\033[%dA", end / cols - at / cols), adds(&b, move);
    adds(&b, "\r");
    if (at % cols) sprintf(move, "\033[%dC", at % cols), adds(&b, move);
    cursor_row = at / cols;
    write(1, b.s, b.n);
    free(b.s);
}
static void below(void) { // to a fresh line under what is typed
    pos = len;
    draw(false);
    write(1, "\n", 1);
    cursor_row = 0;
}

// ---- editing -----------------------------------------------------------------------------------------
static void insert(const char *s, int n) {
    if (len + n + 1 > cap) line = xrealloc(line, cap = (len + n + 1) * 2);
    memmove(line + pos + n, line + pos, len - pos + 1);
    memcpy(line + pos, s, n);
    len += n;
    pos += n;
}
static void erase(int from, int to) {
    memmove(line + from, line + to, len - to + 1);
    len -= to - from;
    pos = from;
}
static void replace_line(const char *s) { erase(0, len); insert(s, strlen(s)); }
static int word_left(void) { int p = pos; while (p && line[p - 1] == ' ') p--; while (p && line[p - 1] != ' ' && (p == pos || line[p - 1] != '/')) p--; return p; }
static int word_right(void) { int p = pos; while (p < len && line[p] == ' ') p++; while (p < len && line[p] != ' ') p++; return p; }
static int key(void) { // a character, or a letter | 0x100 for arrows and such
    unsigned char c, seq[3];
    int n;
    while ((n = read(0, &c, 1)) < 0 && errno == EINTR) if (interrupted) return 3;
    if (n <= 0) return -1;
    if (c != 27) return c;
    if (read(0, seq, 1) != 1 || (seq[0] != '[' && seq[0] != 'O')) return 27;
    if (read(0, seq + 1, 1) != 1) return 27;
    if (isdigit(seq[1])) { read(0, seq + 2, 1); return 0x100 | seq[1]; }
    return 0x100 | seq[1];
}

// ---- completion -----------------------------------------------------------------------------------------
static int by_name(const void *a, const void *b) { return strcmp(*(char *const *)a, *(char *const *)b); }
static void offer(struct list *l, const char *name, const char *start, const char *tail) {
    if (strncmp(name, start, strlen(start))) return;
    char *s = alloc(strlen(name) + strlen(tail) + 1);
    sprintf(s, "%s%s", name, tail);
    for (int i = 0; i < l->n; i++) if (!strcmp(l->v[i], s)) return;
    push(l, s);
}
static void complete(bool again) {
    struct mark m = mark();
    struct list l = {0};
    int from = pos;
    while (from && !(strchr(" |&;()<>=", line[from - 1]) && (from < 2 || line[from - 2] != '\\'))) from--;
    int k = from;
    while (k && line[k - 1] == ' ') k--;
    bool command = !k || strchr("|&;(", line[k - 1]);
    char *word = alloc(pos - from + 1), *base;
    int n = 0;
    for (int i = from; i < pos; i++) if (line[i] != '\\' && line[i] != '"' && line[i] != '\'') word[n++] = line[i];
    char *slash = strrchr(word, '/');
    if (*word == '$') {
        base = word + 1;
        for (struct var *v = vars; v; v = v->next) if (v->value) offer(&l, v->name, base, " ");
    } else if (command && !slash) {
        base = word;
        for (int i = 0; builtin_name(i); i++) offer(&l, builtin_name(i), base, " ");
        for (struct func *f = funcs; f; f = f->next) if (*f->name) offer(&l, f->name, base, " ");
        for (struct alias *a = aliases; a; a = a->next) offer(&l, a->name, base, " ");
        const char *path = var_get("PATH");
        for (const char *p = path ? path : "/bin"; *p;) {
            int dn = strcspn(p, ":");
            DIR *d = opendir(copy(p, dn));
            for (struct dirent *e; d && (e = readdir(d));) if (!e->d_isdir) offer(&l, e->d_name, base, " ");
            if (d) closedir(d);
            p += dn;
            if (*p) p++;
        }
    } else {
        base = slash ? slash + 1 : word;
        char *dir = slash ? copy(word, slash - word + 1) : ".";
        if (*dir == '~' && dir[1] == '/' && var_get("HOME")) {
            char *full = alloc(strlen(var_get("HOME")) + strlen(dir) + 1);
            sprintf(full, "%s%s", var_get("HOME"), dir + 1);
            dir = full;
        }
        DIR *d = opendir(dir);
        for (struct dirent *e; d && (e = readdir(d));)
            if (*e->d_name != '.' || *base == '.') offer(&l, e->d_name, base, e->d_isdir ? "/" : " ");
        if (d) closedir(d);
    }
    if (l.n) {
        qsort(l.v, l.n, sizeof *l.v, by_name);
        int same = strlen(l.v[0]), have = strlen(base);
        for (int i = 1; i < l.n; i++) { int j = 0; while (j < same && l.v[0][j] == l.v[i][j]) j++; same = j; }
        for (int i = have; i < same; i++) {
            char c = l.v[0][i];
            if (strchr(" '\"\\$&;|()*?[<>", c) && !(c == ' ' && i == same - 1 && l.n == 1)) insert("\\", 1);
            insert(&c, 1);
        }
        if (l.n > 1 && same == have && again) { // nothing to add: show what there is
            int w = 0, saved = pos;
            for (int i = 0; i < l.n; i++) if ((int)strlen(l.v[i]) > w) w = strlen(l.v[i]);
            w += 2;
            int per = cols / w > 0 ? cols / w : 1, lines = (l.n + per - 1) / per;
            below();
            for (int r = 0; r < lines; r++) {
                for (int c = 0; c < per && r + c * lines < l.n; c++) {
                    char *s = l.v[r + c * lines];
                    printf("%s%-*s\033[0m", s[strlen(s) - 1] == '/' ? "\033[1;97m" : "\033[90m", w, s);
                }
                putchar('\n');
            }
            fflush(stdout);
            pos = saved;
        }
    }
    free(l.v);
    release(m);
}
static int search(void) { // Ctrl-R. Returns the key that ended it.
    char what[100] = "";
    int n = 0, at = history.n - 1, k;
    const char *old = prompt_text;
    char p[160];
    for (;;) {
        while (at >= 0 && !strstr(history.v[at], what)) at--;
        snprintf(p, sizeof p, "\033[90msearch\033[0m %s\033[90m%s\033[0m ", what, at < 0 ? " (nothing)" : ":");
        prompt_text = p;
        if (n && at >= 0) replace_line(history.v[at]);
        draw(false);
        k = key();
        if (k == 18) { if (at > 0) at--; }
        else if (k == 8 || k == 127) { if (n) what[--n] = 0; at = history.n - 1; }
        else if (k >= 32 && k < 127 && n < 90) { what[n++] = k; what[n] = 0; if (at < 0) at = history.n - 1; }
        else break;
    }
    prompt_text = old;
    return k == 27 ? 0 : k;
}

char *read_line(const char *prompt) {
    int recall = history.n;
    char *typed = NULL;
    bool tabbed = false;
    static char *clip;
    len = pos = 0;
    line = xmalloc(cap = 100);
    line[0] = 0;
    // Only the last line of the prompt is redrawn.
    const char *nl = strrchr(prompt, '\n');
    if (nl) write(1, prompt, nl + 1 - prompt);
    prompt_text = nl ? nl + 1 : prompt;
    cursor_row = 0;
    fflush(stdout);
    tty_raw(0, 1);
    for (;;) {
        draw(true);
        int k = key(), to;
        if (k == 18) k = search();
        bool tab = k == '\t';
        if (k < 0) goto end;
        switch (k) {
        case '\n': case '\r':
            below();
            tty_raw(0, 0);
            history_add(line);
            free(typed);
            return line;
        case 3: // Ctrl-C
            pos = len;
            draw(false);
            write(1, "^C\n", 3);
            cursor_row = 0;
            erase(0, len);
            interrupted = 0;
            last_status = 130;
            recall = history.n;
            break;
        case 4: // Ctrl-D
            if (!len) goto end;
            if (pos < len) erase(pos, pos + 1);
            break;
        case 1: case 0x100 | 'H': case 0x101 | '0': pos = 0; break;
        case 5: case 0x100 | 'F':
            if (pos == len) insert(suggestion(), strlen(suggestion()));
            pos = len;
            break;
        case 2: case 0x100 | 'D': if (pos) pos--; break;
        case 6: case 0x100 | 'C':
            if (pos < len) pos++;
            else insert(suggestion(), strlen(suggestion()));
            break;
        case 8: case 127: if (pos) erase(pos - 1, pos); break;
        case 0x100 | '3': if (pos < len) erase(pos, pos + 1); break;
        case 21: case 11: case 23: { // Ctrl-U, Ctrl-K, Ctrl-W: cut
            int a = k == 21 ? 0 : k == 11 ? pos : word_left(), b = k == 11 ? len : pos;
            free(clip);
            clip = xmalloc(b - a + 1);
            memcpy(clip, line + a, b - a);
            clip[b - a] = 0;
            erase(a, b);
            break;
        }
        case 25: if (clip) insert(clip, strlen(clip)); break;
        case 12: write(1, "\033[H\033[2J", 7); cursor_row = 0; break;
        case 0x100 | '5': pos = word_left(); break;
        case 0x100 | '6': pos = word_right(); break;
        case '\t': complete(tabbed); break;
        case 16: case 0x100 | 'A': case 14: case 0x100 | 'B': { // lines that start with what was typed
            int by = k == 16 || k == (0x100 | 'A') ? -1 : 1;
            if (recall == history.n || !typed) free(typed), typed = xstrdup(line), recall = history.n;
            for (to = recall + by; to >= 0 && to < history.n; to += by)
                if (!strncmp(history.v[to], typed, strlen(typed)) && strcmp(history.v[to], line)) break;
            if (to < 0) break;
            recall = to < history.n ? to : history.n;
            replace_line(recall < history.n ? history.v[recall] : typed);
            break;
        }
        default:
            if (k >= 32 && k < 256 && k != 127) { char c = k; insert(&c, 1); }
        }
        if (k != 16 && k != 14 && k != (0x100 | 'A') && k != (0x100 | 'B')) recall = history.n;
        tabbed = tab;
    }
end:
    tty_raw(0, 0);
    free(typed);
    free(line);
    return NULL;
}
