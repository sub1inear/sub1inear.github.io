// File manager, and what every part of the desktop does with files.
#include "os.h"

#define TRASH HOME "/.trash"
static bool ends(const char *s, const char *tail) {
    int n = strlen(s), k = strlen(tail);
    return n > k && !strcmp(s + n - k, tail);
}
static void launcher(struct node *n, const char *what, char *b, int cap) { // a line of an .app file
    char *text = fs_read(n, NULL), *p = text;
    int k = strlen(what);
    *b = 0;
    while (*p) {
        if (starts(p, what) && p[k] == ' ') {
            for (p += k + 1; *p && *p != '\n' && cap > 1; cap--) *b++ = *p++;
            *b = 0;
            break;
        }
        while (*p && *p != '\n') p++;
        if (*p) p++;
    }
    kfree(text);
}
void file_glyph(struct node *n, char *b, int cap) {
    const char *g = "··";
    if (n->dir) g = "/";
    else if (ends(n->name, ".app")) { launcher(n, "icon", b, cap); if (*b && text_cols(b) <= 3) return; g = "×"; }
    else if (ends(n->name, ".md") || ends(n->name, ".txt")) g = "Aa";
    else if (ends(n->name, ".bmp")) g = "▒";
    else if (music_file(n)) g = "♪";
    else if (ends(n->name, ".sh")) g = "$";
    else if (ends(n->name, ".c") || ends(n->name, ".h")) g = "C";
    else if (fs_load(n) && n->size > 4 && !memcmp(n->data, "\177ELF", 4)) g = ">";
    strlcpy(b, g, cap);
}
void file_label(struct node *n, char *b, int cap) {
    strlcpy(b, n->name, cap);
    if (!n->dir && ends(b, ".app")) b[strlen(b) - 4] = 0;
}
static bool protected(struct node *n) { // only what is saved, plus /tmp, may be changed from here
    char p[256];
    fs_path(n, p, sizeof p);
    if ((starts(p, HOME "/") || starts(p, "/tmp/")) && !n->gen) return false;
    toast("%s belongs to the system.", p);
    return true;
}
static void unique(struct node *dir, const char *want, char *b, int cap) { // "a.txt", "a 2.txt"...
    const char *dot = NULL;
    strlcpy(b, want, cap);
    for (const char *p = want + 1; *want && *p; p++) if (*p == '.') dot = p;
    int stem = dot ? dot - want : strlen(want);
    for (int i = 2; fs_child(dir, b); i++) snprintf(b, cap, "%.*s %d%s", MIN(stem, 38 - (dot ? (int)strlen(dot) : 0)), want, i, dot ? dot : "");
}
void file_move_into(struct node *n, struct node *dir) {
    char name[48];
    if (n->parent == dir || protected(n)) return;
    unique(dir, n->name, name, sizeof name);
    if (!fs_move(n, dir, name)) toast("A folder cannot go into itself.");
}
void file_trash(struct node *n) {
    char p[256];
    fs_path(n, p, sizeof p);
    if (protected(n)) return;
    if (starts(p, TRASH "/")) { fs_remove(n); return; }
    if (!strcmp(p, TRASH) || starts(HOME "/Desktop", p)) { toast("%s has to stay.", n->name); return; }
    struct node *trash = fs_create(NULL, TRASH, true);
    if (!trash || !trash->dir) return;
    char label[48];
    file_label(n, label, sizeof label);
    file_move_into(n, trash);
    toast("%s is in the trash.", label);
}
static bool good_name(const char *s) {
    if (*s && !strchr(s, '/') && strcmp(s, ".") && strcmp(s, "..") && strlen(s) < 44) return true;
    toast("That name does not work.");
    return false;
}
static void renamed(const char *path, const char *value) {
    struct node *n = fs_find(NULL, path);
    char name[48];
    if (!n || protected(n) || !good_name(value)) return;
    snprintf(name, sizeof name, "%s%s", value, !n->dir && ends(n->name, ".app") && !ends(value, ".app") ? ".app" : "");
    if (!strcmp(name, n->name)) return;
    if (!fs_move(n, n->parent, name)) toast("There already is a %s.", name);
}
void file_ask_rename(const char *path) {
    struct node *n = fs_find(NULL, path);
    char label[48];
    if (!n || protected(n)) return;
    file_label(n, label, sizeof label);
    ask_text("rename", "New name:", label, path, renamed);
}
static void create(const char *dir, const char *value, bool folder) {
    struct node *d = fs_find(NULL, dir), *n;
    char name[48];
    if (!d || !d->dir || !good_name(value)) return;
    unique(d, value, name, sizeof name);
    if ((n = fs_create(d, name, folder)) && !folder) open_editor(n);
}
static void new_file(const char *dir, const char *value) { create(dir, value, false); }
static void new_folder(const char *dir, const char *value) { create(dir, value, true); }
void file_ask_new(const char *dir, bool folder) {
    if (folder) ask_text("new", "Name of the folder:", "New folder", dir, new_folder);
    else ask_text("new", "Name of the file:", "notes.txt", dir, new_file);
}
void open_file(struct node *n) {
    char p[256], run[128];
    fs_path(n, p, sizeof p);
    if (n->dir) open_files(p);
    else if (ends(p, ".app")) {
        launcher(n, "run", run, sizeof run);
        if (*run) control_host(run);
        else toast("%s does not say what to run.", n->name);
    } else if (ends(p, ".md")) open_reader(p, "read", NULL);
    else if (open_picture(n)) return;
    else if (music_file(n)) open_music_file(n);
    else if (n->gen) toast("%s is generated; use cat.", p);
    else if (fs_load(n) && n->size > 4 && !memcmp(n->data, "\177ELF", 4)) term_open(80, 24, p);
    else open_editor(n);
}

// ---- copying --------------------------------------------------------------------------------
static struct { char path[256]; bool cut; } board;
static bool copy(struct node *n, struct node *dir, const char *name) {
    struct node *c = fs_create(dir, name, n->dir);
    if (!c) return false;
    if (n->dir) {
        for (int i = 0; i < n->nkids; i++) if (!copy(n->kids[i], c, n->kids[i]->name)) return false;
        return true;
    }
    u32 len;
    char *b = fs_read(n, &len);
    bool ok = fs_write(c, b, len, false);
    kfree(b);
    return ok;
}
static void paste(struct node *dir) {
    struct node *n = board.path[0] ? fs_find(NULL, board.path) : NULL;
    char name[48];
    if (!n) return;
    for (struct node *p = dir; p; p = p->parent) if (p == n) { toast("A folder cannot go into itself."); return; }
    if (board.cut) { file_move_into(n, dir); board.path[0] = 0; return; }
    unique(dir, n->name, name, sizeof name);
    if (!copy(n, dir, name)) toast("There is no room for a copy.");
}

// ---- the window --------------------------------------------------------------------------------
struct files { char path[256], sel[48], back[16][256]; int nback, scroll; u32 last_click; bool all; };
static const struct { const char *name, *path; } places[] = {{"Home", HOME}, {"Desktop", HOME "/Desktop"}, {"Blog", HOME "/blog"},
    {"Projects", HOME "/projects"}, {"Trash", TRASH}, {"Temporary", "/tmp"}, {"System", "/"}};
#define SIDE 132
#define ROW 26
static struct node *here(struct files *f) { struct node *n = fs_find(NULL, f->path); return n && n->dir ? n : NULL; }
static struct node *chosen(struct files *f) { struct node *d = here(f); return d && f->sel[0] ? fs_child(d, f->sel) : NULL; }
static void go(Win *w, const char *path, bool remember) {
    struct files *f = w->data;
    if (!strcmp(path, TRASH)) fs_create(NULL, TRASH, true);
    if (remember) {
        if (f->nback == LEN(f->back)) memmove(f->back[0], f->back[1], sizeof f->back - sizeof f->back[0]), f->nback--;
        strlcpy(f->back[f->nback++], f->path, sizeof f->path);
    }
    char copy[256]; // path may be one of ours
    strlcpy(copy, path, sizeof copy);
    strlcpy(f->path, copy, sizeof f->path);
    f->sel[0] = 0;
    f->scroll = 0;
    strlcpy(w->title, f->path, sizeof w->title);
    damage_title(w);
    w->dirty = true;
}
static void go_back(Win *w) { struct files *f = w->data; if (f->nback) go(w, f->back[--f->nback], false); }
static void go_up(Win *w) {
    struct files *f = w->data;
    struct node *n = here(f);
    char p[256];
    if (!n || !n->parent) return;
    fs_path(n->parent, p, sizeof p);
    go(w, p, true);
}
static void activate(Win *w) {
    struct files *f = w->data;
    struct node *n = chosen(f);
    char p[256];
    if (!n) return;
    fs_path(n, p, sizeof p);
    if (n->dir) go(w, p, true);
    else open_file(n);
}
static void size_text(struct node *n, char *b, int cap) {
    if (n->dir) snprintf(b, cap, "%d item%s", n->nkids, n->nkids == 1 ? "" : "s");
    else if (n->size < 10000) snprintf(b, cap, "%u B", n->size);
    else snprintf(b, cap, "%u KiB", n->size / 1024);
}
static void empty_trash(const char *path, const char *value) {
    (void)value;
    struct node *t = fs_find(NULL, path);
    while (t && t->nkids) fs_remove(t->kids[t->nkids - 1]);
}
static void f_draw(Win *w) {
    struct files *f = w->data;
    Surf *s = &w->s;
    struct node *dir = here(f);
    if (!dir) go(w, HOME, false), dir = here(f);
    fill(s, 0, 0, w->w, w->h, C_BG);
    if (!dir) return;
    int side = w->w > 460 ? SIDE : 0, x = side, top = 40;
    fill(s, 0, 0, w->w, top - 1, C_PANEL);
    if (ui_button(w, 6, 5, "←", false)) go_back(w);
    if (ui_button(w, 42, 5, "↑", false)) go_up(w);
    int bx = w->w - 6 - ui_button_w("New folder");
    if (!strcmp(f->path, TRASH)) {
        bx = w->w - 6 - ui_button_w("Empty trash");
        if (ui_button(w, bx, 5, "Empty trash", false) && dir->nkids) ask_confirm("trash", "Delete everything in the trash?", "Delete", TRASH, empty_trash);
    } else if (ui_button(w, bx, 5, "New folder", false)) file_ask_new(f->path, true);
    char path[256];
    int room = (bx - 100) / 8, len = strlen(f->path);
    snprintf(path, sizeof path, "%s%s", len > room ? "…" : "", f->path + (len > room ? len - room + 1 : 0));
    if (room > 4) text(s, &F_TEXT, 90, 10, path, C_TEXT);
    if (side) {
        fill(s, 0, top, side, w->h - top, C_PANEL);
        for (int i = 0; i < LEN(places); i++) {
            bool on = !strcmp(places[i].path, f->path);
            if (ui_row(w, 0, top + 6 + i * 28, side, 28, on) && !on) { go(w, places[i].path, true); return; }
            text(s, &F_TEXT, 16, top + 11 + i * 28, places[i].name, on ? C_WHITE : C_TEXT);
        }
    }
    int count = 0, y = top + 4, view = w->h - top - 28, k = 0;
    for (int i = 0; i < dir->nkids; i++) count += f->all || dir->kids[i]->name[0] != '.';
    if (ui_hover(w, x, top, w->w - x, view)) f->scroll += w->wheel * ROW * 2;
    f->scroll = ui_scroll(w, 1, w->w - 10, top + 4, 6, view - 8, f->scroll, count * ROW + 8);
    clip_set(s, x, top, w->w - x, view);
    bool inside = w->my >= top && w->my < top + view, hit = false;
    struct node *open = NULL;
    for (int pass = 0; pass < 2; pass++) // folders first
        for (int i = 0; i < dir->nkids; i++) {
            struct node *n = dir->kids[i];
            if (n->dir == pass || (!f->all && n->name[0] == '.')) continue;
            int ry = y + k++ * ROW - f->scroll;
            if (ry + ROW < top || ry > top + view) continue;
            bool on = !strcmp(n->name, f->sel);
            if (ui_row(w, x, ry, w->w - x - 14, ROW, on) && inside) {
                hit = true;
                if (on && ticks_ms - f->last_click < 400) open = n;
                strlcpy(f->sel, n->name, sizeof f->sel);
                f->last_click = ticks_ms;
                w->dirty = true;
            }
            char glyph[12], label[48], size[24], when[40];
            struct tm t;
            file_glyph(n, glyph, sizeof glyph);
            file_label(n, label, sizeof label);
            text(s, &F_BOLD, x + 12, ry + 4, glyph, C_ACCENT);
            size_text(n, size, sizeof size);
            to_tm(n->mtime, &t);
            snprintf(when, sizeof when, "%s %2d %d", month_names[t.mon - 1], t.day, t.year);
            int right = w->w - 24;
            if (w->w - x > 420) text(s, &F_TEXT, right - 88, ry + 4, when, C_DIM), right -= 104;
            if (w->w - x > 280) text(s, &F_TEXT, right - text_cols(size) * 8, ry + 4, size, C_DIM), right -= 80;
            int most = (right - x - 48) / 8;
            if ((int)strlen(label) > most && most > 1) strlcpy(label + most - 1, "…", 4);
            text(s, &F_TEXT, x + 44, ry + 4, label, n->dir ? C_WHITE : C_TEXT);
        }
    if (!count) text(s, &F_TEXT, x + 16, top + 14, "Nothing here.", C_DIM);
    clip_reset(s);
    if (w->clicked && inside && !hit && w->mx > x && !w->active) f->sel[0] = 0;
    fill(s, x, w->h - 28, w->w - x, 28, C_BG);
    struct node *n = chosen(f);
    if (n) textf(s, &F_TEXT, x + 12, w->h - 23, C_DIM, "%.30s: right-click for more", n->name);
    else textf(s, &F_TEXT, x + 12, w->h - 23, C_DIM, "%d item%s", count, count == 1 ? "" : "s");
    if (open) activate(w);
}
static void put_on_board(Win *w, bool cut) {
    struct node *n = chosen(w->data);
    if (!n || (cut && protected(n))) return;
    fs_path(n, board.path, sizeof board.path);
    board.cut = cut;
}
static void m_copy(Win *w) { put_on_board(w, false); }
static void m_cut(Win *w) { put_on_board(w, true); }
static void m_paste(Win *w) { struct node *d = here(w->data); if (d && !(starts(d->name, "home") && d->parent == fs_root)) paste(d); }
static void m_edit(Win *w) { struct node *n = chosen(w->data); if (n && !n->dir && !n->gen) open_editor(n); }
static void m_rename(Win *w) {
    struct files *f = w->data;
    char p[320];
    struct node *n = chosen(f);
    if (n) fs_path(n, p, 256), file_ask_rename(p);
}
static void m_trash(Win *w) { struct node *n = chosen(w->data); if (n) file_trash(n); }
static void m_shortcut(Win *w) {
    struct node *n = chosen(w->data), *d = fs_find(NULL, HOME "/Desktop"), *a;
    char p[256], want[48], name[48], b[400];
    if (!n || !d) return;
    fs_path(n, p, sizeof p);
    snprintf(want, sizeof want, "%.38s.app", n->name);
    unique(d, want, name, sizeof name);
    char glyph[12];
    file_glyph(n, glyph, sizeof glyph);
    if ((a = fs_create(d, name, false))) fs_write(a, b, snprintf(b, sizeof b, "run open \"%s\"\nicon %s\n", p, glyph), false);
}
static void m_new_file(Win *w) { file_ask_new(((struct files *)w->data)->path, false); }
static void m_new_folder(Win *w) { file_ask_new(((struct files *)w->data)->path, true); }
static void m_hidden(Win *w) { struct files *f = w->data; f->all = !f->all; w->dirty = true; }
static void m_open(Win *w) { activate(w); }
static void f_menu(Win *w) {
    struct files *f = w->data;
    struct node *n = chosen(f);
    if (n && w->mx > (w->w > 460 ? SIDE : 0)) {
        const struct menu_item items[] = {{"Open", m_open, false}, {"Edit as text", m_edit, n->dir || n->gen}, {"Put on desktop", m_shortcut, false}, {NULL, NULL, false},
            {"Cut", m_cut, false}, {"Copy", m_copy, false}, {"Paste", m_paste, !board.path[0]}, {NULL, NULL, false}, {"Rename", m_rename, false},
            {starts(f->path, TRASH) ? "Delete" : "Move to trash", m_trash, false}};
        menu_open(items, LEN(items), w);
    } else {
        const struct menu_item items[] = {{"New file", m_new_file, false}, {"New folder", m_new_folder, false}, {"Paste", m_paste, !board.path[0]}, {NULL, NULL, false},
            {f->all ? "Hide hidden files" : "Show hidden files", m_hidden, false}};
        menu_open(items, LEN(items), w);
    }
}
static void f_key(Win *w, int k) {
    struct files *f = w->data;
    struct node *dir = here(f), *best = NULL;
    if (!dir) return;
    if (k == '\n') activate(w);
    else if (k == '\b') go_up(w);
    else if (k == K_LEFT) go_back(w);
    else if (k == K_DEL) m_trash(w);
    else if (k == K_F2) m_rename(w);
    else if (k == (K_CTRL | 'c')) m_copy(w);
    else if (k == (K_CTRL | 'x')) m_cut(w);
    else if (k == (K_CTRL | 'v')) m_paste(w);
    else if (k == (K_CTRL | 'h')) m_hidden(w);
    else if (k == K_UP || k == K_DOWN || (k > ' ' && k < 127)) {
        struct node *prev = NULL, *first = NULL, *next = NULL;
        bool seen = false;
        int row = 0, at = 0;
        for (int pass = 0; pass < 2; pass++)
            for (int i = 0; i < dir->nkids; i++) {
                struct node *n = dir->kids[i];
                if (n->dir == pass || (!f->all && n->name[0] == '.')) continue;
                bool on = !strcmp(n->name, f->sel), fits = k > ' ' && k < 127 && (n->name[0] | 32) == (k | 32);
                if (!first && (k > 255 || fits)) first = n;
                if (seen && !next && (k > 255 || fits)) next = n;
                if (on) seen = true;
                else if (!seen) prev = n;
            }
        best = k == K_UP ? (seen ? prev : first) : next ? next : k == K_DOWN && seen ? NULL : first;
        if (!best) return;
        strlcpy(f->sel, best->name, sizeof f->sel);
        for (int pass = 0; pass < 2; pass++)
            for (int i = 0; i < dir->nkids; i++) {
                struct node *n = dir->kids[i];
                if (n->dir == pass || (!f->all && n->name[0] == '.')) continue;
                if (n == best) at = row;
                row++;
            }
        f->scroll = CLAMP(f->scroll, at * ROW - (w->h - 40 - 28 - ROW - 8), at * ROW);
    }
}
static void f_closed(Win *w) { kfree(w->data); }
void open_files(const char *path) {
    Win *w = win_new("files", "", 640, 420, f_draw);
    if (!w) return;
    w->data = kmalloc(sizeof(struct files));
    w->key = f_key;
    w->context = f_menu;
    w->closed = f_closed;
    w->watches = true;
    go(w, path, false);
}
