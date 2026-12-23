// Web browser. There is no network card, so the web page around the emulator
// does the fetching (web/browser.js). It answers in one of two ways:
//   browse --doc LEN    it put a document in our buffer, and we draw it
//   browse --frame      it can only show the live site, on top of our window
#include "os.h"

#define TOP 44
#define FOOT 28
#define INBOX (256 << 10)
enum { HOME_PAGE, WAITING, DOCUMENT, FRAME };
struct browser {
    char field[256], url[256], past[16][256]; // past: addresses for the back button
    char follow[256];                         // a link was clicked while drawing
    int npast, len, pos, left, state, scroll, height;
    bool editing, all; // all: the next key replaces the whole address
    char *doc;
    struct md_index index;
};
static Win *win;    // there is only one browser window
static char *inbox; // the page writes documents here

static const char home[] =
    "# Browser\n"
    "Type an address above, or a few words to search Wikipedia.\n\n"
    "## Wikipedia, drawn by this OS\n"
    "- [Arduboy](https://en.wikipedia.org/wiki/Arduboy)\n"
    "- [Ray casting](https://en.wikipedia.org/wiki/Ray_casting)\n"
    "- [I2C](https://en.wikipedia.org/wiki/I%C2%B2C)\n"
    "- [Operating system](https://en.wikipedia.org/wiki/Operating_system)\n\n"
    "## Live sites\n"
    "- [xkcd](https://xkcd.com)\n"
    "- [Project Gutenberg](https://www.gutenberg.org)\n"
    "- [Wiby, a search engine for small sites](https://wiby.me)\n"
    "- [example.com](https://example.com)\n\n"
    "Many large sites, such as Google and GitHub, refuse to load inside another page. **New tab** opens those.\n";

static void show(Win *w, int state, const char *doc) {
    struct browser *b = w->data;
    kfree(b->doc);
    b->doc = NULL;
    if (doc) {
        b->doc = kmalloc(strlen(doc) + 1);
        strlcpy(b->doc, doc, strlen(doc) + 1);
    }
    b->state = state;
    b->scroll = 0;
    b->index.width = 0;
    // Two names in turn, so that the page never mistakes a new site for the old.
    static bool turn;
    w->embed = state != FRAME ? NULL : (turn = !turn) ? "web1" : "web2";
    w->dirty = true;
}
static void set_field(struct browser *b, const char *s) {
    strlcpy(b->field, s, sizeof b->field);
    b->len = b->pos = strlen(b->field);
    b->all = true;
}
static void load(Win *w, const char *url) {
    struct browser *b = w->data;
    strlcpy(b->url, url, sizeof b->url);
    set_field(b, url);
    strlcpy(w->title, *url ? strstr(url, "//") + 2 : "", sizeof w->title);
    damage_title(w);
    b->editing = !*url;
    if (!*url) return show(w, HOME_PAGE, home);
    if (!host_present) return show(w, DOCUMENT, "# No network\nThe browser works in the web version of this OS.\n");
    show(w, WAITING, NULL);
    char msg[320];
    snprintf(msg, sizeof msg, "%u %u %s", (u32)inbox, INBOX, url);
    host_send("web", msg);
}
static void visit(Win *w, const char *url) {
    struct browser *b = w->data;
    if (strcmp(url, b->url)) {
        if (b->npast == LEN(b->past)) memmove(b->past, b->past + 1, sizeof b->past - sizeof b->past[0]), b->npast--;
        strlcpy(b->past[b->npast++], b->url, sizeof b->past[0]);
    }
    load(w, url);
}
static void back_one(Win *w) {
    struct browser *b = w->data;
    if (!b->npast) return;
    char url[256];
    strlcpy(url, b->past[--b->npast], sizeof url);
    load(w, url);
}
// An address as typed: add what is missing, and search for anything else.
void browser_go(const char *s) {
    char url[256];
    if (!win) return;
    while (*s == ' ') s++;
    bool words = strchr(s, ' ') || !strchr(s, '.');
    if (!*s) url[0] = 0;
    else if (starts(s, "https://")) strlcpy(url, s, sizeof url);
    else if (starts(s, "http://")) snprintf(url, sizeof url, "https://%s", s + 7);
    else if (!words) snprintf(url, sizeof url, "https://%s", s);
    else {
        int n = snprintf(url, sizeof url, "https://en.wikipedia.org/w/index.php?search=");
        for (; *s && n < (int)sizeof url - 4; s++) {
            bool plain = (*s >= '0' && *s <= '9') || ((*s | 32) >= 'a' && (*s | 32) <= 'z');
            n += snprintf(url + n, sizeof url - n, plain ? "%c" : "%%%02x", *s);
        }
    }
    visit(win, url);
}
void browser_reply(const char *what, int len) {
    if (!win) return;
    struct browser *b = win->data;
    if (!strcmp(what, "back")) back_one(win);
    else if (b->state != WAITING) return;
    else if (!strcmp(what, "frame")) show(win, FRAME, NULL);
    else if (!strcmp(what, "doc")) {
        inbox[CLAMP(len, 0, INBOX - 1)] = 0;
        show(win, DOCUMENT, inbox);
    }
}

static void draw(Win *w) {
    struct browser *b = w->data;
    Surf *s = &w->s;
    int vh = w->h - TOP;
    fill(s, 0, 0, w->w, w->h, C_BG);
    fill(s, 0, 0, w->w, TOP, C_PANEL);
    if (ui_button(w, 8, 8, "←", false)) { // the page knows about links followed inside a live site
        if (b->state == FRAME) host_send("webback", "");
        else back_one(w);
    }
    int tab = ui_button_w("New tab"), fx = 8 + ui_button_w("←") + 8, fw = w->w - fx - tab - 16, cols = (fw - 20) / 8;
    if (ui_button(w, w->w - tab - 8, 8, "New tab", false) && *b->url) open_url(b->url);

    fill_round(s, fx, 8, fw, 28, 5, b->editing ? C_ORANGE : C_RAISED);
    fill_round(s, fx + 1, 9, fw - 2, 26, 4, C_BG);
    if (w->clicked && ui_hover(w, fx, 8, fw, 28)) {
        b->all = !b->editing;
        b->editing = true;
        b->pos = CLAMP(b->left + (w->mx - fx - 10 + 4) / 8, 0, b->len);
    }
    b->left = b->editing ? CLAMP(b->left, MAX(0, b->pos - cols + 1), b->pos) : 0;
    clip_set(s, fx + 8, 8, fw - 16, 28);
    if (b->editing && b->all) fill(s, fx + 10, 12, (b->len - b->left) * 8, 20, C_EDGE);
    if (b->len) text(s, &F_TEXT, fx + 10, 13, b->field + b->left, C_TEXT);
    else text(s, &F_TEXT, fx + 10, 13, "Address or search", C_DIM);
    if (b->editing && !(b->all && b->len)) fill(s, fx + 9 + (b->pos - b->left) * 8, 12, 2, 20, C_ORANGE);
    clip_reset(s);

    if (b->state == FRAME) {
        w->embed_y = TOP;
        w->embed_h = vh - FOOT;
        text(s, &F_TEXT, 20, TOP + 20, "Click here to show the page again.", C_DIM); // covered by the page
        const char *hint = w->w > 640 ? "Blank or refused? This site does not allow it. Use New tab." : "Blank? Use New tab.";
        fill(s, 0, w->h - FOOT, w->w, FOOT, C_PANEL);
        text(s, &F_TEXT, 12, w->h - FOOT + 5, hint, C_DIM);
        return;
    }
    if (b->state == WAITING) text(s, &F_TEXT, 28, TOP + 20, "Loading…", C_DIM);
    if (!b->doc) return;
    int pad = w->w > 500 ? 28 : 14;
    if (ui_hover(w, 0, TOP, w->w, vh)) b->scroll += w->wheel * 60;
    b->scroll = ui_scroll(w, 2, w->w - 10, TOP + 4, 6, vh - 22, b->scroll, MAX(0, b->height - 22));
    clip_set(s, 0, TOP, w->w - 14, vh);
    int y = TOP + 20 - b->scroll, bottom = ui_markdown(w, &b->index, b->doc, pad, y, MIN(w->w - 2 * pad - 6, 760));
    clip_reset(s);
    if (*b->follow) {
        char url[256];
        strlcpy(url, b->follow, sizeof url);
        *b->follow = 0;
        visit(w, url);
        return;
    }
    static int grab; // dragging scrolls, for touch screens
    if (w->clicked && !w->active && ui_hover(w, 0, TOP, w->w - 14, vh)) w->active = 3, grab = w->my, b->editing = false;
    if (w->active == 3 && w->my != grab) b->scroll += grab - w->my, grab = w->my, w->dirty = true;
    int height = bottom + b->scroll - TOP + 24;
    if (height != b->height) b->height = height, w->dirty = true;
}
static void key(Win *w, int k) {
    struct browser *b = w->data;
    if (k == K_DOWN) b->scroll += 40;
    else if (k == K_UP) b->scroll -= 40;
    else if (k == K_PGDN) b->scroll += w->h - 120;
    else if (k == K_PGUP) b->scroll -= w->h - 120;
    else if (k == '\n') browser_go(b->field);
    else if (k == '\033') set_field(b, b->url), b->editing = false;
    else if (k == K_LEFT || k == K_RIGHT || k == K_HOME || k == K_END) {
        b->pos = k == K_HOME ? 0 : k == K_END ? b->len : CLAMP(b->pos + (k == K_LEFT ? -1 : 1), 0, b->len);
        b->all = false;
        b->editing = true;
    } else if (k == '\b' || k == K_DEL || (k >= 32 && k < 127)) {
        if (b->all) b->field[b->len = b->pos = 0] = 0;
        else if ((k == '\b' && b->pos) || (k == K_DEL && b->pos < b->len)) {
            if (k == '\b') b->pos--;
            memmove(b->field + b->pos, b->field + b->pos + 1, b->len-- - b->pos);
        }
        if (k >= 32 && k < 127 && b->len < (int)sizeof b->field - 1) {
            memmove(b->field + b->pos + 1, b->field + b->pos, b->len++ - b->pos + 1);
            b->field[b->pos++] = k;
        }
        b->all = false;
        b->editing = true;
    }
}
static void closed(Win *w) {
    struct browser *b = w->data;
    win = NULL;
    kfree(b->doc);
    kfree(b);
}
static void link(Win *w, const char *url) { strlcpy(((struct browser *)w->data)->follow, url, 256); }
void open_browser(void) {
    if (win) {
        win_focus(win);
        return;
    }
    win = win_new("browser", "", 900, back.w > 800 ? 620 : back.h - 200, draw);
    if (!win) return;
    if (!inbox) inbox = kmalloc(INBOX); // kept, as an answer may arrive late
    win->data = kmalloc(sizeof(struct browser));
    win->key = key;
    win->closed = closed;
    win->link = link;
    load(win, "");
}
