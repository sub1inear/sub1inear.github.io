// Window manager and compositor. Windows own a surface that they redraw when
// something changes; only damaged parts of the screen are recomposed.
#include "os.h"

Win *wins[24]; // bottom to top
int nwins;
static struct { int w, h, scale; } mode; // pending display change
static Surf wallpaper;
static int mx, my, buttons;
static struct { int x, y, w, h; } dmg[24];
static int ndmg;
static enum { D_NONE, D_MOVE, D_SIZE, D_WIDGET } drag;
static int drag_dx, drag_dy;
static Win *drag_win;
static char toast_msg[160];
static u32 toast_until;
static int hot_icon = -1, hot_bar = -1;

#define RADIUS 7
#define SHADOW 14

static void damage(int x, int y, int w, int h) {
    int x1 = MIN(x + w, back.w), y1 = MIN(y + h, back.h);
    x = MAX(x, 0);
    y = MAX(y, 0);
    if (x >= x1 || y >= y1) return;
    for (int i = 0; i < ndmg; i++) { // grow a rectangle we already touch
        int ox1 = dmg[i].x + dmg[i].w, oy1 = dmg[i].y + dmg[i].h;
        if ((x > ox1 || x1 < dmg[i].x || y > oy1 || y1 < dmg[i].y) && ndmg < LEN(dmg)) continue;
        dmg[i].x = MIN(x, dmg[i].x);
        dmg[i].y = MIN(y, dmg[i].y);
        dmg[i].w = MAX(x1, ox1) - dmg[i].x;
        dmg[i].h = MAX(y1, oy1) - dmg[i].y;
        return;
    }
    dmg[ndmg].x = x;
    dmg[ndmg].y = y;
    dmg[ndmg].w = x1 - x;
    dmg[ndmg++].h = y1 - y;
}
static void damage_all(void) { damage(0, 0, back.w, back.h); }
static void damage_win(Win *w) {
    damage(w->x - SHADOW, w->y - TITLE_H - SHADOW, w->w + 2 * SHADOW, w->h + TITLE_H + 2 * SHADOW + 4);
}
static void surface(Win *w) {
    w->s = surf_new(w->w, w->h);
    w->fresh = w->dirty = true;
}
void damage_title(Win *w) { damage(w->x, w->y - TITLE_H, w->w, TITLE_H); }
static void damage_bar(void) { damage(0, 0, back.w, BAR_H); }

// ---- windows ------------------------------------------------------------------
static Win *top_win(void) {
    for (int i = nwins - 1; i >= 0; i--)
        if (!wins[i]->minimized) return wins[i];
    return NULL;
}
// The front window is about to change, or just did.
static void damage_top(void) {
    Win *t = top_win();
    if (!t) return;
    damage_win(t);
    t->dirty = true;
}
void win_focus(Win *w) {
    damage_top();
    w->minimized = false;
    int i = 0;
    while (i < nwins && wins[i] != w) i++;
    for (; i < nwins - 1; i++) wins[i] = wins[i + 1];
    if (nwins) wins[nwins - 1] = w;
    w->dirty = true;
    damage_win(w);
    damage_bar();
}
Win *win_new(const char *app, const char *title, int w, int h, void (*draw)(Win *)) {
    if (nwins == LEN(wins)) {
        toast("Too many windows. Close one first.");
        return NULL;
    }
    static int cascade;
    Win *n = kmalloc(sizeof *n);
    n->pid = new_pid();
    n->app = app;
    strlcpy(n->title, title, sizeof n->title);
    n->w = MIN(w, back.w - 8);
    n->h = MIN(h, back.h - BAR_H - TITLE_H - 8);
    n->minw = MIN(260, n->w);
    n->minh = MIN(160, n->h);
    int left = back.w > 800 ? 110 : 4, room_x = back.w - n->w - left - 8, room_y = back.h - n->h - BAR_H - TITLE_H - 8;
    n->x = left + (room_x > 0 ? (room_x / 2 + cascade * 28) % (room_x + 1) : 0);
    n->y = BAR_H + TITLE_H + 4 + (room_y > 0 ? (room_y / 3 + cascade * 28) % (room_y + 1) : 0);
    if (n->x + n->w > back.w - 4) n->x = MAX(4, back.w - 4 - n->w);
    cascade = (cascade + 1) % 6;
    n->draw = draw;
    surface(n);
    n->mx = n->my = -1;
    damage_top();
    wins[nwins++] = n;
    damage_win(n);
    damage_bar();
    return n;
}
static void win_resize(Win *w, int nw, int nh) {
    nw = MAX(nw, w->minw);
    nh = MAX(nh, w->minh);
    if (nw == w->w && nh == w->h) return;
    damage_win(w);
    kfree(w->s.px);
    w->w = nw;
    w->h = nh;
    surface(w);
    if (w->resized) w->resized(w);
    damage_win(w);
}
static void win_maximize(Win *w) {
    damage_win(w);
    if (w->maximized) {
        w->x = w->rx;
        w->y = w->ry;
        win_resize(w, w->rw, w->rh);
    } else {
        w->rx = w->x;
        w->ry = w->y;
        w->rw = w->w;
        w->rh = w->h;
        w->x = 0;
        w->y = BAR_H + TITLE_H;
        win_resize(w, back.w, back.h - BAR_H - TITLE_H);
    }
    w->maximized = !w->maximized;
    damage_win(w);
}
static void win_destroy(int i) {
    Win *w = wins[i];
    damage_win(w);
    damage_bar();
    if (drag_win == w) drag = D_NONE, drag_win = NULL;
    for (; i < nwins - 1; i++) wins[i] = wins[i + 1];
    nwins--;
    if (w->closed) w->closed(w);
    kfree(w->s.px);
    kfree(w);
    damage_top();
}

// ---- messages and links ---------------------------------------------------------
static int toast_w(void) { return text_cols(toast_msg) * F_TEXT.w + 32; }
static void damage_toast(void) { damage(back.w - toast_w() - 16, back.h - 56, toast_w(), 40); }
void toast(const char *fmt, ...) {
    if (toast_until) damage_toast();
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(toast_msg, MIN((int)sizeof toast_msg, back.w / F_TEXT.w - 6), fmt, ap);
    va_end(ap);
    toast_until = ticks_ms + 3500;
    damage_toast();
}
void open_url(const char *url) {
    host_send("open", url);
    toast("→ %s", url);
}

// ---- desktop --------------------------------------------------------------------
#define ICON_W 88
#define ICON_H 67
static void icon_pos(int i, int *x, int *y) {
    if (back.w > 800) {
        int rows = MAX(1, (back.h - BAR_H - 16) / ICON_H);
        *x = 10 + i / rows * ICON_W;
        *y = BAR_H + 12 + i % rows * ICON_H;
    } else {
        int cols = MAX(1, (back.w - 8) / ICON_W);
        *x = (back.w - cols * ICON_W) / 2 + i % cols * ICON_W;
        *y = BAR_H + 12 + i / cols * ICON_H;
    }
}
static int icon_at(int px, int py) {
    for (int i = 0; i < napps; i++) {
        int x, y;
        icon_pos(i, &x, &y);
        if (px >= x && px < x + ICON_W && py >= y && py < y + ICON_H) return i;
    }
    return -1;
}
static void draw_icons(void) {
    for (int i = 0; i < napps; i++) {
        int x, y;
        icon_pos(i, &x, &y);
        if (y + ICON_H < back.y0 || y > back.y1 || x > back.x1) continue;
        bool hot = i == hot_icon;
        int tx = x + (ICON_W - 46) / 2, gw = text_cols(apps[i].icon) * F_HEAD.w;
        fill_round(&back, tx, y + 4, 46, 42, 9, hot ? C_ORANGE : C_EDGE);
        if (!hot) fill_round(&back, tx + 1, y + 5, 44, 40, 8, C_PANEL);
        text(&back, &F_HEAD, tx + (46 - gw) / 2, y + 12, apps[i].icon, hot ? C_BG : C_ORANGE);
        text(&back, &F_TEXT, x + (ICON_W - text_cols(apps[i].title) * 8) / 2, y + 47, apps[i].title,
             hot ? C_WHITE : 0xb9b8b4);
    }
}

// Window buttons in the top bar, in creation order so they never jump around.
#define TAB_X 116
static int tab_width(void) { return nwins ? MIN(150, (back.w - TAB_X - 150) / nwins) : 0; }
static Win *tab_win(int slot) {
    int prev = 0;
    Win *best = NULL;
    for (; slot >= 0; slot--) {
        best = NULL;
        for (int i = 0; i < nwins; i++)
            if (wins[i]->pid > prev && (!best || wins[i]->pid < best->pid)) best = wins[i];
        if (!best) return NULL;
        prev = best->pid;
    }
    return best;
}
static int bar_at(int px, int py) {
    int tw = tab_width();
    if (py >= BAR_H || px < TAB_X || tw < 8) return -1;
    int i = (px - TAB_X) / tw;
    return i < nwins ? i : -1;
}
static void draw_bar(void) {
    if (back.y0 >= BAR_H) return;
    fill(&back, 0, 0, back.w, BAR_H - 1, C_BG);
    hline(&back, 0, BAR_H - 1, back.w, C_RAISED);
    fill(&back, 10, 5, 88, 18, C_GREEN);
    text(&back, &F_BOLD, 18, 5, "sub1inear", C_BG);
    int tw = tab_width();
    Win *top = top_win();
    for (int i = 0; i < nwins && tw >= 8; i++) {
        Win *w = tab_win(i);
        char name[20];
        strlcpy(name, w->app, MAX(1, MIN((int)sizeof name, (tw - 14) / 8 + 1)));
        int x = TAB_X + i * tw;
        if (i == hot_bar) fill(&back, x, 0, tw, BAR_H - 1, C_PANEL);
        if (w == top) fill(&back, x + 8, BAR_H - 3, tw - 16, 2, C_ORANGE);
        text(&back, &F_TEXT, x + 8, 5, name, w == top ? C_WHITE : w->minimized ? C_EDGE : C_DIM);
    }
    struct tm t;
    to_tm(now_epoch(), &t);
    char clock[32];
    snprintf(clock, sizeof clock, "%s %d  %02d:%02d", month_names[t.mon - 1], t.day, t.hour, t.min);
    text(&back, &F_TEXT, back.w - 12 - text_cols(clock) * 8, 5, clock, C_TEXT);
}

static void draw_shadow(Win *w) {
    int x = w->x, y = w->y - TITLE_H + 4, ww = w->w, h = w->h + TITLE_H;
    for (int i = SHADOW; i > 0; i--) {
        int a = (SHADOW - i + 1) * 5, k = i - 1;
        shade(&back, x - k, y - i, ww + 2 * k, 1, a);
        shade(&back, x - k, y + h + k, ww + 2 * k, 1, a);
        shade(&back, x - i, y - k, 1, h + 2 * k, a);
        shade(&back, x + ww + k, y - k, 1, h + 2 * k, a);
    }
}
static void draw_win(Win *w, bool focused) {
    int fx = w->x, fy = w->y - TITLE_H, fh = w->h + TITLE_H;
    if (fx - SHADOW >= back.x1 || fx + w->w + SHADOW <= back.x0 || fy - SHADOW >= back.y1 ||
        fy + fh + SHADOW + 4 <= back.y0) return;
    if (!w->maximized) draw_shadow(w);
    u32 bar = focused ? C_RAISED : C_PANEL;
    int r = w->maximized ? 0 : RADIUS;
    fill_tab(&back, fx, fy, w->w, TITLE_H, r, bar);
    int tag = strlen(w->app) * 8 + 12, ty = fy + 5;
    fill(&back, fx + 10, ty, tag, 18, focused ? C_ORANGE : C_EDGE);
    text(&back, &F_BOLD, fx + 16, ty, w->app, focused ? C_BG : C_TEXT);
    int room = (w->w - tag - 110) / 8;
    if (room > 3) {
        char t[sizeof w->title];
        strlcpy(t, w->title, MIN(room, (int)sizeof t));
        text(&back, &F_TEXT, fx + tag + 20, ty, t, focused ? C_TEXT : C_DIM);
    }
    static const char *const glyphs[] = {"–", "□", "×"};
    for (int i = 0; i < 3; i++) {
        int bx = fx + w->w - 84 + i * 28;
        bool hot = drag == D_NONE && mx >= bx && mx < bx + 28 && my >= fy && my < w->y && focused;
        if (hot) fill(&back, bx + 2, fy + 4, 24, 20, i == 2 ? C_RED : C_EDGE);
        text(&back, &F_BOLD, bx + 10, ty, glyphs[i], hot ? C_WHITE : C_DIM);
    }
    blit(&back, w->x, w->y, &w->s);
    if (!w->maximized) {
        frame(&back, w->x, w->y - 1, w->w, w->h + 1, C_RAISED);
        grip(&back, w->x + w->w - 2, w->y + w->h - 2, C_EDGE);
    }
}

static const char *const cursor_art[] = {
    "X", "XX", "X.X", "X..X", "X...X", "X....X", "X.....X", "X......X", "X.......X", "X........X",
    "X.....XXXXX", "X..X..X", "X.X X..X", "XX  X..X", "X    X..X", "     X..X", "      XX"};
static void draw_cursor(void) {
    for (int j = 0; j < LEN(cursor_art); j++)
        for (int i = 0; cursor_art[j][i]; i++)
            if (cursor_art[j][i] != ' ') fill(&back, mx + i, my + j, 1, 1, cursor_art[j][i] == 'X' ? 0x0b0c0f : C_WHITE);
}
// Paints one area from window k upwards; -1 starts at the wallpaper.
static void layers(int x0, int y0, int x1, int y1, int k) {
    Win *top = top_win();
    clip_set(&back, x0, y0, x1 - x0, y1 - y0);
    if (k < 0) {
        blit(&back, 0, 0, &wallpaper);
        draw_icons();
    }
    for (int i = MAX(0, k); i < nwins; i++)
        if (!wins[i]->minimized) draw_win(wins[i], wins[i] == top);
    draw_bar();
    if (toast_until) {
        int tw = toast_w(), tx = back.w - tw - 16, ty = back.h - 56;
        fill(&back, tx, ty, tw, 40, C_RAISED);
        fill(&back, tx, ty, 3, 40, C_ORANGE);
        text(&back, &F_TEXT, tx + 18, ty + 11, toast_msg, C_TEXT);
    }
    if (!host_present) draw_cursor(); // a browser shows its own
}
// Cuts an area along the windows from the front, so that nothing hidden
// behind one is painted.
static void paint(int x0, int y0, int x1, int y1, int k) {
    for (; k >= 0; k--) {
        Win *w = wins[k];
        int ax = MAX(x0, w->x), ay = MAX(y0, w->y), bx = MIN(x1, w->x + w->w), by = MIN(y1, w->y + w->h);
        if (w->minimized || ax >= bx || ay >= by) continue;
        if (y0 < ay) paint(x0, y0, x1, ay, k - 1);
        if (by < y1) paint(x0, by, x1, y1, k - 1);
        if (x0 < ax) paint(x0, ay, ax, by, k - 1);
        if (bx < x1) paint(bx, ay, x1, by, k - 1);
        break;
    }
    if (k < 0) layers(x0, y0, x1, y1, -1);
    else {
        Win *w = wins[k];
        layers(MAX(x0, w->x), MAX(y0, w->y), MIN(x1, w->x + w->w), MIN(y1, w->y + w->h), k);
    }
}
static void compose(void) {
    for (int d = 0; d < ndmg; d++) {
        int x = dmg[d].x, y = dmg[d].y, w = dmg[d].w, h = dmg[d].h;
        paint(x, y, x + w, y + h, nwins - 1);
        clip_reset(&back);
        flush(x, y, w, h);
    }
    ndmg = 0;
}

// ---- input ------------------------------------------------------------------------
static Win *win_at(int x, int y) {
    for (int i = nwins - 1; i >= 0; i--) {
        Win *w = wins[i];
        if (!w->minimized && x >= w->x && x < w->x + w->w && y >= w->y - TITLE_H && y < w->y + w->h) return w;
    }
    return NULL;
}
static void on_press(void) {
    if (my < BAR_H) {
        Win *w = hot_bar >= 0 ? tab_win(hot_bar) : NULL;
        if (!w) return;
        if (w == top_win()) {
            damage_win(w);
            w->minimized = true;
            damage_bar();
            damage_top();
        } else
            win_focus(w);
        return;
    }
    Win *w = win_at(mx, my);
    if (!w) {
        int i = icon_at(mx, my);
        if (i >= 0) apps[i].open();
        return;
    }
    if (w != top_win()) win_focus(w);
    drag_win = w;
    if (my < w->y) {
        int b = (mx - (w->x + w->w - 84)) / 28;
        if (mx >= w->x + w->w - 84) {
            if (b == 0) {
                damage_win(w);
                w->minimized = true;
                damage_bar();
                damage_top();
            } else if (b == 1)
                win_maximize(w);
            else
                w->closing = true;
            return;
        }
        static u32 last_click;
        static Win *last_win;
        if (last_win == w && ticks_ms - last_click < 350) {
            win_maximize(w);
            last_win = NULL;
            return;
        }
        last_click = ticks_ms;
        last_win = w;
        if (!w->maximized) {
            drag = D_MOVE;
            drag_dx = mx - w->x;
            drag_dy = my - w->y;
        }
    } else if (!w->maximized && mx >= w->x + w->w - 14 && my >= w->y + w->h - 14) {
        drag = D_SIZE;
        drag_dx = w->x + w->w - mx;
        drag_dy = w->y + w->h - my;
    } else {
        drag = D_WIDGET;
        w->down = w->clicked = w->dirty = true;
    }
}
// Would the window look different with the mouse at x, y?
static bool hover_changes(Win *w, int x, int y) {
    if (w->nhot == LEN(w->hot)) return true; // too many areas to tell
    for (int i = 0; i < w->nhot; i++) {
        int x0 = w->hot[i].x, y0 = w->hot[i].y, x1 = x0 + w->hot[i].w, y1 = y0 + w->hot[i].h;
        bool was = w->mx >= x0 && w->mx < x1 && w->my >= y0 && w->my < y1;
        if (was != (x >= x0 && x < x1 && y >= y0 && y < y1)) return true;
    }
    return false;
}
static void on_mouse(struct event *e) {
    int ox = mx, oy = my, was = buttons;
    mx = CLAMP(e->relative ? mx + e->x : e->x * 4 / gfx_scale, 0, back.w - 1);
    my = CLAMP(e->relative ? my + e->y : e->y * 4 / gfx_scale, 0, back.h - 1);
    buttons = e->buttons;
    if (!host_present && (mx != ox || my != oy)) {
        damage(ox, oy, 12, 18);
        damage(mx, my, 12, 18);
    }
    Win *over = win_at(mx, my), *under = win_at(ox, oy);
    int icon = over || my < BAR_H ? -1 : icon_at(mx, my), tab = bar_at(mx, my);
    if (icon != hot_icon) {
        int x, y, old = hot_icon;
        hot_icon = icon;
        for (int k = 0; k < 2; k++, old = icon)
            if (old >= 0) icon_pos(old, &x, &y), damage(x, y, ICON_W, ICON_H);
    }
    if (tab != hot_bar) {
        hot_bar = tab;
        damage_bar();
    }
    // Title buttons light up on hover.
    for (int k = 0; k < 2; k++) {
        Win *w = k ? under : over;
        if (w && (my < w->y || oy < w->y)) damage(w->x + w->w - 84, w->y - TITLE_H, 84, TITLE_H);
    }
    if (drag == D_MOVE) {
        damage_win(drag_win);
        drag_win->x = CLAMP(mx - drag_dx, 60 - drag_win->w, back.w - 60);
        drag_win->y = CLAMP(my - drag_dy, BAR_H + TITLE_H, back.h - 8);
        damage_win(drag_win);
    } else if (drag == D_SIZE)
        win_resize(drag_win, mx + drag_dx - drag_win->x, my + drag_dy - drag_win->y);
    if ((buttons & 1) && !(was & 1)) on_press();
    if (!(buttons & 1) && (was & 1)) {
        if (drag_win) drag_win->down = false, drag_win->active = 0, drag_win->dirty = true;
        drag = D_NONE;
        drag_win = NULL;
    }
    Win *target = drag == D_WIDGET ? drag_win : over;
    if (under && under != target) {
        under->dirty |= hover_changes(under, -1, -1);
        under->mx = under->my = -1;
    }
    if (target && drag != D_MOVE && drag != D_SIZE) {
        int x = mx - target->x, y = my - target->y;
        target->dirty |= drag == D_WIDGET || e->wheel || hover_changes(target, x, y);
        target->mx = x;
        target->my = y;
        target->wheel += e->wheel;
    }
}
static void handle(struct event *e) {
    if (e->type == EV_MOUSE) on_mouse(e);
    else if (e->type == EV_HOST) control_host(host_cmd);
    else {
        int k = key_translate(e->key, e->down);
        Win *w = top_win();
        if (k && w && w->key) {
            w->key(w, k);
            w->dirty = true;
        }
    }
}

// Page content cannot be stacked between our windows, so it is shown only
// while its window is in front. The page hears about every change:
//   embed ID X Y W H   show it there      embed ID hide   embed ID close
static void embed_sync(void) {
    static struct { const char *id; char sent[64]; } known[4];
    Win *top = top_win();
    for (int i = 0; i < nwins; i++) {
        int k = 0;
        if (!wins[i]->embed) continue;
        while (k < LEN(known) && known[k].id != wins[i]->embed) k++;
        if (k == LEN(known))
            for (k = 0; k < LEN(known) - 1 && known[k].id;) k++;
        known[k].id = wins[i]->embed;
    }
    for (int k = 0; k < LEN(known); k++) {
        if (!known[k].id) continue;
        Win *w = NULL;
        for (int i = 0; i < nwins; i++)
            if (wins[i]->embed == known[k].id) w = wins[i];
        char msg[64];
        if (!w) snprintf(msg, sizeof msg, "%s close", known[k].id);
        else if (w != top) snprintf(msg, sizeof msg, "%s hide", w->embed);
        else { // in real pixels
            int x = w->x * gfx_scale >> 2, y = (w->y + w->embed_y) * gfx_scale >> 2;
            snprintf(msg, sizeof msg, "%s %d %d %d %d", w->embed, x, y, ((w->x + w->w) * gfx_scale >> 2) - x,
                     ((w->y + w->embed_y + w->embed_h) * gfx_scale >> 2) - y);
        }
        if (strcmp(msg, known[k].sent)) {
            strlcpy(known[k].sent, msg, sizeof known[k].sent);
            host_send("embed", msg);
        }
        if (!w) known[k].id = NULL, known[k].sent[0] = 0;
    }
}

void display_set(int w, int h, int scale) {
    mode.w = w;
    mode.h = h;
    mode.scale = scale;
}
// Every surface is rebuilt, and windows are pulled back onto the new screen.
static void display_apply(void) {
    int old_w = back.w, old_h = back.h;
    kfree(wallpaper.px); // first, to leave room for the new ones
    wallpaper.px = NULL;
    for (int i = 0; i < nwins; i++) kfree(wins[i]->s.px), wins[i]->s.px = NULL;
    gfx_mode(mode.w, mode.h, mode.scale);
    mode.w = 0;
    wallpaper = surf_new(back.w, back.h);
    draw_wallpaper(&wallpaper);
    for (int i = 0; i < nwins; i++) {
        Win *w = wins[i];
        int ww = w->w, hh = w->h, max_h = back.h - BAR_H - TITLE_H;
        if (w->maximized) w->w = back.w, w->h = max_h;
        else {
            w->w = MIN(w->w, back.w - 8);
            w->h = MIN(w->h, max_h - 8);
            if (w->x + ww / 2 > old_w / 2) w->x += back.w - old_w; // stay near the same side
            if (w->y + hh / 2 > old_h / 2) w->y += back.h - old_h;
            w->x = CLAMP(w->x, 4, back.w - w->w - 4);
            w->y = CLAMP(w->y, BAR_H + TITLE_H, back.h - w->h - 4);
        }
        w->minw = MIN(w->minw, w->w);
        w->minh = MIN(w->minh, w->h);
        surface(w);
        if (w->resized && (w->w != ww || w->h != hh)) w->resized(w);
    }
    drag = D_NONE;
    drag_win = NULL;
    mx = MIN(mx, back.w - 1);
    my = MIN(my, back.h - 1);
    ndmg = 0;
    damage_all();
}

void wm_task(void *arg) {
    (void)arg;
    wallpaper = surf_new(back.w, back.h);
    draw_wallpaper(&wallpaper);
    mx = back.w / 2;
    my = back.h / 2;
    damage_all();
    u32 last_minute = 0, last_frame = 0;
    for (;;) {
        struct event e;
        bool pressed = false;
        while (!pressed && event_pop(&e)) { // a press is drawn before anything else happens
            int was = buttons;
            handle(&e);
            pressed = buttons & ~was & 1;
        }
        if (!pressed && ticks_ms - last_frame < 14) { // about 60 frames a second is plenty
            sleep_ms(4);
            continue;
        }
        if (mode.w) display_apply();
        for (int i = nwins - 1; i >= 0; i--)
            if (wins[i]->closing) win_destroy(i);
        if (now_epoch() / 60 != last_minute) {
            last_minute = now_epoch() / 60;
            damage_bar();
        }
        if (toast_until && (int)(ticks_ms - toast_until) > 0) {
            damage_toast();
            toast_until = 0;
        }
        for (int i = 0; i < nwins; i++) {
            Win *w = wins[i];
            if (w->minimized || !(w->dirty || (w->anim_ms && (int)(ticks_ms - w->next_frame) >= 0))) continue;
            w->dirty = false;
            w->next_frame = ticks_ms + w->anim_ms;
            u32 t = rdtsc();
            clip_reset(&w->s);
            w->nhot = 0;
            w->dy = 0;
            w->dh = w->h;
            w->draw(w);
            w->fresh = false;
            w->cpu_us += tsc_us(rdtsc() - t);
            w->clicked = false;
            w->wheel = 0;
            damage(w->x, w->y + w->dy, w->w, w->dh);
        }
        if (ndmg) {
            compose();
            last_frame = ticks_ms;
        }
        embed_sync();
        sleep_ms(4);
    }
}
