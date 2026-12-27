// Terminal emulator: a ring of lines with scrollback and a little ANSI.
#include "os.h"

#define CW 8
#define CH 18
#define PAD 8
#define C_TERM 0x111112
const u32 term_pal[16] = {0x43474b, C_RED,    C_GREEN,  C_YELLOW, C_BLUE,   0xb57edc, 0x55b8b0, C_TEXT,
                          C_DIM,    0xf07f6c, 0x66d977, 0xffdc73, 0x7db2f0, 0xd0a5ee, 0x7fd6cf, C_ORANGE};

static struct cell *row(struct term *t, int line) { return t->cells + line % t->lines * t->cols; }
static void newline(struct term *t) {
    t->cx = 0;
    t->cy++;
    memset(row(t, t->cy), 0, t->cols * sizeof(struct cell));
    if (t->cy - t->top >= t->rows) t->top = t->cy - t->rows + 1;
}
void term_clear(struct term *t) {
    int top = t->cy + 1;
    for (int i = 0; i < t->rows; i++) newline(t);
    t->top = t->cy = top;
    t->win->dirty = true;
}
static void sgr(struct term *t) {
    for (int i = 0; i <= t->escn; i++) {
        int v = t->escv[i];
        if (v == 0) t->fg = 7, t->bold = 0;
        else if (v == 1) t->bold = 1;
        else if (v >= 30 && v < 38) t->fg = v - 30;
        else if (v >= 90 && v < 98) t->fg = v - 82;
    }
}
void term_write(struct term *t, const char *s, int n) {
    if (!t->win) return;
    for (const char *end = s + n; s < end;) {
        if (t->esc) {
            char c = *s++;
            if (t->esc == 1) {
                t->esc = c == '[' ? 2 : 0;
                t->escn = 0;
                memset(t->escv, 0, sizeof t->escv);
            } else if (c >= '0' && c <= '9')
                t->escv[t->escn] = t->escv[t->escn] * 10 + c - '0';
            else if (c == ';')
                t->escn = MIN(t->escn + 1, LEN(t->escv) - 1);
            else {
                if (c == 'm') sgr(t);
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
        row(t, t->cy)[t->cx] = (struct cell){utf8_glyph(&s), t->fg, t->bold};
        if (++t->cx >= t->cols) newline(t);
    }
    t->win->dirty = true;
}
int term_getkey(struct term *t) {
    for (;;) {
        if (current->kill) task_exit();
        if (t->kr != t->kw) return t->keys[t->kr++ % LEN(t->keys)];
        task_block();
    }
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
    t->cols = MAX(20, (w->w - 2 * PAD - 8) / CW);
    t->rows = MAX(4, (w->h - 2 * PAD) / CH);
    if (t->cols != old.cols) {
        t->cells = kmalloc(t->lines * t->cols * sizeof(struct cell));
        for (int i = MAX(0, t->cy - t->lines + 1); i <= t->cy; i++)
            memcpy(row(t, i), row(&old, i), MIN(t->cols, old.cols) * sizeof(struct cell));
        kfree(old.cells);
        t->cx = MIN(t->cx, t->cols - 1);
    }
    if (t->cy - t->top >= t->rows) t->top = t->cy - t->rows + 1;
    kfree(t->shown);
    t->shown = kmalloc(t->rows * t->cols * sizeof(struct cell));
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
    for (int j = 0; j < t->rows; j++) {
        struct cell *c = first + j <= t->cy ? row(t, first + j) : NULL, *old = t->shown + j * t->cols;
        for (int i = 0; i < t->cols; i++, old++) {
            int cursor = first + j == t->cy && i == t->cx ? 1 + focus : 0;
            struct cell now = {0, 0, cursor << 1};
            if (c && c[i].g) now = (struct cell){c[i].g, c[i].fg, c[i].bold | cursor << 1};
            if (now.g == old->g && now.fg == old->fg && now.bold == old->bold) continue;
            *old = now;
            lo = MIN(lo, j);
            hi = j;
            int x = PAD + i * CW, y = PAD + j * CH;
            clip_set(s, x, y, CW, CH);
            fill(s, x, y, CW, CH, C_TERM);
            if (cursor == 2) fill(s, x, y, CW, CH - 1, C_ORANGE);
            if (cursor == 1) frame(s, x, y, CW, CH - 1, C_EDGE);
            draw_glyph(s, now.bold & 1 ? &F_BOLD : &F_TEXT, x, y, now.g, cursor == 2 ? C_BG : term_pal[now.fg & 15]);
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
    if (k == (K_CTRL | 'c')) t->interrupt = true;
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
    task_wake(t->task);
    wakeup(t);
}
static void closed(Win *w) { // the shell task frees the terminal on its way out
    struct term *t = w->data;
    t->task->kill = true;
    t->task->state = T_DEAD;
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
    t->win = w;
    t->fg = 7;
    t->lines = 600;
    t->cells = kmalloc(16);
    t->cy = 0;
    resize(w);
    t->task = task_spawn("sh", shell_task, t);
    if (first_command)
        for (const char *p = first_command; *p; p++) t->keys[t->kw++ % LEN(t->keys)] = *p;
    return t;
}
