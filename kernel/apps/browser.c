// Web browser. The page around the emulator does the fetching (web/browser.js).
// Every load has a number, and the page answers with that number in one of
// these ways:
//   browse --doc N LEN    it put a document in our buffer, and we draw it
//   browse --frame N      it shows the live site, on top of our window
//   browse --blocked N K  the site does not want to be shown there; K pages before it did
//   browse --back N       back was pressed, but the live site has no history left
#include "os.h"

#define STRIP 32
#define TOP 76
#define FOOT 12 // stays free of the page, to resize the window by
#define SLOT (256 << 10)
#define SLOTS 4
enum { START, WAITING, DOCUMENT, FRAME, BLOCKED };
struct tab {
    char url[256], title[48], past[12][256], future[12][256], follow[256], frame[12];
    int npast, nfuture, state, scroll, height;
    u32 load;
    struct field field;
    bool editing, left; // left: a link in the live site led to one that is blocked
    char *doc;
    struct md_index index;
};
struct browser { struct tab *tabs[12]; int n, at; };
static Win *win; // there is only one browser window
static char *inbox;
static u32 loads;
const struct engine engines[] = {
    {"Mwmbl", "os:search?q=", "an open-source engine; results are drawn by this OS"},
    {"Google", "https://www.google.com/search?igu=1&q=", "may ask you to prove you are human"},
    {"Bing", "https://www.bing.com/search?q=", "links open outside this OS"},
    {"Wiby", "https://wiby.me/?q=", "small, old-fashioned web sites"},
    {"Wikipedia", "https://en.wikipedia.org/w/index.php?search=", "articles only"},
};
const int nengines = LEN(engines);
#define BOOKMARKS HOME "/.bookmarks"

static struct browser *B(void) { return win->data; }
static struct tab *T(void) { struct browser *b = B(); return b->tabs[b->at]; }
static void go(struct tab *t, const char *url);

static void sync_embeds(void) { // which live pages exist, and which one shows
    struct browser *b = B();
    int k = 0;
    memset(win->embeds, 0, sizeof win->embeds);
    for (int i = 0; i < b->n; i++) if (b->tabs[i]->state == FRAME) win->embeds[k++] = b->tabs[i]->frame;
    win->embed = T()->state == FRAME ? T()->frame : NULL;
    win->embed_y = TOP;
    win->embed_h = win->h - TOP - FOOT;
    win->dirty = true;
}
static void host_of(const char *url, char *b, int cap) {
    const char *p = strstr(url, "//");
    p = p ? p + 2 : url;
    if (starts(p, "www.")) p += 4;
    int n = 0;
    while (p[n] && p[n] != '/' && p[n] != '?' && n < cap - 1) b[n] = p[n], n++;
    b[n] = 0;
}
static void unescape(const char *s, char *b, int cap) {
    for (; *s && cap > 1; cap--) {
        if (*s == '+') *b++ = ' ', s++;
        else if (*s == '%' && s[1] && s[2]) {
            int v = 0;
            for (int i = 1; i < 3; i++) v = v * 16 + (s[i] <= '9' ? s[i] - '0' : (s[i] | 32) - 'a' + 10);
            *b++ = v >= 32 && v < 127 ? v : '?';
            s += 3;
        } else *b++ = *s++;
    }
    *b = 0;
}
static void retitle(struct tab *t) {
    if (t == T()) strlcpy(win->title, t->title, sizeof win->title), damage_title(win);
    win->dirty = true;
}
static void show(struct tab *t, int state, const char *doc) {
    kfree(t->doc);
    t->doc = NULL;
    if (doc) {
        t->doc = kmalloc(strlen(doc) + 1);
        strlcpy(t->doc, doc, strlen(doc) + 1);
        if (starts(doc, "# ")) { // its heading names the tab
            int n = 0;
            while (doc[n + 2] && doc[n + 2] != '\n' && n < (int)sizeof t->title - 1) t->title[n] = doc[n + 2], n++;
            t->title[n] = 0;
            retitle(t);
        }
    }
    t->state = state;
    t->scroll = 0;
    t->index.width = 0;
    sync_embeds();
}
static char *bookmarks(void) {
    struct node *n = fs_find(NULL, BOOKMARKS);
    return n && !n->dir ? fs_read(n, NULL) : kmalloc(1);
}
static bool bookmarked(const char *url) {
    char *s = bookmarks();
    int n = strlen(url);
    bool y = false;
    for (char *p = s; *p && !y;) {
        y = !strncmp(p, url, n) && p[n] == ' ';
        while (*p && *p != '\n') p++;
        if (*p) p++;
    }
    kfree(s);
    return y;
}
static void toggle_bookmark(struct tab *t) {
    if (t->state == START) return;
    char *s = bookmarks(), line[320];
    int n = strlen(t->url);
    struct node *f = fs_create(NULL, BOOKMARKS, false);
    if (f && bookmarked(t->url)) {
        for (char *p = s; *p;) {
            char *end = p;
            while (*end && *end != '\n') end++;
            if (*end) end++;
            if (!strncmp(p, t->url, n) && p[n] == ' ') { memmove(p, end, strlen(end) + 1); break; }
            p = end;
        }
        fs_write(f, s, strlen(s), false);
    } else if (f) fs_write(f, line, snprintf(line, sizeof line, "%s %s\n", t->url, t->title), true);
    kfree(s);
    win->dirty = true;
}
static void load(struct tab *t, const char *url) {
    char copy[256];
    strlcpy(copy, url, sizeof copy);
    strlcpy(t->url, copy, sizeof t->url);
    t->load = ++loads;
    snprintf(t->frame, sizeof t->frame, "web%u", t->load);
    t->editing = false;
    if (starts(copy, "os:start") || starts(copy, "os:doodle/")) {
        strlcpy(t->title, "New tab", sizeof t->title);
        field_set(&t->field, "");
        t->editing = true;
        retitle(t);
        show(t, START, NULL);
        return;
    }
    bool search = starts(copy, "os:search?q=");
    if (search) unescape(copy + 12, t->title, sizeof t->title);
    else host_of(copy, t->title, sizeof t->title);
    field_set(&t->field, search ? t->title : copy);
    retitle(t);
    if (!host_present) { show(t, DOCUMENT, "# No network\nThe browser works in the web version of this OS.\n"); return; }
    show(t, WAITING, NULL);
    char msg[340];
    snprintf(msg, sizeof msg, "%u %u %u %s", t->load, (u32)inbox + t->load % SLOTS * SLOT, SLOT, copy);
    host_send("web", msg);
}
static void remember(char list[12][256], int *n, const char *url) {
    if (*n == 12) memmove(list, list + 1, 11 * 256), --*n;
    strlcpy(list[(*n)++], url, 256);
}
static void go(struct tab *t, const char *url) {
    if (strcmp(url, t->url)) remember(t->past, &t->npast, t->url), t->nfuture = 0;
    load(t, url);
}
static void step(struct tab *t, bool back) {
    int *n = back ? &t->npast : &t->nfuture;
    char url[256];
    if (!*n) return;
    strlcpy(url, (back ? t->past : t->future)[--*n], sizeof url);
    if (back) remember(t->future, &t->nfuture, t->url);
    else remember(t->past, &t->npast, t->url);
    load(t, url);
}
static void go_back(struct tab *t) { // the page knows about links followed inside a live site
    if (t->state == FRAME) { char b[12]; snprintf(b, sizeof b, "%u", t->load); host_send("webback", b); }
    else step(t, true);
}
// An address as typed: add what is missing, and search for anything else.
static void resolve(const char *s, char *url, int cap) {
    while (*s == ' ') s++;
    bool words = strchr(s, ' ') || !strchr(s, '.');
    if (!*s) strlcpy(url, "os:start", cap);
    else if (starts(s, "https://") || starts(s, "os:")) strlcpy(url, s, cap);
    else if (starts(s, "http://")) snprintf(url, cap, "https://%s", s + 7);
    else if (!words) snprintf(url, cap, "https://%s", s);
    else {
        int n = snprintf(url, cap, "%s", engines[settings.engine].url);
        for (; *s && n < cap - 4; s++) {
            bool plain = (*s >= '0' && *s <= '9') || ((*s | 32) >= 'a' && (*s | 32) <= 'z');
            n += snprintf(url + n, cap - n, plain ? "%c" : "%%%02x", *s);
        }
    }
}

// ---- tabs ----------------------------------------------------------------------------------
static struct tab *new_tab(const char *url) {
    struct browser *b = B();
    if (b->n == LEN(b->tabs)) { toast("Close a tab first."); return NULL; }
    struct tab *t = kmalloc(sizeof *t);
    b->at = b->n;
    b->tabs[b->n++] = t;
    load(t, url);
    return t;
}
static void close_tab(int i) {
    struct browser *b = B();
    if (b->n == 1) { win->closing = true; return; }
    kfree(b->tabs[i]->doc);
    kfree(b->tabs[i]);
    memmove(b->tabs + i, b->tabs + i + 1, (--b->n - i) * sizeof *b->tabs);
    if (b->at > i || b->at == b->n) b->at--;
    retitle(T());
    sync_embeds();
}
static void pick_tab(int i) { B()->at = i; retitle(T()); sync_embeds(); }
void browser_go(const char *s) { // from the outside: a new tab, unless this one is unused
    char url[256];
    if (!win) return;
    resolve(s, url, sizeof url);
    if (T()->state == START) go(T(), url);
    else new_tab(url);
}
void browser_reply(const char *what, u32 number, int len) {
    struct tab *t = NULL;
    for (int i = 0; win && i < B()->n; i++) if (B()->tabs[i]->load == number) t = B()->tabs[i];
    if (!t) return; // closed, or on its way elsewhere
    if (!strcmp(what, "back")) step(t, true);
    else if (!strcmp(what, "blocked") && (t->state == WAITING || t->state == FRAME)) t->left = len > 0, show(t, BLOCKED, NULL);
    else if (t->state != WAITING) return;
    else if (!strcmp(what, "frame")) show(t, FRAME, NULL);
    else if (!strcmp(what, "doc")) {
        char *text = inbox + number % SLOTS * SLOT;
        text[CLAMP(len, 0, SLOT - 1)] = 0;
        show(t, DOCUMENT, text);
    }
}

// ---- menus ------------------------------------------------------------------------------------
static char link_url[256];
static void outside(struct tab *t) {
    if (!starts(t->url, "os:")) open_url(t->url);
    else if (starts(t->url, "os:search?q=")) { char b[300]; snprintf(b, sizeof b, "https://mwmbl.org/?q=%s", t->url + 12); open_url(b); }
}
static void m_new(Win *w) { (void)w; new_tab("os:start"); }
static void m_close(Win *w) { (void)w; close_tab(B()->at); }
static void m_mark(Win *w) { (void)w; toggle_bookmark(T()); }
static void m_edit_marks(Win *w) { (void)w; struct node *n = fs_create(NULL, BOOKMARKS, false); if (n) open_editor(n); }
static void m_outside(Win *w) { (void)w; outside(T()); }
static void m_reload(Win *w) { (void)w; load(T(), T()->url); }
static void m_back(Win *w) { (void)w; go_back(T()); }
static void m_settings(Win *w) { (void)w; open_settings_at("Browser"); }
static void m_link_tab(Win *w) { (void)w; new_tab(link_url); }
static void m_link_out(Win *w) { (void)w; if (!starts(link_url, "os:")) open_url(link_url); }
static void main_menu(void) {
    struct tab *t = T();
    bool start = t->state == START;
    const struct menu_item items[] = {{"New tab", m_new, false}, {"Close tab", m_close, false}, {NULL, NULL, false},
        {bookmarked(t->url) ? "Remove bookmark" : "Bookmark this page", m_mark, start}, {"Edit bookmarks", m_edit_marks, false}, {NULL, NULL, false},
        {"Open in my own browser", m_outside, start}, {"Settings", m_settings, false}};
    menu_open(items, LEN(items), win);
}
static void context(Win *w) {
    struct tab *t = T();
    const char *link = ui_link_at_mouse();
    if (w->my < TOP) return;
    if (link) {
        strlcpy(link_url, link, sizeof link_url);
        const struct menu_item items[] = {{"Open in new tab", m_link_tab, false}, {"Open in my own browser", m_link_out, starts(link, "os:")}};
        menu_open(items, LEN(items), w);
    } else {
        const struct menu_item items[] = {{"Back", m_back, !t->npast}, {"Reload", m_reload, false}, {NULL, NULL, false},
            {bookmarked(t->url) ? "Remove bookmark" : "Bookmark this page", m_mark, t->state == START}, {"Open in my own browser", m_outside, t->state == START}};
        menu_open(items, LEN(items), w);
    }
}

// ---- drawing --------------------------------------------------------------------------------------
static const char *const reload_art[] = {"   xxxx  x", " xx    xxx", "xx     xxx", "x     xxxx", "x         ", "x        x", "xx      xx", " xx    xx ", "   xxxx   "};
static const char *const star_art[] = {"     x     ", "    x x    ", "    x x    ", "xxxxx xxxxx", " x       x ", "  x     x  ", "  x  x  x  ", " x xx xx x ", " xx     xx "},
                  *const star_full[] = {"     x     ", "    xxx    ", "    xxx    ", "xxxxxxxxxxx", " xxxxxxxxx ", "  xxxxxxx  ", "  xxxxxxx  ", " xxxx xxxx ", " xx     xx "};
static bool tool(Win *w, int x, int y, const char *glyph, const char *const *art, int rows, bool on, u32 tint) {
    bool hot = on && ui_hover(w, x, y, 30, 28) && !w->active;
    u32 c = !on ? C_EDGE : tint ? tint : hot ? C_WHITE : C_TEXT;
    if (hot) fill_round(&w->s, x, y, 30, 28, 14, C_RAISED);
    if (glyph) text(&w->s, &F_BOLD, x + 11, y + 5, glyph, c);
    else draw_art(&w->s, art, rows, x + 10, y + 9, 1, c);
    return hot && w->clicked;
}
static void short_text(char *d, const char *s, int cols) {
    int n = 0, i = 0;
    while (s[i] && n < cols - 1) { do i++; while ((s[i] & 0xc0) == 0x80); n++; }
    memcpy(d, s, i);
    strlcpy(d + i, s[i] ? "…" : "", 4);
}
static bool draw_tabs(Win *w) { // true if the tabs changed
    struct browser *b = B();
    Surf *s = &w->s;
    int tw = CLAMP((w->w - 44) / b->n, 24, 190);
    fill(s, 0, 0, w->w, STRIP, C_BG);
    for (int i = 0; i < b->n; i++) {
        int x = 6 + i * tw;
        bool on = i == b->at, hot = ui_hover(w, x, 4, tw - 2, STRIP - 4);
        if (on || hot) fill_tab(s, x, 4, tw - 2, STRIP - 4, 7, on ? C_PANEL : 0x1c1d1f);
        bool room = tw > 60, over = room && ui_hover(w, x + tw - 24, 8, 18, 20);
        char label[64];
        if (tw > 34) short_text(label, b->tabs[i]->title, MIN((tw - (room ? 40 : 18)) / 8, 40)), text(s, &F_TEXT, x + 10, 9, label, on ? C_WHITE : C_DIM);
        if (over) fill_round(s, x + tw - 24, 9, 18, 18, 9, C_EDGE);
        if (room) text(s, &F_TEXT, x + tw - 19, 9, "×", over ? C_WHITE : C_DIM);
        if (hot && w->clicked) {
            w->clicked = false;
            if (over) { close_tab(i); return true; }
            if (!on) { pick_tab(i); return true; }
        }
    }
    int px = 8 + b->n * tw;
    bool hot = ui_hover(w, px, 5, 24, 24);
    if (hot) fill_round(s, px, 5, 24, 24, 12, C_RAISED);
    text(s, &F_BOLD, px + 8, 9, "+", hot ? C_WHITE : C_DIM);
    if (hot && w->clicked) { w->clicked = false; new_tab("os:start"); return true; }
    return false;
}
static bool shortcuts(Win *w, int y) { // bookmarks under the search box
    char *s = bookmarks();
    int per = CLAMP((w->w - 40) / 132, 1, 4), n = 0, k = 0;
    struct { char url[256], name[20]; } *v = kmalloc(8 * sizeof *v);
    for (char *p = s; *p && n < 8;) {
        char *end = p, *sp;
        while (*end && *end != '\n') end++;
        char stop = *end;
        *end = 0;
        if ((sp = strchr(p, ' '))) {
            *sp = 0;
            strlcpy(v[n].url, p, sizeof v->url);
            char label[64];
            short_text(label, sp + 1, 14);
            strlcpy(v[n++].name, label, sizeof v->name);
        }
        p = stop ? end + 1 : end;
    }
    char follow[256] = "";
    for (; k < n; k++) {
        int in_row = MIN(per, n - k / per * per), x = (w->w - in_row * 132) / 2 + k % per * 132, ry = y + k / per * 44;
        if (ry + 36 > w->h) break;
        bool hot = ui_hover(w, x + 4, ry, 124, 36);
        fill_round(&w->s, x + 4, ry, 124, 36, 18, hot ? C_RAISED : C_PANEL);
        text(&w->s, &F_TEXT, x + 4 + (124 - text_cols(v[k].name) * 8) / 2, ry + 9, v[k].name, hot ? C_WHITE : C_TEXT);
        if (hot && w->clicked) strlcpy(follow, v[k].url, sizeof follow);
    }
    kfree(v);
    kfree(s);
    if (*follow) go(T(), follow);
    return *follow;
}
static void search_box(Win *w, struct tab *t, int x, int y, int bw) {
    fill_round(&w->s, x, y, bw, 44, 22, t->editing ? C_ACCENT : C_EDGE);
    fill_round(&w->s, x + 1, y + 1, bw - 2, 42, 21, C_PANEL);
    int room = (bw - 48) / 8, from = MAX(0, t->field.pos - room + 1);
    if (ui_hover(w, x, y, bw, 44) && w->clicked) t->editing = true;
    char b[256];
    strlcpy(b, t->field.s + from, CLAMP(room + 1, 1, 256));
    if (*b) text(&w->s, &F_TEXT, x + 24, y + 13, b, C_TEXT);
    else textf(&w->s, &F_TEXT, x + 24, y + 13, C_DIM, bw > 360 ? "Search with %s or type an address" : "Search or address", engines[settings.engine].name);
    if (t->editing) fill(&w->s, x + 23 + (t->field.pos - from) * 8, y + 12, 2, 20, C_ACCENT);
}
static void draw_blocked(Win *w, struct tab *t) {
    Surf *s = &w->s;
    char host[64], line[200];
    int x = MAX(24, w->w / 2 - 260), y = TOP + 60, width = MIN(w->w - x - 24, 520);
    host_of(t->url, host, 40);
    struct md_index once = {0};
    fill_round(s, x, y, 44, 44, 22, C_RAISED);
    text(s, &F_HEAD, x + 16, y + 9, "×", C_ACCENT);
    if (t->left) snprintf(line, sizeof line, "That link can't open here\nIt left **%s** for a site that can't be shown inside another page, or that didn't answer.\n", host);
    else snprintf(line, sizeof line, "%s can't open here\nIt doesn't allow being shown inside another page, or it didn't answer.\n", host);
    char *body = strchr(line, '\n');
    *body++ = 0;
    text(s, &F_BOLD, x, y + 62, line, C_WHITE);
    int by = ui_markdown(w, &once, body, x, y + 90, width) + 14;
    if (ui_button(w, x, by, t->left ? "Go back" : "Open in my own browser", true)) t->left ? load(t, t->url) : outside(t);
    if (!t->left && ui_button(w, x + ui_button_w("Open in my own browser") + 10, by, "Try again", false)) load(t, t->url);
}
static void draw(Win *w) {
    Surf *s = &w->s;
    fill(s, 0, 0, w->w, w->h, C_BG);
    w->anim_ms = 0;
    if (draw_tabs(w)) { w->dirty = true; return; }
    struct tab *t = T();
    fill(s, 0, STRIP, w->w, TOP - STRIP, C_PANEL);
    int y = STRIP + 8, x = 8;
    if (tool(w, x, y, "←", NULL, 0, t->npast || t->state == FRAME, 0)) { go_back(t); return; }
    if (tool(w, x += 32, y, "→", NULL, 0, t->nfuture, 0)) { step(t, false); return; }
    if (tool(w, x += 32, y, NULL, reload_art, LEN(reload_art), true, 0)) { load(t, t->url); return; }
    if (w->w > 480 && tool(w, x += 32, y, "⌂", NULL, 0, true, 0)) { go(t, "os:start"); return; }
    if (tool(w, w->w - 38, y, "⋮", NULL, 0, true, 0)) main_menu();
    bool marked = t->state != START && bookmarked(t->url);
    if (tool(w, w->w - 70, y, NULL, marked ? star_full : star_art, 9, t->state != START, marked ? C_ACCENT : 0)) toggle_bookmark(t);
    x += 36;
    int fw = w->w - 76 - x;
    if (t->state == START) { // typing goes to the big box
        fill_round(s, x, y, fw, 28, 14, C_BG);
        text(s, &F_TEXT, x + 14, y + 5, "Search or address", C_EDGE);
        if (ui_hover(w, x, y, fw, 28) && w->clicked) t->editing = true;
    } else {
        bool was = t->editing;
        if (ui_hover(w, x, y, fw, 28) && w->clicked) t->editing = true;
        ui_field(w, x, y, fw, &t->field, t->editing);
        if (t->editing && !was) t->field.all = t->field.s[0] != 0, t->field.pos = strlen(t->field.s), w->dirty = true;
    }
    int vh = w->h - TOP;
    if (t->state == FRAME) {
        w->embed_h = vh - FOOT;
        text(s, &F_TEXT, 20, TOP + 20, "Click here to show the page again.", C_DIM); // covered by the page
        return;
    }
    if (t->state == START) {
        int bw = MIN(w->w - 40, 580), bx = (w->w - bw) / 2, by = draw_doodle(w, starts(t->url, "os:doodle/") ? t->url + 10 : "", TOP, vh);
        search_box(w, t, bx, by, bw);
        if (shortcuts(w, by + 68)) w->dirty = true;
        return;
    }
    if (t->state == BLOCKED) { draw_blocked(w, t); return; }
    if (t->state == WAITING) { // a bar that runs along the top
        int run = ticks_ms / 4 % (w->w + 160);
        fill(s, run - 160, TOP, 160, 2, C_ACCENT);
        w->anim_ms = 30;
    }
    if (!t->doc) return;
    int pad = w->w > 500 ? 28 : 14;
    if (ui_hover(w, 0, TOP, w->w, vh)) t->scroll += w->wheel * 60;
    t->scroll = ui_scroll(w, 2, w->w - 10, TOP + 4, 6, vh - 22, t->scroll, MAX(0, t->height - 22));
    clip_set(s, 0, TOP, w->w - 14, vh);
    int bottom = ui_markdown(w, &t->index, t->doc, pad, TOP + 20 - t->scroll, MIN(w->w - 2 * pad - 6, 760));
    clip_reset(s);
    if (*t->follow) {
        char url[256];
        strlcpy(url, t->follow, sizeof url);
        *t->follow = 0;
        go(t, url);
        return;
    }
    static int grab; // dragging scrolls, for touch screens
    if (w->clicked && !w->active && ui_hover(w, 0, TOP, w->w - 14, vh)) w->active = 3, grab = w->my, t->editing = false;
    if (w->active == 3 && w->my != grab) t->scroll += grab - w->my, grab = w->my, w->dirty = true;
    int height = bottom + t->scroll - TOP + 24;
    if (height != t->height) t->height = height, w->dirty = true;
}
static void key(Win *w, int k) {
    struct tab *t = T();
    char url[256];
    if (k == K_DOWN) t->scroll += 40;
    else if (k == K_UP) t->scroll -= 40;
    else if (k == K_PGDN) t->scroll += w->h - 120;
    else if (k == K_PGUP) t->scroll -= w->h - 120;
    else if (k == '\n' && t->editing) { if (t->field.s[0]) resolve(t->field.s, url, sizeof url), go(t, url); }
    else if (k == '\033') { if (t->state != START) field_set(&t->field, t->url), t->editing = false; }
    else if (k == (K_CTRL | 'l')) t->editing = true, t->field.all = t->field.s[0] != 0;
    else if (k == (K_CTRL | 't')) new_tab("os:start");
    else if (k == (K_CTRL | 'w')) close_tab(B()->at);
    else if (k == (K_CTRL | 'r')) load(t, t->url);
    else if (k == (K_CTRL | 'd')) toggle_bookmark(t);
    else if (!t->editing && k == '\b') go_back(t);
    else if (!t->editing && k == ' ') t->scroll += w->h - 120;
    else {
        if (!t->editing && k >= ' ' && k < 127) t->editing = true, field_set(&t->field, "");
        if (t->editing) field_key(&t->field, k);
    }
}
static void resized(Win *w) { w->embed_h = w->h - TOP - FOOT; }
static void closed(Win *w) {
    struct browser *b = w->data;
    win = NULL;
    for (int i = 0; i < b->n; i++) kfree(b->tabs[i]->doc), kfree(b->tabs[i]);
    kfree(b);
}
static void link(Win *w, const char *url) { (void)w; strlcpy(T()->follow, url, sizeof T()->follow); }
void open_browser(void) {
    if (win) { win_focus(win); return; }
    Win *w = win_new("browser", "", 900, back.w > 800 ? 620 : back.h - 200, draw);
    if (!w) return;
    if (!inbox) inbox = kmalloc(SLOT * SLOTS); // kept, as an answer may arrive late
    win = w;
    w->data = kmalloc(sizeof(struct browser));
    w->key = key;
    w->closed = closed;
    w->resized = resized;
    w->link = link;
    w->context = context;
    w->watches = true;
    new_tab("os:start");
}
