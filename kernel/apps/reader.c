// Document reader: one file, or a directory of them with a list.
#include "os.h"

struct reader {
    struct node *dir;
    int sel, scroll, list_scroll, height;
    char *text;
    struct md_index index;
    char (*titles)[64];
    int count;
};
static void load(struct reader *r, struct node *n) {
    kfree(r->text);
    r->text = fs_read(n, NULL);
    r->scroll = 0;
    r->index.width = 0;
}
static void reader_draw(Win *w) {
    struct reader *r = w->data;
    Surf *s = &w->s;
    int x = 0, y = 0;
    fill(s, 0, 0, w->w, w->h, C_BG);
    w->anim_ms = 0;
    if (r->dir) {
        bool wide = w->w >= 620;
        int lw = wide ? 262 : w->w, lh = wide ? w->h : MIN(r->count * 28 + 8, w->h / 3), cols = (lw - 26) / 8;
        fill(s, 0, 0, lw, lh, C_PANEL);
        if (ui_hover(w, 0, 0, lw, lh)) r->list_scroll += w->wheel * 40;
        r->list_scroll = ui_scroll(w, 1, lw - 8, 4, 5, lh - 8, r->list_scroll, r->count * 28 + 8);
        clip_set(s, 0, 0, lw, lh);
        for (int i = 0; i < r->count; i++) {
            char name[64];
            strlcpy(name, r->titles[i], 64);
            if (strlen(name) > cols) strlcpy(name + cols - 1, "…", 4);
            int ry = 4 + i * 28 - r->list_scroll;
            if (ui_row(w, 0, ry, lw - 10, 28, i == r->sel) && w->my < lh && i != r->sel) {
                w->clicked = false;
                r->sel = i;
                load(r, r->dir->kids[i]);
            }
            text(s, &F_TEXT, 14, ry + 5, name, i == r->sel ? C_WHITE : C_TEXT);
        }
        clip_reset(s);
        if (wide) x = lw;
        else y = lh;
    }
    if (!r->text) return;
    int vh = w->h - y, pad = w->w - x > 500 ? 28 : 14, tw = MIN(w->w - x - 2 * pad - 6, 760);
    if (ui_hover(w, x, y, w->w - x, vh)) r->scroll += w->wheel * 60;
    r->scroll = ui_scroll(w, 2, w->w - 10, y + 4, 6, vh - 22, r->scroll, MAX(0, r->height - 22));
    clip_set(s, x, y, w->w - x - 14, vh);
    int bottom = ui_markdown(w, &r->index, r->text, x + pad, y + 20 - r->scroll, tw);
    clip_reset(s);
    // Dragging the page scrolls it, which is all a touch screen can do.
    static int grab;
    if (w->clicked && !w->active && ui_hover(w, x, y, w->w - x - 14, vh)) w->active = 3, grab = w->my;
    if (w->active == 3 && w->my != grab) r->scroll += grab - w->my, grab = w->my, w->dirty = true;
    int height = bottom + r->scroll - y + 24;
    if (height != r->height) r->height = height, w->dirty = true;
}
static void reader_key(Win *w, int k) {
    struct reader *r = w->data;
    if (k == K_DOWN) r->scroll += 40;
    if (k == K_UP) r->scroll -= 40;
    if (k == K_PGDN || k == ' ') r->scroll += w->h - 80;
    if (k == K_PGUP) r->scroll -= w->h - 80;
    if (k == K_HOME) r->scroll = 0;
    if (k == K_END) r->scroll = r->height;
    if (k == '\033') w->closing = true;
    int step = k == K_RIGHT ? 1 : k == K_LEFT ? -1 : 0;
    if (r->dir && step && r->sel + step >= 0 && r->sel + step < r->count) {
        r->sel += step;
        load(r, r->dir->kids[r->sel]);
    }
}
static void reader_closed(Win *w) {
    struct reader *r = w->data;
    kfree(r->text);
    kfree(r->titles);
    kfree(r);
}
void open_reader(const char *path, const char *app, const char *slug) {
    struct node *n = fs_find(NULL, path);
    if (!n || (n->dir && !n->nkids)) {
        toast("%s is gone. Reboot to get it back.", path);
        return;
    }
    Win *w = win_new(app, n->dir ? "" : n->name, n->dir ? 960 : 580,
                     back.w > 800 ? 560 : back.h - 250, reader_draw);
    if (!w) return;
    struct reader *r = kmalloc(sizeof *r);
    w->data = r;
    w->key = reader_key;
    w->closed = reader_closed;
    if (!n->dir) {
        load(r, n);
        return;
    }
    r->dir = n;
    r->count = n->nkids;
    r->titles = kmalloc(r->count * sizeof *r->titles);
    r->sel = 0;
    for (int i = 0; i < r->count; i++) {
        struct node *f = n->kids[i];
        fs_load(f);
        const char *d = (const char *)f->data;
        int len = 0, max = MIN((int)f->size, 63);
        if (d && f->size > 2 && d[0] == '#') { // the list shows each document's heading
            for (; len + 2 < max && d[len + 2] != '\n'; len++) r->titles[i][len] = d[len + 2];
        } else
            strlcpy(r->titles[i], f->name, 64);
        // Long series titles differ at the end, so drop the shared front.
        if (starts(r->titles[i], "The Making of ")) memmove(r->titles[i], r->titles[i] + 14, 50);
        if (slug && strstr(f->name, slug)) r->sel = i;
    }
    load(r, n->kids[r->sel]);
}
void open_file(struct node *n) {
    char p[256];
    fs_path(n, p, sizeof p);
    int len = strlen(p);
    if (len > 3 && !strcmp(p + len - 3, ".md")) open_reader(p, "read", NULL);
    else if (starts(p, "/usr/share/img/")) toast("Images open inside the documents that use them.");
    else if (n->gen) toast("%s is generated; use cat.", p);
    else open_editor(n);
}
