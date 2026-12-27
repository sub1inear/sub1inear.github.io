// Terminal emulator: a ring of lines with scrollback and a little ANSI.
#include "os.h"

#define CW 8
#define CH 18
#define PAD 8
#define C_TERM 0x111112
static const u32 pal[16] = {0x43474b, C_RED,    C_GREEN,  C_YELLOW, C_BLUE,   0xb57edc, 0x55b8b0, C_TEXT,
                          C_DIM,    0xf07f6c, 0x66d977, 0xffdc73, 0x7db2f0, 0xd0a5ee, 0x7fd6cf, 0};
static u32 colour(int i) { return i == 15 ? C_ACCENT : pal[i]; } // bright white is the accent

static struct cell *row(struct term *t, int line) { return t->cells + line % t->lines * t->cols; }
static void newline(struct term *t) {
    t->cx = 0;
    t->cy++;
    if (t->cy >= t->cleared) { // else the cursor was moved up, and there is text here
        memset(row(t, t->cy), 0, t->cols * sizeof(struct cell));
        t->cleared = t->cy + 1;
    }
    if (t->cy - t->top >= t->rows) t->top = t->cy - t->rows + 1;
}
void term_clear(struct term *t) {
    t->cy = MAX(t->cy, t->cleared - 1);
    int top = t->cy + 1;
    for (int i = 0; i < t->rows; i++) newline(t);
    t->top = t->cy = top;
    t->win->dirty = true;
}
enum { A_BOLD = 1, A_INVERSE = 2, A_UNDER = 4, A_CURSOR = 8 }; // cursor: times 1 or 2
static void sgr(struct term *t) {
    for (int i = 0; i <= t->escn; i++) {
        int v = t->escv[i];
        if (v == 0) t->fg = 7, t->bg = t->attr = 0;
        else if (v == 1) t->attr |= A_BOLD;
        else if (v == 4) t->attr |= A_UNDER;
        else if (v == 7) t->attr |= A_INVERSE;
        else if (v == 22) t->attr &= ~A_BOLD;
        else if (v == 27) t->attr &= ~A_INVERSE;
        else if (v == 39) t->fg = 7;
        else if (v == 49) t->bg = 0;
        else if (v >= 40 && v < 48) t->bg = v - 39;
        else if (v >= 100 && v < 108) t->bg = v - 91;
        else if (v >= 30 && v < 38) t->fg = v - 30;
        else if (v >= 90 && v < 98) t->fg = v - 82;
    }
}
static void blank(struct term *t, int line, int from, int to) {
    if (line > t->cy && line >= t->cleared) return; // never written
    memset(row(t, line) + from, 0, MAX(0, to - from) * sizeof(struct cell));
}
static void go(struct term *t, int line, int col) { // stays on the screen
    int last = MAX(t->cy, t->cleared - 1), to = CLAMP(line, t->top, t->top + t->rows - 1);
    for (int i = last + 1; i <= to; i++) memset(row(t, i), 0, t->cols * sizeof(struct cell));
    t->cleared = MAX(t->cleared, MAX(last, to) + 1);
    t->cy = to;
    t->cx = CLAMP(col, 0, t->cols - 1);
}
static void escape(struct term *t, char c) {
    int a = t->escv[0], n = MAX(a, 1), end = t->top + t->rows;
    switch (c) {
    case 'm': sgr(t); break;
    case 'A': go(t, t->cy - n, t->cx); break;
    case 'B': go(t, t->cy + n, t->cx); break;
    case 'C': go(t, t->cy, t->cx + n); break;
    case 'D': go(t, t->cy, t->cx - n); break;
    case 'G': go(t, t->cy, n - 1); break;
    case 'H': case 'f': go(t, t->top + n - 1, MAX(t->escv[1], 1) - 1); break;
    case 'J':
        if (a == 2) for (int i = t->top; i < end; i++) blank(t, i, 0, t->cols);
        else if (a == 0) {
            blank(t, t->cy, t->cx, t->cols);
            for (int i = t->cy + 1; i < end; i++) blank(t, i, 0, t->cols);
        }
        break;
    case 'K': blank(t, t->cy, a ? 0 : t->cx, a == 1 ? t->cx + 1 : t->cols); break;
    case 'h': case 'l': if (t->escq && a == 25) t->hidden = c == 'l'; break;
    }
}
void term_write(struct term *t, const char *s, int n) {
    if (!t->win) return;
    for (const char *end = s + n; s < end;) {
        if (t->esc) {
            char c = *s++;
            if (t->esc == 1) {
                t->esc = c == '[' ? 2 : 0;
                t->escq = false;
                t->escn = 0;
                memset(t->escv, 0, sizeof t->escv);
            } else if (c >= '0' && c <= '9')
                t->escv[t->escn] = t->escv[t->escn] * 10 + c - '0';
            else if (c == '?') t->escq = true;
            else if (c == ';')
                t->escn = MIN(t->escn + 1, LEN(t->escv) - 1);
            else {
                escape(t, c);
                t->esc = 0;
            }
            continue;
        }
        switch (*s) {
        case '\033': t->esc = 1; s++; continue;
        case '\n': newline(t); s++; continue;
        case '\r': t->cx = 0; s++; continue;
        case '\b': t->cx = MAX(0, t->cx - 1); s++; continue;
        case '\t':
            do term_write(t, " ", 1); while (t->cx & 7);
            s++;
            continue;
        }
        row(t, t->cy)[t->cx] = (struct cell){utf8_glyph(&s), t->fg, t->bg, t->attr};
        if (++t->cx >= t->cols) newline(t);
    }
    t->win->dirty = true;
}
struct term *term_ref(struct term *t) {
    if (t) t->refs++;
    return t;
}
void term_unref(struct term *t) {
    if (t && !--t->refs) kfree(t);
}

// What a key looks like to a program.
static int key_bytes(int k, char *b) {
    static const char *const seq[] = {"\033[A", "\033[B", "\033[D", "\033[C", "\033[H", "\033[F", "\033[5~", "\033[6~", "\033[3~"};
    if (k >= K_UP && k <= K_DEL) {
        strlcpy(b, seq[k - K_UP], 8);
        return strlen(b);
    }
    *b = k & K_CTRL ? k & 31 : k;
    return 1;
}
int term_read(struct term *t, char *b, int n) {
    for (;;) {
        struct proc *p = current->proc;
        if (!t->win) return 0;
        if (p && t->fgpg && p->pgid != t->fgpg) { // the keyboard is someone else's
            proc_signal_group(p->pgid, SIG_STOP);
            return -E_RESTART;
        }
        if (t->taken < t->ready) {
            n = MIN(n, t->ready - t->taken);
            memcpy(b, t->line + t->taken, n);
            t->taken += n;
            if (t->taken == t->ready) t->taken = t->ready = t->len = 0;
            return n;
        }
        if (t->eof) {
            t->eof = false;
            return 0;
        }
        if (t->kr == t->kw) {
            if (!wait_on(t)) return -E_RESTART;
            continue;
        }
        int k = t->keys[t->kr++ % LEN(t->keys)];
        if (k == K_F1 || k == K_F2 || k == K_F5) continue;
        if (t->raw) t->ready = key_bytes(k, t->line);
        else if (k == '\b') {
            if (t->len) t->len--, term_write(t, "\b \b", 3);
        } else if (k == (K_CTRL | 'd')) t->ready = t->len, t->eof = !t->len;
        else if (k == '\n' || ((k == '\t' || (k >= 32 && k < 127)) && t->len < LEN(t->line) - 1)) {
            t->line[t->len++] = k;
            term_write(t, &t->line[t->len - 1], 1);
            if (k == '\n') t->ready = t->len;
        }
    }
}

static void resize(Win *w) {
    struct term *t = w->data;
    struct term old = *t;
    t->sel_from = t->sel_to = 0;
    t->cols = MAX(20, (w->w - 2 * PAD - 8) / CW);
    t->rows = MAX(4, (w->h - 2 * PAD) / CH);
    if (t->cols != old.cols) {
        t->cells = kmalloc(t->lines * t->cols * sizeof(struct cell));
        for (int i = MAX(0, t->cy - t->lines + 1); i < MAX(t->cy + 1, t->cleared); i++)
            memcpy(row(t, i), row(&old, i), MIN(t->cols, old.cols) * sizeof(struct cell));
        kfree(old.cells);
        t->cx = MIN(t->cx, t->cols - 1);
    }
    if (t->cy - t->top >= t->rows) t->top = t->cy - t->rows + 1;
    kfree(t->shown);
    t->shown = kmalloc(t->rows * t->cols * sizeof(struct cell));
}
static void copy_selection(struct term *t) {
    int a = MIN(t->sel_from, t->sel_to), b = MAX(t->sel_from, t->sel_to), n = 0, end = 0;
    char *s = kmalloc((b - a) * 3 + (b - a) / t->cols + 8);
    for (int i = a; i < b; i++) {
        struct cell *c = row(t, i / t->cols) + i % t->cols;
        n += glyph_utf8(c->fg ? c->g : 0, s + n);
        if (c->fg && c->g) end = n; // spaces at the end of a line are not text
        if (i % t->cols == t->cols - 1 || i == b - 1) {
            bool full = c->fg && c->g && i % t->cols == t->cols - 1; // the line goes on below
            n = end;
            if (i < b - 1 && !full) s[n++] = '\n';
            end = n;
        }
    }
    if (n) clipboard_set(s, n);
    kfree(s);
    t->sel_from = t->sel_to = 0;
}
static void paste(struct term *t) {
    for (const char *p = clipboard_get(); *p && t->kw - t->kr < LEN(t->keys) - 1; p++)
        if (*p == '\n' || *p == '\t' || (*p >= ' ' && *p < 127)) t->keys[t->kw++ % LEN(t->keys)] = *p;
    wakeup(t);
}
static void m_copy(Win *w) { copy_selection(w->data); }
static void m_paste(Win *w) { paste(w->data); }
static void m_clear(Win *w) { term_clear(w->data); struct term *t = w->data; t->keys[t->kw++ % LEN(t->keys)] = K_CTRL | 'l'; wakeup(t); }
static void context(Win *w) {
    struct term *t = w->data;
    const struct menu_item items[] = {{"Copy", m_copy, t->sel_from == t->sel_to}, {"Paste", m_paste, !*clipboard_get()}, {NULL, NULL, false}, {"Clear", m_clear, false}};
    menu_open(items, LEN(items), w);
}
static void draw(Win *w) {
    struct term *t = w->data;
    int oldest = MAX(0, t->cy - t->lines + 1 + t->rows);
    Surf *s = &w->s;
    if (w->fresh) {
        fill(s, 0, 0, w->w, w->h, C_TERM);
        memset(t->shown, 0, t->rows * t->cols * sizeof *t->shown);
        t->bar = 0;
    }
    t->scroll = CLAMP(t->scroll - w->wheel * 3, 0, MAX(0, t->top - oldest));
    int total = (t->top - oldest + t->rows) * CH;
    bool all = w->fresh;
    if (t->top > oldest) {
        fill(s, w->w - 12, 0, 12, w->h, C_TERM);
        t->scroll = t->top - oldest - ui_scroll(w, 1, w->w - 10, 4, 6, w->h - 20, (t->top - oldest - t->scroll) * CH,
                                                total - t->rows * CH + w->h - 20) / CH;
        int bar = 1 + t->scroll * 4 + total * 4096 + (w->active == 1 || ui_hover(w, w->w - 13, 4, 12, w->h - 20)) * 2;
        all |= bar != t->bar;
        t->bar = bar;
    }
    // Only cells that differ from what is on show are drawn again.
    int first = t->top - t->scroll, lo = t->rows, hi = -1;
    bool focus = wins[nwins - 1] == w;
    int at = (first + CLAMP((w->my - PAD) / CH, 0, t->rows - 1)) * t->cols + CLAMP((w->mx - PAD + CW / 2) / CW, 0, t->cols);
    if (w->clicked && !w->active) w->active = 2, t->sel_from = t->sel_to = at;
    else if (w->active == 2) t->sel_to = CLAMP(at, 0, (MAX(t->cy + 1, t->cleared)) * t->cols);
    int sel0 = MIN(t->sel_from, t->sel_to), sel1 = MAX(t->sel_from, t->sel_to);
    for (int j = 0; j < t->rows; j++) {
        struct cell *c = first + j < MAX(t->cy + 1, t->cleared) ? row(t, first + j) : NULL, *old = t->shown + j * t->cols;
        for (int i = 0; i < t->cols; i++, old++) {
            int cursor = first + j == t->cy && i == t->cx && !t->hidden ? 1 + focus : 0;
            struct cell now = {0};
            if (c && c[i].fg) now = c[i];
            now.attr |= cursor * A_CURSOR;
            int here = (first + j) * t->cols + i;
            if (here >= sel0 && here < sel1) now.fg = MAX(now.fg, 1), now.attr ^= A_INVERSE;
            if (!memcmp(&now, old, sizeof now)) continue;
            *old = now;
            lo = MIN(lo, j);
            hi = j;
            int x = PAD + i * CW, y = PAD + j * CH;
            clip_set(s, x, y, CW, CH);
            u32 fg = colour(now.fg & 15), bg = now.bg ? colour((now.bg - 1) & 15) : C_TERM;
            if (now.bg == 1) bg = C_BG;
            if (now.attr & A_INVERSE) { u32 swap = fg; fg = bg; bg = swap; }
            fill(s, x, y, CW, CH, bg);
            if (now.attr & A_UNDER) fill(s, x, y + CH - 2, CW, 1, fg);
            if (cursor == 2) fill(s, x, y, CW, CH - 1, C_ACCENT);
            if (cursor == 1) frame(s, x, y, CW, CH - 1, C_EDGE);
            draw_glyph(s, now.attr & A_BOLD ? &F_BOLD : &F_TEXT, x, y, now.g, cursor == 2 ? C_BG : fg);
        }
    }
    clip_reset(s);
    if (all) return;
    w->dy = PAD + lo * CH;
    w->dh = hi < 0 ? 0 : (hi - lo + 1) * CH;
}
static void key(Win *w, int k) {
    struct term *t = w->data;
    if (k == K_PGUP) { t->scroll += t->rows / 2; return; }
    if (k == K_PGDN) { t->scroll -= t->rows / 2; return; }
    t->scroll = 0;
    if (t->sel_from != t->sel_to) {
        if (k == (K_CTRL | 'c')) { copy_selection(t); return; }
        t->sel_from = t->sel_to = 0;
    }
    if (k == (K_CTRL | 'v')) { paste(t); return; }
    int sig = !t->fgpg || t->raw ? 0 : k == (K_CTRL | 'c') ? SIG_INT : k == (K_CTRL | 'z') ? SIG_TSTP
              : k == (K_CTRL | '|') ? SIG_QUIT : 0; // backslash; ctrl folds it to |
    if (sig) {
        t->kr = t->kw;
        t->len = 0;
        term_write(t, sig == SIG_INT ? "^C\n" : sig == SIG_TSTP ? "^Z\n" : "^\\\n", 3);
        proc_signal_group(t->fgpg, sig);
        return;
    }
    if (t->kw - t->kr < LEN(t->keys)) t->keys[t->kw++ % LEN(t->keys)] = k;
    wakeup(t);
}
static void closed(Win *w) { // programs may still hold on to the terminal
    struct term *t = w->data;
    kfree(t->cells);
    kfree(t->shown);
    t->win = NULL;
    proc_hangup(t);
    wakeup(t);
    term_unref(t);
}
struct term *term_open(int cols, int rows, const char *first_command) {
    Win *w = win_new("term", "shell", cols * CW + 2 * PAD + 8, rows * CH + 2 * PAD, draw);
    if (!w) return NULL;
    struct term *t = kmalloc(sizeof *t);
    t->refs = 1;
    w->data = t;
    w->key = key;
    w->resized = resize;
    w->closed = closed;
    w->context = context;
    w->keep_selection = true;
    t->win = w;
    t->fg = 7;
    t->lines = 600;
    t->cells = kmalloc(16);
    t->cy = 0;
    resize(w);
    struct node *sh = fs_find(NULL, "/bin/sh");
    struct file *tty = file_tty(t), *fds[] = {tty, tty, tty};
    char *argv[] = {"sh", "-i", "-c", (char *)first_command}; // runs it, then asks for more
    int err = 0;
    struct proc *p = sh ? proc_spawn(sh, first_command ? 4 : 1, argv, fs_find(NULL, HOME), t, fds, &err) : NULL;
    file_close(tty);
    if (p) {
        p->ppid = 0;
        t->leader = t->fgpg = p->pid;
    } else
        term_write(t, "There is no /bin/sh.", 20);
    return t;
}
