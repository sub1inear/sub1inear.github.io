// Terminal emulator: a ring of lines with scrollback and a little ANSI.
#include "os.h"

#define CW 8
#define CH 18
#define PAD 8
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
}
static void draw(Win *w) {
    struct term *t = w->data;
    int oldest = MAX(0, t->cy - t->lines + 1 + t->rows);
    fill(&w->s, 0, 0, w->w, w->h, 0x111112);
    t->scroll = CLAMP(t->scroll - w->wheel * 3, 0, MAX(0, t->top - oldest));
    int total = (t->top - oldest + t->rows) * CH;
    if (t->top > oldest)
        t->scroll = t->top - oldest - ui_scroll(w, 1, w->w - 10, 4, 6, w->h - 20, (t->top - oldest - t->scroll) * CH,
                                                total - t->rows * CH + w->h - 20) / CH;
    int first = t->top - t->scroll;
    for (int j = 0; j < t->rows && first + j <= t->cy; j++) {
        struct cell *c = row(t, first + j);
        for (int i = 0; i < t->cols; i++)
            if (c[i].g) draw_glyph(&w->s, c[i].bold ? &F_BOLD : &F_TEXT, PAD + i * CW, PAD + j * CH, c[i].g, term_pal[c[i].fg & 15]);
    }
    int cy = t->cy - first;
    if (cy < t->rows) {
        bool focus = wins[nwins - 1] == w;
        if (focus) {
            fill(&w->s, PAD + t->cx * CW, PAD + cy * CH, CW, CH - 1, C_ORANGE);
            draw_glyph(&w->s, &F_TEXT, PAD + t->cx * CW, PAD + cy * CH, row(t, t->cy)[t->cx].g, C_BG);
        } else
            frame(&w->s, PAD + t->cx * CW, PAD + cy * CH, CW, CH - 1, C_EDGE);
    }
}
static void key(Win *w, int k) {
    struct term *t = w->data;
    if (k == K_PGUP) { t->scroll += t->rows / 2; return; }
    if (k == K_PGDN) { t->scroll -= t->rows / 2; return; }
    t->scroll = 0;
    if (k == (K_CTRL | 'c')) t->interrupt = true;
    if (t->kw - t->kr < LEN(t->keys)) t->keys[t->kw++ % LEN(t->keys)] = k;
    task_wake(t->task);
}
static void closed(Win *w) { // the shell task frees the terminal on its way out
    struct term *t = w->data;
    t->task->kill = true;
    t->task->state = T_DEAD;
    kfree(t->cells);
    kfree(t);
}
struct term *term_open(int cols, int rows, const char *first_command) {
    Win *w = win_new("term", "shell", cols * CW + 2 * PAD + 8, rows * CH + 2 * PAD, draw);
    if (!w) return NULL;
    struct term *t = kmalloc(sizeof *t);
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
