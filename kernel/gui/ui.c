// Immediate-mode widgets, and the markdown view used by every document window.
// A widget is a function call inside draw(): it paints itself and reports
// whether it was used.
#include "os.h"

bool ui_hover(Win *w, int x, int y, int bw, int bh) {
    int n = w->nhot;
    if (n && w->hot[n - 1].y == y && w->hot[n - 1].h == bh && w->hot[n - 1].x + w->hot[n - 1].w == x)
        w->hot[n - 1].w += bw; // the next letter of a link
    else if (n < LEN(w->hot)) {
        w->hot[n].x = x;
        w->hot[n].y = y;
        w->hot[n].w = bw;
        w->hot[n].h = bh;
        w->nhot++;
    }
    return w->mx >= x && w->mx < x + bw && w->my >= y && w->my < y + bh;
}
int ui_button_w(const char *label) { return text_cols(label) * 8 + 24; }
bool ui_button(Win *w, int x, int y, const char *label, bool primary) {
    int bw = ui_button_w(label);
    bool hot = ui_hover(w, x, y, bw, 28) && !w->active, held = hot && w->down;
    u32 bg = primary ? (hot ? 0xf59450 : C_ORANGE) : hot ? C_EDGE : C_RAISED;
    fill_round(&w->s, x, y + held, bw, 28, 5, bg);
    text(&w->s, primary ? &F_BOLD : &F_TEXT, x + 12, y + 5 + held, label, primary ? C_BG : C_TEXT);
    return hot && w->clicked;
}
bool ui_row(Win *w, int x, int y, int bw, int bh, bool selected) {
    bool hot = ui_hover(w, x, y, bw, bh);
    if (selected || hot) fill(&w->s, x, y, bw, bh, selected ? C_RAISED : 0x242528);
    if (selected) fill(&w->s, x, y, 3, bh, C_ORANGE);
    return hot && w->clicked;
}
void ui_bar(Win *w, int x, int y, int bw, int bh, int pct, u32 c) {
    fill(&w->s, x, y, bw, bh, C_RAISED);
    fill(&w->s, x, y, bw * CLAMP(pct, 0, 100) / 100, bh, c);
}
int ui_slider(Win *w, int id, int x, int y, int bw, int v, int lo, int hi) {
    if (w->clicked && ui_hover(w, x - 8, y - 4, bw + 16, 24)) w->active = id;
    if (w->active == id) v = lo + (CLAMP(w->mx - x, 0, bw) * (hi - lo) + bw / 2) / bw;
    int k = x + (v - lo) * bw / (hi - lo);
    fill(&w->s, x, y + 7, bw, 3, C_EDGE);
    fill(&w->s, x, y + 7, k - x, 3, C_ORANGE);
    fill_round(&w->s, k - 7, y + 1, 15, 15, 7, w->active == id ? C_WHITE : C_ORANGE);
    return v;
}
int ui_scroll(Win *w, int id, int x, int y, int bw, int bh, int pos, int content) {
    int max = MAX(0, content - bh);
    if (!max) return 0;
    int thumb = MAX(28, bh * bh / content), run = bh - thumb;
    static int grab;
    int ty = y + CLAMP(pos, 0, max) * run / max;
    if (w->clicked && ui_hover(w, x - 3, y, bw + 6, bh)) {
        w->active = id;
        grab = w->my >= ty && w->my < ty + thumb ? w->my - ty : thumb / 2;
    }
    if (w->active == id && run) pos = (w->my - grab - y) * max / run;
    pos = CLAMP(pos, 0, max);
    ty = y + pos * run / max;
    bool hot = w->active == id || ui_hover(w, x - 3, y, bw + 6, bh);
    fill_round(&w->s, x, ty, bw, thumb, bw / 2, hot ? C_ORANGE : C_EDGE);
    return pos;
}

// ---- markdown -----------------------------------------------------------------
#define LINE 21
enum { S_PLAIN, S_BOLD, S_CODE, S_EM, S_LINK };
struct ink {
    Win *w;
    int x, y, x0, x1, n;
    u8 glyph[120], style[120];
    const char *url; // link the pending word belongs to
};
static const char *hot_url, *next_hot;

static void copy_until(char *d, int cap, const char *s, const char *stops) {
    int i = 0;
    for (; i < cap - 1 && s[i] && !strchr(stops, s[i]); i++) d[i] = s[i];
    d[i] = 0;
}
static void put_word(struct ink *k) {
    int width = k->n * 8;
    if (k->x > k->x0 && k->x + width > k->x1) k->x = k->x0, k->y += LINE;
    for (int i = 0; i < k->n; i++, k->x += 8) {
        if (k->x + 8 > k->x1) k->x = k->x0, k->y += LINE; // longer than a line
        if (k->y + LINE < k->w->s.y0 || k->y > k->w->s.y1) continue;
        int st = k->style[i];
        u32 c = st == S_BOLD ? C_WHITE : st == S_CODE ? C_YELLOW : st == S_EM ? C_DIM : C_TEXT;
        if (st == S_LINK) {
            bool hot = k->url == hot_url;
            c = hot ? C_WHITE : C_ORANGE;
            fill(&k->w->s, k->x, k->y + 17, 8, 1, hot ? C_ORANGE : C_RUST);
            if (ui_hover(k->w, k->x, k->y, 8, LINE) && k->w->my >= k->w->s.y0 && k->w->my < k->w->s.y1) {
                next_hot = k->url;
                if (k->w->clicked) {
                    char url[256];
                    copy_until(url, sizeof url, k->url, ") \n");
                    k->w->clicked = false;
                    k->w->link ? k->w->link(k->w, url) : open_url(url);
                }
            }
        }
        if (st == S_CODE) fill(&k->w->s, k->x, k->y + 1, 8, 18, C_RAISED);
        draw_glyph(&k->w->s, st == S_BOLD ? &F_BOLD : &F_TEXT, k->x, k->y, k->glyph[i], c);
    }
    k->n = 0;
}
// Draws one source line of prose; returns the start of the next.
static const char *paragraph(struct ink *k, const char *p, int base) {
    int style = base;
    k->n = 0;
    while (*p && *p != '\n') {
        if (*p == '`') { style = style == S_CODE ? base : S_CODE; p++; continue; }
        if (style != S_CODE) {
            if (p[0] == '*' && p[1] == '*') { style = style == S_BOLD ? base : S_BOLD; p += 2; continue; }
            if (*p == '*') { style = style == S_EM ? base : S_EM; p++; continue; }
            if (*p == '[' && style != S_LINK) {
                const char *q = p;
                while (*q && *q != '\n' && !(q[0] == ']' && q[1] == '(')) q++;
                if (*q == ']') { style = S_LINK; k->url = q + 2; p++; continue; }
            }
            if (style == S_LINK && p[0] == ']' && p[1] == '(') {
                while (*p && *p != ')' && *p != '\n') p++;
                if (*p == ')') p++;
                style = base;
                continue;
            }
        }
        if (*p == ' ') {
            put_word(k);
            if (k->x > k->x0) {
                if (style == S_CODE && k->x + 8 <= k->x1) fill(&k->w->s, k->x, k->y + 1, 8, 18, C_RAISED);
                k->x += 8;
            }
            p++;
            continue;
        }
        if (k->n == LEN(k->glyph)) put_word(k);
        k->style[k->n] = style;
        k->glyph[k->n++] = utf8_glyph(&p);
    }
    put_word(k);
    k->x = k->x0;
    k->y += LINE;
    return *p ? p + 1 : p;
}

static bool is_word(int c) { return (c | 32) >= 'a' ? (c | 32) <= 'z' : (c >= '0' && c <= '9') || c == '_'; }
static bool is_keyword(const char *s, int n) {
    static const char *const kw[] = {"asm", "auto", "bool", "break", "case", "const", "continue", "default", "do",
        "else", "false", "for", "if", "int", "int8_t", "return", "static", "struct", "switch", "true", "uint16_t",
        "uint8_t", "void", "volatile", "while"};
    int lo = 0, hi = LEN(kw);
    while (lo < hi) {
        int mid = (lo + hi) / 2, c = strncmp(s, kw[mid], n);
        if (!c) c = kw[mid][n] ? -1 : 0;
        if (!c) return true;
        if (c < 0) hi = mid;
        else lo = mid + 1;
    }
    return false;
}
static int code_rows(const char *p, int cols) {
    int n = 0;
    for (; *p && *p != '\n'; n++) utf8_glyph(&p);
    return MAX(1, (n + cols - 1) / cols);
}
static void code_line(Surf *s, const char *p, int x, int y, int cols) {
    int col = 0;
    while (*p && *p != '\n') {
        const char *e = p + 1;
        u32 c = C_TEXT;
        if ((p[0] == '/' && p[1] == '/') || *p == ';') {
            if (*p == '/' || p[1] == ' ')
                for (c = C_DIM; *e && *e != '\n';) e++;
        } else if (*p == '"' || *p == '\'') {
            while (*e && *e != '\n' && *e != *p) e++;
            if (*e == *p) e++;
            c = C_GREEN;
        } else if (is_word(*p)) {
            while (is_word(*e)) e++;
            c = *p >= '0' && *p <= '9' ? C_BLUE : is_keyword(p, e - p) ? C_ORANGE : *e == '(' ? C_YELLOW : C_TEXT;
        }
        while (p < e) {
            int g = utf8_glyph(&p);
            draw_glyph(s, &F_TEXT, x + col % cols * 8, y + col / cols * 18, g, c);
            col++;
        }
    }
}
static const char *next_line(const char *p) {
    while (*p && *p != '\n') p++;
    return *p ? p + 1 : p;
}
static int code_block(Win *w, const char *p, const char *end, int x, int y, int width) {
    int cols = MAX(8, (width - 24) / 8), rows = 0;
    for (const char *q = p; q < end; q = next_line(q)) rows += code_rows(q, cols);
    fill(&w->s, x, y, width, rows * 18 + 16, 0x101113);
    fill(&w->s, x, y, 2, rows * 18 + 16, C_EDGE);
    int cy = y + 8;
    for (; p < end; p = next_line(p)) {
        int r = code_rows(p, cols);
        if (cy + r * 18 > w->s.y0 && cy < w->s.y1) code_line(&w->s, p, x + 14, cy, cols);
        cy += r * 18;
    }
    return cy + 8;
}

// Dialect: # headings, paragraphs with **bold** *em* `code` [links](url),
// - lists, ``` code, --- rules, and four directives:
//   !img name|alt   !url address|label   !app name|label   !file path
// plus "@ when | what", an entry on a timeline.
int ui_markdown(Win *w, struct md_index *m, const char *src, int x, int y, int width) {
    const char *p = src;
    bool known = m->width == width;
    if (!known) m->width = m->n = 0;
    struct ink k = {.w = w, .x = x, .y = y, .x0 = x, .x1 = x + width};
    int bx = x; // buttons on consecutive lines share a row
    next_hot = NULL;
    for (int i = 0; known && i < m->n && y + m->at[i].y <= w->s.y0; i++) p = src + m->at[i].off, k.y = y + m->at[i].y;
    while (*p && !(known && k.y > w->s.y1)) {
        bool button = starts(p, "!url ") || starts(p, "!app ");
        if (!button && bx != x) bx = x, k.y += 38;
        k.x0 = k.x = x;
        if (!known && bx == x && m->n < LEN(m->at) && (!m->n || k.y - y - m->at[m->n - 1].y > 400)) {
            m->at[m->n].off = p - src;
            m->at[m->n++].y = k.y - y;
        }
        if (*p == '\n') { k.y += 10; p++; }
        else if (button) {
            char arg[256], label[64];
            copy_until(arg, sizeof arg, p + 5, "|\n");
            const char *bar = p + 5 + strlen(arg);
            copy_until(label, sizeof label, *bar == '|' ? bar + 1 : arg, "\n");
            bool app = p[1] == 'a';
            int bw = ui_button_w(label);
            if (bx > x && bx + bw > x + width) bx = x, k.y += 38;
            bool visible = w->my >= w->s.y0 && w->my < w->s.y1;
            if (ui_button(w, bx, k.y + 4, label, app) && visible) {
                w->clicked = false;
                app ? (void)app_open(arg) : open_url(arg);
            }
            bx += bw + 10;
            p = next_line(p);
            if (!*p) k.y += 38;
        } else if (starts(p, "!img ")) {
            char name[64], alt[96];
            copy_until(name, sizeof name, p + 5, "|\n");
            const char *bar = p + 5 + strlen(name);
            copy_until(alt, sizeof alt, *bar == '|' ? bar + 1 : "", "\n");
            struct image *im = image_find(name);
            if (im) {
                int iw = im->show_w, h = im->show_h;
                if (im->bpp == 1) { // pixel art: whole multiples only
                    int scale = CLAMP(width / im->w, 1, im->w < 64 ? 4 : 3);
                    iw = im->w * scale;
                    h = im->h * scale;
                } else if (iw > width)
                    h = h * width / iw, iw = width;
                if (k.y + h > w->s.y0 && k.y < w->s.y1) {
                    draw_image(&w->s, im, x, k.y + 4, iw, h, im->delay ? ticks_ms / im->delay : 0);
                    if (im->delay) w->anim_ms = im->delay;
                }
                k.y += h + 10;
                k.y = (text(&w->s, &F_TEXT, x, k.y, alt, C_DIM), k.y + 26);
            }
            p = next_line(p);
        } else if (starts(p, "!file ")) {
            char path[96];
            copy_until(path, sizeof path, p + 6, "\n");
            struct node *n = fs_find(NULL, path);
            if (n && n->data) {
                char *body = fs_read(n, NULL);
                k.y = code_block(w, body, body + n->size, x, k.y + 4, width) + 8;
                kfree(body);
            }
            p = next_line(p);
        } else if (starts(p, "```")) {
            p = next_line(p);
            const char *end = p;
            while (*end && !starts(end, "```")) end = next_line(end);
            k.y = code_block(w, p, end, x, k.y + 4, width) + 8;
            p = next_line(end);
        } else if (starts(p, "# ") || starts(p, "## ")) {
            bool big = p[1] == ' ';
            Font *f = big ? &F_HEAD : &F_BOLD;
            p += big ? 2 : 3;
            int cols = width / f->w, cx = 0;
            k.y += big ? 2 : 10;
            while (*p && *p != '\n') { // greedy wrap, word at a time
                int len = 0;
                while (p[len] && p[len] != ' ' && p[len] != '\n') len++;
                if (cx && cx + len > cols) cx = 0, k.y += f->h + 2;
                for (const char *e = p + len; p < e; cx++)
                    draw_glyph(&w->s, f, x + cx * f->w, k.y, utf8_glyph(&p), big ? C_WHITE : C_ORANGE);
                while (*p == ' ') p++, cx++;
            }
            k.y += f->h + 6;
            p = *p ? p + 1 : p;
        } else if (starts(p, "### ")) {
            p = paragraph(&k, p + 4, S_BOLD);
        } else if (starts(p, "---")) {
            hline(&w->s, x, k.y + 8, width, C_RAISED);
            k.y += 18;
            p = next_line(p);
        } else if (starts(p, "@ ")) {
            char when[32];
            copy_until(when, sizeof when, p + 2, "|\n");
            p += 2 + strlen(when);
            if (*p == '|') p++;
            while (*p == ' ') p++;
            int top = k.y;
            text(&w->s, &F_BOLD, x + 24, k.y, when, C_ORANGE);
            k.y += LINE;
            k.x0 = k.x = x + 24;
            p = paragraph(&k, p, S_PLAIN);
            k.y += 12;
            fill(&w->s, x + 6, top + 9, 2, k.y - top, C_EDGE);
            fill_round(&w->s, x + 1, top + 3, 12, 12, 6, C_ORANGE);
        } else if (starts(p, "- ")) {
            fill_round(&w->s, x + 4, k.y + 8, 5, 5, 2, C_ORANGE);
            k.x0 = k.x = x + 20;
            p = paragraph(&k, p + 2, S_PLAIN);
        } else
            p = paragraph(&k, p, S_PLAIN);
    }
    if (hot_url != next_hot && (next_hot || w->mx >= 0)) w->dirty = true;
    hot_url = next_hot;
    if (!known) {
        m->width = width;
        m->height = k.y - y;
    }
    return y + m->height;
}
