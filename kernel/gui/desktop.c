// The desktop shows what is in ~/Desktop. A launcher is a small text file:
//   run open term
//   icon >_
// Where icons sit is kept in ~/Desktop/.layout, one "name" or "name|column|row"
// per line. Icons without a place fill the gaps in that order.
#include "os.h"

#define FOLDER HOME "/Desktop"
#define ICON_W 88
#define ICON_H 67
static struct icon { char name[48], label[16], glyph[12]; int col, row; bool placed; } icons[120];
static int nicons, hot = -1, held = -1, cols, rows, at_x, at_y;
static bool moved, wide;
static u32 held_since;
static char target[64]; // what the menu is about

static void cell_xy(int col, int row, int *x, int *y) {
    *x = (wide ? 10 : (back.w - cols * ICON_W) / 2) + col * ICON_W;
    *y = BAR_H + 12 + row * ICON_H;
}
static void damage_icon(int i) {
    int x, y;
    if (i < 0 || i >= nicons) return;
    cell_xy(icons[i].col, icons[i].row, &x, &y);
    damage(x, y, ICON_W, ICON_H);
}
static struct icon *in_cell(int col, int row, struct icon *but) {
    for (int i = 0; i < nicons; i++)
        if (&icons[i] != but && icons[i].placed && icons[i].col == col && icons[i].row == row) return &icons[i];
    return NULL;
}
static void add(struct node *n) {
    if (nicons == LEN(icons) || n->name[0] == '.') return;
    for (int i = 0; i < nicons; i++) if (!strcmp(icons[i].name, n->name)) return;
    struct icon *c = &icons[nicons++];
    memset(c, 0, sizeof *c);
    strlcpy(c->name, n->name, sizeof c->name);
    file_glyph(n, c->glyph, sizeof c->glyph);
    char label[48];
    file_label(n, label, sizeof label);
    strlcpy(c->label, label, 11);
    if (text_cols(label) > 10) strlcpy(c->label + 9, "…", 4);
}
void desktop_refresh(bool always) {
    static u32 seen;
    u32 sum = 1;
    struct node *dir = fs_find(NULL, FOLDER), *layout = dir ? fs_child(dir, ".layout") : NULL;
    for (int i = 0; dir && i < dir->nkids; i++) {
        struct node *n = dir->kids[i];
        for (const char *p = n->name; *p; p++) sum = sum * 31 + *p;
        sum = (sum * 31 + n->mtime) * 31 + n->size;
    }
    if (sum == seen && !always) return;
    seen = sum;
    nicons = 0;
    hot = held = -1;
    wide = back.w > 800;
    cols = MAX(1, (back.w - (wide ? 20 : 8)) / ICON_W);
    rows = MAX(1, (back.h - BAR_H - 16) / ICON_H);
    damage(0, 0, back.w, back.h);
    if (!dir || !dir->dir) return;
    char *text = layout ? fs_read(layout, NULL) : NULL;
    for (char *p = text; p && *p;) {
        char *end = p, *bar;
        while (*end && *end != '\n') end++;
        char stop = *end;
        *end = 0;
        if ((bar = strchr(p, '|'))) *bar++ = 0;
        struct node *n = fs_child(dir, p);
        int before = nicons;
        if (n) add(n);
        if (nicons > before && bar && strchr(bar, '|')) {
            struct icon *c = &icons[before];
            c->col = atoi(bar);
            c->row = atoi(strchr(bar, '|') + 1);
            c->placed = c->col >= 0 && c->row >= 0 && c->col < cols && c->row < rows && !in_cell(c->col, c->row, c);
        }
        p = stop ? end + 1 : end;
    }
    kfree(text);
    for (int i = 0; i < dir->nkids; i++) add(dir->kids[i]);
    for (int i = 0, k = 0; i < nicons; i++) {
        if (icons[i].placed) continue;
        for (;; k++) {
            int c = wide ? k / rows : k % cols, r = wide ? k % rows : k / cols;
            if (in_cell(c, r, NULL)) continue;
            icons[i].col = c;
            icons[i].row = r;
            icons[i].placed = true;
            break;
        }
    }
}
static void save_layout(bool places) {
    int cap = nicons * 64 + 1, n = 0;
    char *b = kmalloc(cap);
    for (int i = 0; i < nicons; i++)
        n += places ? snprintf(b + n, cap - n, "%s|%d|%d\n", icons[i].name, icons[i].col, icons[i].row) : snprintf(b + n, cap - n, "%s\n", icons[i].name);
    struct node *f = fs_create(NULL, FOLDER "/.layout", false);
    if (f) fs_write(f, b, n, false);
    kfree(b);
}
static int icon_at(int px, int py) {
    for (int i = 0; i < nicons; i++) {
        int x, y;
        cell_xy(icons[i].col, icons[i].row, &x, &y);
        if (px >= x && px < x + ICON_W && py >= y && py < y + ICON_H) return i;
    }
    return -1;
}
static struct node *node_of(int i) {
    struct node *dir = fs_find(NULL, FOLDER);
    return dir && i >= 0 && i < nicons ? fs_child(dir, icons[i].name) : NULL;
}

static void draw_icon(struct icon *c, int x, int y, bool lit) {
    int tx = x + (ICON_W - 46) / 2, gw = text_cols(c->glyph) * F_HEAD.w;
    fill_round(&back, tx, y + 4, 46, 42, 9, lit ? C_ACCENT : C_EDGE);
    if (!lit) fill_round(&back, tx + 1, y + 5, 44, 40, 8, C_PANEL);
    text(&back, &F_HEAD, tx + (46 - gw) / 2, y + 12, c->glyph, lit ? C_BG : C_ACCENT);
    int lx = x + (ICON_W - text_cols(c->label) * 8) / 2;
    bool photo = settings.wallpaper[0] == '/'; // it may be light, so the label gets an outline
    for (int i = 0; photo && i < 9; i++) text(&back, &F_TEXT, lx + i % 3 - 1, y + 46 + i / 3, c->label, C_BG);
    text(&back, &F_TEXT, lx, y + 47, c->label, lit || photo ? C_WHITE : 0xb9b8b4);
}
void desktop_draw(void) {
    for (int i = 0; i < nicons; i++) {
        int x, y;
        cell_xy(icons[i].col, icons[i].row, &x, &y);
        if (y + ICON_H < back.y0 || y > back.y1 || x > back.x1 || x + ICON_W < back.x0 || (i == held && moved)) continue;
        draw_icon(&icons[i], x, y, i == hot);
    }
}
void desktop_draw_held(void) { // on top of everything
    if (held >= 0 && moved) draw_icon(&icons[held], at_x - ICON_W / 2, at_y - ICON_H / 2, true);
}

// ---- mouse ------------------------------------------------------------------------------
static void damage_held(void) { damage(at_x - ICON_W / 2, at_y - ICON_H / 2, ICON_W, ICON_H); }
void desktop_hover(int x, int y) { // -1, -1: elsewhere
    int now = x < 0 ? -1 : icon_at(x, y);
    if (held >= 0) {
        if (!moved && ABS(x - at_x) + ABS(y - at_y) < 6) return;
        damage_held();
        if (!moved) damage_icon(held);
        moved = true;
        at_x = x;
        at_y = y;
        damage_held();
    }
    if (now == hot) return;
    damage_icon(hot);
    damage_icon(hot = now);
}
bool desktop_press(int x, int y) {
    held = icon_at(x, y);
    moved = false;
    at_x = x;
    at_y = y;
    held_since = ticks_ms;
    return true;
}
void desktop_release(void) {
    int i = held;
    held_since = 0;
    if (i < 0) return;
    held = -1;
    if (!moved) {
        struct node *n = node_of(i);
        if (n) open_file(n);
        return;
    }
    damage_held();
    damage_icon(i);
    int over = icon_at(at_x, at_y);
    struct node *n = node_of(i), *into = node_of(over);
    if (over >= 0 && over != i && n && into && into->dir) {
        file_move_into(n, into);
        return;
    }
    int col = CLAMP((at_x - (wide ? 10 : (back.w - cols * ICON_W) / 2)) / ICON_W, 0, cols - 1), row = CLAMP((at_y - BAR_H - 12) / ICON_H, 0, rows - 1);
    struct icon *other = in_cell(col, row, &icons[i]);
    if (other) other->col = icons[i].col, other->row = icons[i].row; // change places
    icons[i].col = col;
    icons[i].row = row;
    save_layout(true);
}
static void m_open(Win *w) { (void)w; struct node *n = fs_find(NULL, target); if (n) open_file(n); }
static void m_edit(Win *w) { (void)w; struct node *n = fs_find(NULL, target); if (n && !n->dir) open_editor(n); }
static void m_rename(Win *w) { (void)w; file_ask_rename(target); }
static void m_trash(Win *w) { (void)w; struct node *n = fs_find(NULL, target); if (n) file_trash(n); }
static void m_new_file(Win *w) { (void)w; file_ask_new(FOLDER, false); }
static void m_new_folder(Win *w) { (void)w; file_ask_new(FOLDER, true); }
static void m_term(Win *w) { (void)w; app_open("term"); }
static void m_files(Win *w) { (void)w; open_files(FOLDER); }
static void m_settings(Win *w) { (void)w; app_open("settings"); }
static void m_arrange(Win *w) { (void)w; save_layout(false); }
void desktop_menu(int x, int y) {
    int i = icon_at(x, y);
    held = -1;
    held_since = 0;
    if (i >= 0) {
        snprintf(target, sizeof target, FOLDER "/%s", icons[i].name);
        struct node *n = node_of(i);
        const struct menu_item items[] = {{"Open", m_open, false}, {"Edit as text", m_edit, !n || n->dir}, {NULL, NULL, false},
                                          {"Rename", m_rename, false}, {"Move to trash", m_trash, false}};
        menu_open(items, LEN(items), NULL);
    } else {
        static const struct menu_item items[] = {{"New file", m_new_file, false}, {"New folder", m_new_folder, false}, {NULL, NULL, false},
            {"Open terminal", m_term, false}, {"Open in Files", m_files, false}, {"Arrange icons", m_arrange, false}, {NULL, NULL, false}, {"Settings", m_settings, false}};
        menu_open(items, LEN(items), NULL);
    }
}
void desktop_tick(void) { // holding still is the right button of a touch screen
    if (held_since && !moved && ticks_ms - held_since > 600) desktop_menu(at_x, at_y);
}

// ---- starting over ----------------------------------------------------------------------------
void desktop_start(void) { // the windows a visitor sees first
    app_open("about");
    if (back.w <= 800 || !nwins) return;
    Win *about = wins[nwins - 1];
    win_place(about, back.w - about->w - 28, BAR_H + TITLE_H + 20);
    struct term *t = term_open(70, 19, "neofetch");
    if (t) win_place(t->win, 112, MAX(BAR_H + TITLE_H + 60, back.h - t->win->h - 40));
}
void desktop_reset(void) { // icons, settings and windows; files someone made move to their home
    struct node *dir = fs_find(NULL, FOLDER), *home = fs_find(NULL, HOME), *n;
    for (int i = dir && dir->dir ? dir->nkids - 1 : -1; i >= 0; i--) {
        n = dir->kids[i];
        int len = strlen(n->name);
        if (n->own && !n->system && n->name[0] != '.' && !(len > 4 && !strcmp(n->name + len - 4, ".app"))) file_move_into(n, home);
    }
    fs_restore(FOLDER);
    if ((n = fs_find(NULL, HOME "/.settings"))) fs_remove(n);
    settings_load();
    for (int i = 0; i < nwins; i++) wins[i]->closing = true;
    desktop_restart = true;
}
