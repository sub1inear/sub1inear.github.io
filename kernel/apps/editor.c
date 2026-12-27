// Text editor.
#include "os.h"

struct editor {
    char path[256];
    char *buf;
    int len, cap, pos, top, left;
    bool modified;
};
static int line_start(struct editor *e, int p) { while (p > 0 && e->buf[p - 1] != '\n') p--; return p; }
static int line_end(struct editor *e, int p) { while (p < e->len && e->buf[p] != '\n') p++; return p; }
static void ed_title(Win *w) {
    struct editor *e = w->data;
    snprintf(w->title, sizeof w->title, "%s%s", e->path, e->modified ? " *" : "");
}
static void ed_save(Win *w) {
    struct editor *e = w->data;
    struct node *n = fs_create(NULL, e->path, false);
    if (!n || !fs_write(n, e->buf, e->len, false)) {
        toast("Could not save %s", e->path);
        return;
    }
    e->modified = false;
    toast("Saved %s", e->path);
}
static void ed_draw(Win *w) {
    struct editor *e = w->data;
    Surf *s = &w->s;
    int rows = (w->h - 48) / 18, cols = (w->w - 60) / 8, line = 0, col = e->pos - line_start(e, e->pos), total = 1, cur = 0;
    for (int i = 0; i < e->len; i++)
        if (e->buf[i] == '\n') total++, cur += i < e->pos;
    static int last_pos;
    e->top += w->wheel * 3;
    if (e->pos != last_pos) { // follow the cursor only when it moves
        e->top = CLAMP(e->top, cur - rows + 1, cur);
        last_pos = e->pos;
    }
    e->top = CLAMP(e->top, 0, MAX(0, total - rows));
    e->left = CLAMP(e->left, col - cols + 1, col);
    fill(s, 0, 0, w->w, w->h, C_BG);
    fill(s, 0, 0, w->w, 38, C_PANEL);
    if (ui_button(w, 8, 5, "Save", e->modified)) ed_save(w);
    textf(s, &F_TEXT, 90, 10, C_DIM, "line %d, column %d   Ctrl-S saves", cur + 1, col + 1);
    for (int p = 0; p <= e->len && line < e->top + rows; line++) {
        int end = line_end(e, p), y = 44 + (line - e->top) * 18;
        if (line >= e->top) {
            if (line == cur) fill(s, 0, y, w->w, 18, C_PANEL);
            textf(s, &F_TEXT, 6, y, C_EDGE, "%4d", line + 1);
            if (w->clicked && ui_hover(w, 40, y, w->w - 40, 18))
                e->pos = last_pos = MIN(end, p + MAX(0, (w->mx - 48 + 4) / 8 + e->left)), w->dirty = true;
            const char *q = e->buf + p;
            for (int c = 0; q < e->buf + end; c++) {
                int g = utf8_glyph(&q);
                if (c >= e->left && c < e->left + cols) draw_glyph(s, &F_TEXT, 48 + (c - e->left) * 8, y, g, C_TEXT);
            }
            if (line == cur) fill(s, 47 + (col - e->left) * 8, y, 2, 18, C_ACCENT);
        }
        p = end + 1;
    }
}
static void ed_key(Win *w, int k) {
    struct editor *e = w->data;
    int start = line_start(e, e->pos), col = e->pos - start;
    if (k == (K_CTRL | 's')) ed_save(w);
    else if (k == K_LEFT) e->pos = MAX(0, e->pos - 1);
    else if (k == K_RIGHT) e->pos = MIN(e->len, e->pos + 1);
    else if (k == K_HOME) e->pos = start;
    else if (k == K_END) e->pos = line_end(e, e->pos);
    else if (k == K_UP || k == K_PGUP)
        for (int i = k == K_UP ? 1 : 15; i && start; i--) {
            start = line_start(e, start - 1);
            e->pos = MIN(start + col, line_end(e, start));
        }
    else if (k == K_DOWN || k == K_PGDN)
        for (int i = k == K_DOWN ? 1 : 15; i && line_end(e, e->pos) < e->len; i--) {
            start = line_end(e, e->pos) + 1;
            e->pos = MIN(start + col, line_end(e, start));
        }
    else if ((k == '\b' && e->pos) || (k == K_DEL && e->pos < e->len)) {
        if (k == '\b') e->pos--;
        memmove(e->buf + e->pos, e->buf + e->pos + 1, e->len-- - e->pos);
        e->modified = true;
    } else if (k == '\n' || k == '\t' || (k >= 32 && k < 127)) {
        int n = k == '\t' ? 4 : 1;
        if (e->len + n + 1 > e->cap) e->buf = krealloc(e->buf, e->cap = e->cap * 2 + 8);
        memmove(e->buf + e->pos + n, e->buf + e->pos, e->len - e->pos + 1);
        memset(e->buf + e->pos, k == '\t' ? ' ' : k, n);
        e->pos += n;
        e->len += n;
        e->modified = true;
    }
    ed_title(w);
}
static void ed_closed(Win *w) {
    struct editor *e = w->data;
    kfree(e->buf);
    kfree(e);
}
void open_editor(struct node *n) {
    Win *w = win_new("edit", "", 680, 460, ed_draw);
    if (!w) return;
    struct editor *e = kmalloc(sizeof *e);
    u32 len;
    fs_path(n, e->path, sizeof e->path);
    e->buf = fs_read(n, &len);
    e->len = len;
    e->cap = len + 1;
    w->data = e;
    w->key = ed_key;
    w->closed = ed_closed;
    ed_title(w);
}
