// Text editor.
#include "os.h"

struct change { int pos, ndel, nins; bool with_next; char *text; }; // text: what was removed, then what came instead
struct editor {
    char path[256];
    char *buf;
    int len, cap, pos, mark, top, left, want; // mark: other end of the selection; want: column to keep when moving up and down
    int saved; // number of changes at the last save, -1: never again
    bool follow, finding, code;
    struct change *undo;
    int nundo, ndone, undo_cap; // ndone: changes in effect; those after it can be redone
    u32 last_edit;
    struct field find;
};
#define GUTTER 48
#define HEAD 38
static int line_start(struct editor *e, int p) { while (p > 0 && e->buf[p - 1] != '\n') p--; return p; }
static int line_end(struct editor *e, int p) { while (p < e->len && e->buf[p] != '\n') p++; return p; }
static int left_of(struct editor *e, int p) { do p--; while (p > 0 && (e->buf[p] & 0xc0) == 0x80); return MAX(p, 0); }
static int right_of(struct editor *e, int p) { do p++; while (p < e->len && (e->buf[p] & 0xc0) == 0x80); return MIN(p, e->len); }
static int column(struct editor *e, int p) { int c = 0; for (int i = line_start(e, p); i < p; i++) c += (e->buf[i] & 0xc0) != 0x80; return c; }
static int at_column(struct editor *e, int start, int col) { int p = start; while (col-- > 0 && p < e->len && e->buf[p] != '\n') p = right_of(e, p); return p; }
static bool word(char c) { return (c >= '0' && c <= '9') || ((c | 32) >= 'a' && (c | 32) <= 'z') || c == '_' || c & 0x80; }
static bool modified(struct editor *e) { return e->ndone != e->saved; }
static void title(Win *w) {
    struct editor *e = w->data;
    char now[sizeof w->title];
    snprintf(now, sizeof now, "%s%s", e->path, modified(e) ? " *" : "");
    if (!strcmp(now, w->title)) return;
    strlcpy(w->title, now, sizeof w->title);
    damage_title(w);
}

// ---- changes ---------------------------------------------------------------------------
static bool splice(struct editor *e, int pos, int ndel, const char *ins, int nins) {
    if (e->len - ndel + nins + 1 > e->cap) {
        int cap = (e->len + nins) * 3 / 2 + 64;
        char *b = kmalloc_try(cap);
        if (!b) { toast("There is not enough memory for that."); return false; }
        memcpy(b, e->buf, e->len);
        kfree(e->buf);
        e->buf = b;
        e->cap = cap;
    }
    memmove(e->buf + pos + nins, e->buf + pos + ndel, e->len - pos - ndel);
    memcpy(e->buf + pos, ins, nins);
    e->len += nins - ndel;
    e->buf[e->len] = 0;
    return true;
}
static void forget_from(struct editor *e, int n) {
    while (e->nundo > n) kfree(e->undo[--e->nundo].text);
    if (e->saved > n) e->saved = -1;
}
static void edit(struct editor *e, int pos, int ndel, const char *ins, int nins) {
    if (!ndel && !nins) return;
    forget_from(e, e->ndone);
    struct change *last = e->ndone ? &e->undo[e->ndone - 1] : NULL;
    bool typing = nins == 1 && !ndel && *ins != '\n' && last && !last->ndel && last->pos + last->nins == pos && ticks_ms - e->last_edit < 1500 &&
                  last->nins < 200 && e->saved != e->ndone && !(last->text[last->nins - 1] == ' ' && *ins != ' ');
    e->last_edit = ticks_ms;
    if (typing) {
        last->text = krealloc(last->text, last->nins + 1);
        last->text[last->nins++] = *ins;
    } else {
        if (e->nundo == e->undo_cap) e->undo = krealloc(e->undo, (e->undo_cap = e->undo_cap * 2 + 32) * sizeof *e->undo);
        struct change *c = &e->undo[e->nundo++];
        *c = (struct change){pos, ndel, nins, false, kmalloc(ndel + nins + 1)};
        memcpy(c->text, e->buf + pos, ndel);
        memcpy(c->text + ndel, ins, nins);
        e->ndone = e->nundo;
    }
    if (!splice(e, pos, ndel, ins, nins)) { forget_from(e, --e->ndone); return; }
    e->pos = e->mark = pos + nins;
}
static void undo(struct editor *e, bool redo) {
    if (redo ? e->ndone == e->nundo : !e->ndone) return;
    struct change *c = &e->undo[redo ? e->ndone++ : --e->ndone];
    if (redo) splice(e, c->pos, c->ndel, c->text + c->ndel, c->nins), e->mark = c->pos, e->pos = c->pos + c->nins;
    else splice(e, c->pos, c->nins, c->text, c->ndel), e->mark = c->pos, e->pos = c->pos + c->ndel;
    e->mark = e->pos;
    e->last_edit = 0;
}
static int from(struct editor *e) { return MIN(e->pos, e->mark); }
static int to(struct editor *e) { return MAX(e->pos, e->mark); }
static void replace(struct editor *e, const char *s, int n) { edit(e, from(e), to(e) - from(e), s, n); }
static void save(Win *w) {
    struct editor *e = w->data;
    struct node *n = fs_create(NULL, e->path, false);
    if (!n || !fs_write(n, e->buf, e->len, false)) { toast("Could not save %s", e->path); return; }
    e->saved = e->ndone;
    toast("Saved %s", e->path);
}
static void run(Win *w) { // compiles and runs a C program in a terminal
    struct editor *e = w->data;
    char cmd[600] = "cc -run '";
    int n = strlen(cmd);
    if (modified(e)) save(w);
    for (const char *p = e->path; *p && n < (int)sizeof cmd - 6; p++)
        if (*p == '\'') memcpy(cmd + n, "'\\''", 4), n += 4;
        else cmd[n++] = *p;
    strlcpy(cmd + n, "'", sizeof cmd - n);
    term_open(80, 24, cmd);
}
static void find_next(struct editor *e) {
    int n = strlen(e->find.s);
    if (!n) return;
    for (int i = 0, p = to(e); i <= e->len; i++, p++) { // from here on, and around
        if (p + n > e->len) p = 0;
        int k = 0;
        while (k < n && p + k < e->len && ((e->buf[p + k] ^ e->find.s[k]) & (((e->buf[p + k] | 32) >= 'a' && (e->buf[p + k] | 32) <= 'z') ? ~32 : ~0)) == 0) k++;
        if (k == n) { e->mark = p; e->pos = p + n; e->follow = true; return; }
    }
    toast("Not found: %s", e->find.s);
}

// ---- the window ---------------------------------------------------------------------------
static void draw(Win *w) {
    struct editor *e = w->data;
    Surf *s = &w->s;
    int foot = e->finding ? 40 : 0, rows = MAX(1, (w->h - HEAD - 10 - foot) / 18), cols = MAX(8, (w->w - GUTTER - 20) / 8), total = 1, cur = 0, col = column(e, e->pos);
    for (int i = 0; i < e->len; i++) if (e->buf[i] == '\n') total++, cur += i < e->pos;
    e->top += w->wheel * 3;
    if (e->follow) {
        e->top = CLAMP(e->top, cur - rows + 1, cur);
        e->left = CLAMP(e->left, col - cols + 1, col);
        e->follow = false;
    }
    fill(s, 0, 0, w->w, w->h, C_BG);
    e->top = ui_scroll(w, 1, w->w - 10, HEAD + 6, 6, rows * 18, MIN(e->top, MAX(0, total - rows)) * 18, total * 18) / 18;
    e->top = CLAMP(e->top, 0, MAX(0, total - rows));
    fill(s, 0, 0, w->w, HEAD, C_PANEL);
    int x = 8;
    if (ui_button(w, x, 5, "Save", modified(e))) save(w);
    x += ui_button_w("Save") + 6;
    if (ui_button(w, x, 5, "Undo", false)) undo(e, false), e->follow = w->dirty = true;
    x += ui_button_w("Undo") + 6;
    if (ui_button(w, x, 5, "Find", e->finding)) e->finding = !e->finding, w->dirty = true;
    x += ui_button_w("Find") + 14;
    if (e->code && e->path[strlen(e->path) - 1] == 'c') {
        x -= 8;
        if (ui_button(w, x, 5, "Run", false)) { run(w); return; }
        x += ui_button_w("Run") + 14;
    }
    int sel = to(e) - from(e);
    if (sel) textf(s, &F_TEXT, x, 10, C_DIM, "%d selected", sel);
    else textf(s, &F_TEXT, x, 10, C_DIM, "line %d, column %d", cur + 1, col + 1);

    int p = 0;
    for (int l = 0; l < e->top; l++) p = line_end(e, p) + 1;
    int mouse = -1, last = p;
    for (int l = e->top; l < e->top + rows && p <= e->len; l++) {
        int end = line_end(e, p), y = HEAD + 6 + (l - e->top) * 18, c = 0;
        u32 colors[256];
        if (e->code) code_colors(e->buf + p, colors, LEN(colors));
        if (l == cur && !sel) fill(s, 0, y, w->w - 14, 18, C_PANEL);
        textf(s, &F_TEXT, 6, y, l == cur ? C_DIM : C_EDGE, "%4d", l + 1);
        if (w->my >= y && w->my < y + 18) mouse = at_column(e, p, MAX(0, (w->mx - GUTTER + 4) / 8 + e->left));
        for (const char *q = e->buf + p; q <= e->buf + end; c++) {
            int i = q - e->buf, cx = GUTTER + (c - e->left) * 8;
            bool in = c >= e->left && c < e->left + cols;
            if (in && i >= from(e) && i < to(e)) fill(s, cx, y, 8, 18, C_ACCENT_DIM);
            if (i == e->pos && in) fill(s, cx - 1, y, 2, 18, C_ACCENT);
            if (i == end) break;
            int g = utf8_glyph(&q);
            if (in) draw_glyph(s, &F_TEXT, cx, y, g, e->code && c < LEN(colors) ? colors[c] : C_TEXT);
        }
        last = end;
        p = end + 1;
    }
    if (w->active == 2 || (w->clicked && !w->active && w->my >= HEAD && w->my < w->h - foot && w->mx < w->w - 14)) { // select with the mouse
        if (mouse < 0) mouse = w->my < HEAD ? line_start(e, MAX(0, line_start(e, from(e)) - 1)) : last;
        if (w->my < HEAD || w->my > w->h - foot) e->follow = true;
        static u32 clicked_at;
        if (w->clicked) {
            if (ticks_ms - clicked_at < 350 && e->pos == mouse) { // a double click takes the word
                e->mark = e->pos = mouse;
                while (e->mark > 0 && word(e->buf[e->mark - 1])) e->mark--;
                while (e->pos < e->len && word(e->buf[e->pos])) e->pos++;
                w->active = 3;
            } else e->pos = e->mark = mouse, w->active = 2;
            clicked_at = ticks_ms;
        } else e->pos = mouse;
        e->want = column(e, e->pos);
        w->dirty = true;
    }
    if (e->finding) {
        int y = w->h - 40, bw = ui_button_w("Next");
        fill(s, 0, y, w->w, 40, C_PANEL);
        ui_field(w, 8, y + 6, MIN(320, w->w - bw - 30), &e->find, true);
        if (ui_button(w, MIN(320, w->w - bw - 30) + 16, y + 6, "Next", true)) find_next(e), w->dirty = true;
    }
    title(w);
}
static void copy(struct editor *e) { if (e->pos != e->mark) clipboard_set(e->buf + from(e), to(e) - from(e)); }
static void key(Win *w, int k) {
    struct editor *e = w->data;
    bool shift = k & K_SHIFT, moved = true;
    k &= ~K_SHIFT;
    e->follow = true;
    if (e->finding && k != (K_CTRL | 's')) {
        if (k == '\n') find_next(e);
        else if (k == '\033' || k == (K_CTRL | 'f')) e->finding = false;
        else field_key(&e->find, k);
        return;
    }
    int start = line_start(e, e->pos), p = e->pos, sel = to(e) - from(e);
    switch (k) {
    case K_LEFT: p = sel && !shift ? from(e) : left_of(e, p); break;
    case K_RIGHT: p = sel && !shift ? to(e) : right_of(e, p); break;
    case K_HOME: { int text = start; while (e->buf[text] == ' ') text++; p = p == text ? start : text; break; } // the text first, then the edge
    case K_END: p = line_end(e, p); break;
    case K_CTRL | K_HOME: p = 0; break;
    case K_CTRL | K_END: p = e->len; break;
    case K_CTRL | K_LEFT: while (p > 0 && !word(e->buf[p - 1])) p--; while (p > 0 && word(e->buf[p - 1])) p--; break;
    case K_CTRL | K_RIGHT: while (p < e->len && !word(e->buf[p])) p++; while (p < e->len && word(e->buf[p])) p++; break;
    case K_UP: case K_PGUP: case K_DOWN: case K_PGDN:
        for (int i = k == K_UP || k == K_DOWN ? 1 : MAX(1, (w->h - 60) / 18 - 1); i--;) {
            if (k == K_UP || k == K_PGUP) { if (!start) { p = 0; break; } start = line_start(e, start - 1); }
            else { int end = line_end(e, start); if (end == e->len) { p = e->len; break; } start = end + 1; }
            p = at_column(e, start, e->want);
        }
        e->pos = p;
        if (!shift) e->mark = p;
        return;
    default: moved = false;
    }
    if (moved) {
        e->pos = p;
        if (!shift) e->mark = p;
        e->want = column(e, p);
        e->last_edit = 0;
        return;
    }
    if (k == (K_CTRL | 's')) save(w);
    else if (k == K_F5 && e->code) run(w);
    else if (k == (K_CTRL | 'a')) e->mark = 0, e->pos = e->len, e->follow = false;
    else if (k == (K_CTRL | 'c')) copy(e);
    else if (k == (K_CTRL | 'x')) copy(e), replace(e, "", 0);
    else if (k == (K_CTRL | 'v')) replace(e, clipboard_get(), strlen(clipboard_get()));
    else if (k == (K_CTRL | 'z')) undo(e, false);
    else if (k == (K_CTRL | 'y')) undo(e, true);
    else if (k == (K_CTRL | 'f')) {
        e->finding = true;
        if (sel && sel < 100) { char b[101]; memcpy(b, e->buf + from(e), sel); b[sel] = 0; field_set(&e->find, b); }
        else field_set(&e->find, e->find.s);
    } else if (k == (K_CTRL | 'g')) find_next(e);
    else if (k == '\b' || k == K_DEL) {
        if (sel) replace(e, "", 0);
        else if (k == '\b' && p) {
            int q = left_of(e, p); // four spaces of indentation go together
            if (p - start >= 4 && (p - start) % 4 == 0 && !strncmp(e->buf + p - 4, "    ", 4)) { bool blank = true; for (int i = start; i < p; i++) blank &= e->buf[i] == ' '; if (blank) q = p - 4; }
            edit(e, q, p - q, "", 0);
        } else if (k == K_DEL && p < e->len) edit(e, p, right_of(e, p) - p, "", 0), e->pos = e->mark = p;
    } else if (k == '\n') { // keeps the indentation
        char b[82] = "\n";
        int n = 1;
        for (int i = line_start(e, from(e)); i < from(e) && e->buf[i] == ' ' && n < 80; i++) b[n++] = ' ';
        replace(e, b, n);
    } else if (k == '\t') replace(e, "    ", 4 - column(e, from(e)) % 4);
    else if (k >= 32 && k < 127) { char c = k; replace(e, &c, 1); }
    e->want = column(e, e->pos);
}
static void m_cut(Win *w) { struct editor *e = w->data; copy(e); replace(e, "", 0); }
static void m_copy(Win *w) { copy(w->data); }
static void m_paste(Win *w) { replace(w->data, clipboard_get(), strlen(clipboard_get())); }
static void m_all(Win *w) { struct editor *e = w->data; e->mark = 0; e->pos = e->len; }
static void m_undo(Win *w) { undo(w->data, false); }
static void m_redo(Win *w) { undo(w->data, true); }
static void context(Win *w) {
    struct editor *e = w->data;
    bool none = e->pos == e->mark;
    const struct menu_item items[] = {{"Undo", m_undo, !e->ndone}, {"Redo", m_redo, e->ndone == e->nundo}, {NULL, NULL, false},
        {"Cut", m_cut, none}, {"Copy", m_copy, none}, {"Paste", m_paste, !*clipboard_get()}, {"Select all", m_all, false}};
    menu_open(items, LEN(items), w);
}
static void closed(Win *w) {
    struct editor *e = w->data;
    if (modified(e)) { // never lose what was typed
        char p[270];
        snprintf(p, sizeof p, "%s~", e->path);
        struct node *n = fs_create(NULL, p, false);
        if (n && fs_write(n, e->buf, e->len, false)) toast("Unsaved changes are in %s", p);
    }
    forget_from(e, 0);
    kfree(e->undo);
    kfree(e->buf);
    kfree(e);
}
void open_editor(struct node *n) {
    char path[256];
    fs_path(n, path, sizeof path);
    for (int i = 0; i < nwins; i++) if (wins[i]->draw == draw && !strcmp(((struct editor *)wins[i]->data)->path, path)) { win_focus(wins[i]); return; }
    Win *w = win_new("edit", "", 680, 460, draw);
    if (!w) return;
    struct editor *e = kmalloc(sizeof *e);
    u32 len;
    strlcpy(e->path, path, sizeof e->path);
    e->buf = fs_read(n, &len);
    e->len = len;
    e->cap = len + 1;
    int l = strlen(path);
    e->code = l > 2 && (!strcmp(path + l - 2, ".c") || !strcmp(path + l - 2, ".h"));
    w->data = e;
    w->key = key;
    w->closed = closed;
    w->context = context;
    w->shift_keys = w->keep_selection = true;
    title(w);
}
