// Image viewer and Paint. They share the way pictures are loaded and shown.
#include "os.h"

#define PICTURES HOME "/Pictures"
static bool is_picture(struct node *n) {
    int len = strlen(n->name);
    char p[256];
    fs_path(n, p, sizeof p);
    return !n->dir && ((len > 4 && !strcmp(n->name + len - 4, ".bmp")) || (starts(p, "/usr/share/img/") && strcmp(n->name, "logo")));
}

// ---- viewer ---------------------------------------------------------------------------
struct viewer { char path[256]; u32 *px; int w, h, zoom, ox, oy, gx, gy; }; // zoom: percent, 0 fits the window
static void v_load(Win *w, struct node *n) {
    struct viewer *v = w->data;
    int pw, ph;
    u32 *px = picture_load(n, &pw, &ph);
    if (!px) { toast("%s is not a picture I can read.", n->name); return; }
    kfree(v->px);
    v->px = px;
    v->w = pw;
    v->h = ph;
    v->zoom = v->ox = v->oy = 0;
    fs_path(n, v->path, sizeof v->path);
    strlcpy(w->title, n->name, sizeof w->title);
    damage_title(w);
}
static void v_step(Win *w, int by) {
    struct viewer *v = w->data;
    struct node *n = fs_find(NULL, v->path), *d = n ? n->parent : NULL;
    int at = 0;
    if (!d) return;
    while (at < d->nkids && d->kids[at] != n) at++;
    for (int i = 1; i <= d->nkids; i++) {
        struct node *k = d->kids[(at + by * i % d->nkids + d->nkids) % d->nkids];
        if (is_picture(k)) { v_load(w, k); return; }
    }
}
static int v_zoom(Win *w) {
    struct viewer *v = w->data;
    if (v->zoom) return v->zoom;
    int fit = MIN(w->w * 100 / v->w, (w->h - 40) * 100 / v->h);
    return CLAMP(fit, 1, v->w < 200 ? 400 : 100);
}
static void v_draw(Win *w) {
    struct viewer *v = w->data;
    Surf *s = &w->s;
    int vh = w->h - 40;
    fill(s, 0, 0, w->w, vh, 0x101113);
    if (v->px) {
        if (w->wheel) v->zoom = CLAMP(v_zoom(w) * (w->wheel < 0 ? 5 : 4) / (w->wheel < 0 ? 4 : 5) + (w->wheel < 0), 5, 1600);
        int z = v_zoom(w), pw = MAX(1, v->w * z / 100), ph = MAX(1, v->h * z / 100);
        if (w->clicked && w->my < vh) w->active = 1, v->gx = w->mx - v->ox, v->gy = w->my - v->oy;
        if (w->active == 1) v->ox = w->mx - v->gx, v->oy = w->my - v->gy;
        v->ox = pw <= w->w ? 0 : CLAMP(v->ox, (w->w - pw) / 2, (pw - w->w) / 2);
        v->oy = ph <= vh ? 0 : CLAMP(v->oy, (vh - ph) / 2, (ph - vh) / 2);
        clip_set(s, 0, 0, w->w, vh);
        draw_pixels(s, v->px, v->w, v->h, (w->w - pw) / 2 + v->ox, (vh - ph) / 2 + v->oy, pw, ph);
        clip_reset(s);
    }
    fill(s, 0, vh, w->w, 40, C_PANEL);
    if (ui_button(w, 8, vh + 6, "←", false)) v_step(w, -1), w->dirty = true;
    if (ui_button(w, 48, vh + 6, "→", false)) v_step(w, 1), w->dirty = true;
    int x = w->w - 22 - ui_button_w("Wallpaper");
    if (ui_button(w, x, vh + 6, "Wallpaper", false)) strlcpy(settings.wallpaper, v->path, sizeof settings.wallpaper), settings_save();
    x -= 8 + ui_button_w("Paint");
    if (ui_button(w, x, vh + 6, "Paint", false)) { struct node *n = fs_find(NULL, v->path); if (n) open_paint_file(n); }
    if (x > 260 && v->px) textf(s, &F_TEXT, 96, vh + 11, C_DIM, "%d×%d, %d%%", v->w, v->h, v_zoom(w));
}
static void v_key(Win *w, int k) {
    struct viewer *v = w->data;
    if (k == K_LEFT) v_step(w, -1);
    if (k == K_RIGHT || k == ' ') v_step(w, 1);
    if (k == '+' || k == '=') v->zoom = MIN(v_zoom(w) * 5 / 4 + 1, 1600);
    if (k == '-') v->zoom = MAX(v_zoom(w) * 4 / 5, 5);
    if (k == '0') v->zoom = 0;
    if (k == '\033') w->closing = true;
}
static void v_closed(Win *w) { struct viewer *v = w->data; kfree(v->px); kfree(v); }
bool open_picture(struct node *n) {
    if (!is_picture(n)) return false;
    Win *w = win_new("view", "", 640, 480, v_draw);
    if (!w) return true;
    w->data = kmalloc(sizeof(struct viewer));
    w->key = v_key;
    w->closed = v_closed;
    v_load(w, n);
    if (!((struct viewer *)w->data)->px) w->closing = true;
    return true;
}

// ---- paint --------------------------------------------------------------------------------
enum { PENCIL, ERASER, LINE, BOX, OVAL, BUCKET, PICKER };
static const char *const tools[] = {"Pencil", "Eraser", "Line", "Box", "Oval", "Fill", "Pick"};
static const u32 colors[] = {0x171717, 0x8d9298, 0xf5f5f5, 0xd95f4b, 0xe87932, 0xe8c04a, 0x3db74e, 0x43b5ab, 0x4c8fdb, 0xb57edc, 0xf0a5c8, 0x8a5a33};
#define STEPS 12
struct paint { char path[256]; u32 *px, *before, *past[STEPS]; int w, h, npast, tool, size, x, y, sx, sy; u32 color; bool drawing, modified; };
#define SIDE 92
#define BAR 40

static void dab(struct paint *p, int x, int y, u32 c) { // a round brush
    int r = p->size;
    for (int j = -r; j <= r; j++)
        for (int i = -r; i <= r; i++)
            if (i * i + j * j <= r * r + r / 2 && x + i >= 0 && y + j >= 0 && x + i < p->w && y + j < p->h) p->px[(y + j) * p->w + x + i] = c;
}
static void stroke(struct paint *p, int x0, int y0, int x1, int y1, u32 c) {
    int n = MAX(MAX(ABS(x1 - x0), ABS(y1 - y0)), 1);
    for (int i = 0; i <= n; i++) dab(p, x0 + (x1 - x0) * i / n, y0 + (y1 - y0) * i / n, c);
}
static void oval(struct paint *p, int x0, int y0, int x1, int y1, u32 c) {
    int a = ABS(x1 - x0) / 2, b = ABS(y1 - y0) / 2, cx = (x0 + x1) / 2, cy = (y0 + y1) / 2;
    if (a > 0) for (int x = -a; x <= a; x++) { int y = b * isqrt((a * a - x * x) * 4) / (2 * a); dab(p, cx + x, cy - y, c); dab(p, cx + x, cy + y, c); }
    if (b > 0) for (int y = -b; y <= b; y++) { int x = a * isqrt((b * b - y * y) * 4) / (2 * b); dab(p, cx - x, cy + y, c); dab(p, cx + x, cy + y, c); }
}
static void bucket(struct paint *p, int x, int y, u32 c) {
    u32 old = p->px[y * p->w + x];
    if (old == c) return;
    int cap = 1024, n = 0, *stack = kmalloc(cap * sizeof *stack);
    stack[n++] = y * p->w + x;
    while (n) { // fills runs of pixels, noting where the rows above and below go on
        int at = stack[--n], row = at / p->w * p->w, l = at, r = at;
        if (p->px[at] != old) continue;
        while (l > row && p->px[l - 1] == old) l--;
        while (r < row + p->w - 1 && p->px[r + 1] == old) r++;
        for (int i = l; i <= r; i++) p->px[i] = c;
        for (int d = -p->w; d <= p->w; d += 2 * p->w)
            for (int i = l; i <= r; i++) {
                int q = i + d;
                if (q < 0 || q >= p->w * p->h || p->px[q] != old || (i > l && p->px[q - 1] == old)) continue;
                if (n == cap) stack = krealloc(stack, (cap *= 2) * sizeof *stack);
                stack[n++] = q;
            }
    }
    kfree(stack);
}
static void keep(struct paint *p) { // for undo
    if (p->npast == STEPS) kfree(p->past[0]), memmove(p->past, p->past + 1, (STEPS - 1) * sizeof *p->past), p->npast--;
    u32 *c = kmalloc_try(p->w * p->h * 4);
    if (c) memcpy(c, p->px, p->w * p->h * 4), p->past[p->npast++] = c;
}
static void p_undo(struct paint *p) {
    if (!p->npast) return;
    kfree(p->px);
    p->px = p->past[--p->npast];
}
static void p_title(Win *w) {
    struct paint *p = w->data;
    char now[sizeof w->title];
    snprintf(now, sizeof now, "%s%s", p->path[0] ? p->path : "New picture", p->modified ? " *" : "");
    if (strcmp(now, w->title)) strlcpy(w->title, now, sizeof w->title), damage_title(w);
}
static void p_save_as(Win *w, const char *path) {
    struct paint *p = w->data;
    struct node *n = fs_create(NULL, path, false);
    if (!n || n->dir || !picture_save(n, p->px, p->w, p->h)) { toast("Could not save %s", path); return; }
    strlcpy(p->path, path, sizeof p->path);
    p->modified = false;
    toast("Saved %s", path);
    w->dirty = true;
}
static void p_draw(Win *w);
static void named(const char *context, const char *value) {
    char path[256];
    int len = strlen(value);
    if (strchr(value, '/') || len > 40) { toast("That name does not work."); return; }
    fs_create(NULL, PICTURES, true);
    snprintf(path, sizeof path, PICTURES "/%s%s", value, len > 4 && !strcmp(value + len - 4, ".bmp") ? "" : ".bmp");
    for (int i = 0; i < nwins; i++) if (wins[i]->pid == atoi(context) && wins[i]->draw == p_draw) p_save_as(wins[i], path);
}
static void p_save(Win *w) {
    struct paint *p = w->data;
    char pid[12];
    snprintf(pid, sizeof pid, "%d", w->pid);
    if (p->path[0]) p_save_as(w, p->path);
    else ask_text("save", "Name of the picture:", "drawing", pid, named);
}
static void p_draw(Win *w) {
    struct paint *p = w->data;
    Surf *s = &w->s;
    fill(s, 0, 0, w->w, w->h, 0x101113);
    int vw = w->w - SIDE, vh = w->h - BAR, k = MAX(1, MIN((vw - 8) / p->w, (vh - 8) / p->h)), num = k, den = 1;
    if (p->w > vw - 8 || p->h > vh - 8) num = MAX(1, MIN((vw - 8) * 64 / p->w, (vh - 8) * 64 / p->h)), den = 64;
    int pw = p->w * num / den, ph = p->h * num / den, ox = SIDE + (vw - pw) / 2, oy = (vh - ph) / 2;
    int x = (w->mx - ox) * den / num, y = (w->my - oy) * den / num;
    bool over = w->mx >= ox && w->my >= oy && x < p->w && y < p->h;
    u32 c = p->tool == ERASER ? 0xf5f5f5 : p->color;
    if (w->clicked && over && !w->active) {
        if (p->tool == PICKER) p->color = p->px[y * p->w + x], p->tool = PENCIL;
        else {
            keep(p);
            p->modified = true;
            if (p->tool == BUCKET) bucket(p, x, y, c);
            else {
                p->drawing = true;
                w->active = 9;
                p->sx = p->x = x;
                p->sy = p->y = y;
                if (p->tool <= ERASER) dab(p, x, y, c);
            }
        }
    } else if (p->drawing && w->active == 9) {
        if (p->tool <= ERASER) stroke(p, p->x, p->y, x, y, c);
        else if (p->npast) { // shapes start over from the picture before them
            memcpy(p->px, p->past[p->npast - 1], p->w * p->h * 4);
            int x1 = CLAMP(x, -p->w, 2 * p->w), y1 = CLAMP(y, -p->h, 2 * p->h);
            if (p->tool == LINE) stroke(p, p->sx, p->sy, x1, y1, c);
            else if (p->tool == OVAL) oval(p, p->sx, p->sy, x1, y1, c);
            else stroke(p, p->sx, p->sy, x1, p->sy, c), stroke(p, x1, p->sy, x1, y1, c), stroke(p, x1, y1, p->sx, y1, c), stroke(p, p->sx, y1, p->sx, p->sy, c);
        }
        p->x = x;
        p->y = y;
    }
    if (!w->down) p->drawing = false;
    draw_pixels(s, p->px, p->w, p->h, ox, oy, pw, ph);
    ui_hover(w, ox, oy, pw, ph);

    fill(s, 0, 0, SIDE, w->h, C_PANEL);
    for (int i = 0; i < LEN(tools); i++) {
        if (ui_row(w, 0, 4 + i * 26, SIDE, 26, i == p->tool)) p->tool = i, w->dirty = true;
        text(s, &F_TEXT, 14, 8 + i * 26, tools[i], i == p->tool ? C_WHITE : C_TEXT);
    }
    int cy = 12 + LEN(tools) * 26;
    for (int i = 0; i < LEN(colors); i++) {
        int bx = 8 + i % 3 * 26, by = cy + i / 3 * 26;
        if (p->color == colors[i]) fill_round(s, bx - 2, by - 2, 26, 26, 6, C_ACCENT);
        fill_round(s, bx, by, 22, 22, 4, colors[i]);
        if (ui_hover(w, bx, by, 24, 24) && w->clicked) p->color = colors[i], w->dirty = true, p->tool = p->tool == ERASER || p->tool == PICKER ? PENCIL : p->tool;
    }
    cy += (LEN(colors) + 2) / 3 * 26 + 8;
    if (cy + 40 < w->h) {
        text(s, &F_TEXT, 8, cy, "Size", C_DIM);
        p->size = ui_slider(w, 5, 14, cy + 20, SIDE - 30, p->size, 0, 16);
    }
    int by = w->h - BAR, bx = SIDE;
    fill(s, bx, by, vw, BAR, C_PANEL);
    if (ui_button(w, bx += 8, by + 6, "Save", p->modified)) p_save(w);
    if (ui_button(w, bx += ui_button_w("Save") + 6, by + 6, "Undo", false)) p_undo(p), w->dirty = true;
    if (ui_button(w, bx += ui_button_w("Undo") + 6, by + 6, "Clear", false)) {
        keep(p);
        for (int i = 0; i < p->w * p->h; i++) p->px[i] = 0xf5f5f5;
        p->modified = w->dirty = true;
    }
    p_title(w);
}
static void p_key(Win *w, int k) {
    struct paint *p = w->data;
    if (k == (K_CTRL | 'z')) p_undo(p);
    if (k == (K_CTRL | 's')) p_save(w);
    if (k == '[') p->size = MAX(0, p->size - 1);
    if (k == ']') p->size = MIN(16, p->size + 1);
}
static void p_closed(Win *w) {
    struct paint *p = w->data;
    if (p->modified) { // never lose a drawing
        char name[48] = PICTURES;
        struct node *d = fs_create(NULL, PICTURES, true), *n = NULL;
        for (int i = 1; d && i < 100 && !n; i++) { snprintf(name, sizeof name, "unsaved %d.bmp", i); if (!fs_child(d, name)) n = fs_create(d, name, false); }
        if (n && picture_save(n, p->px, p->w, p->h)) toast("Your drawing is in Pictures/%s", name);
    }
    while (p->npast) kfree(p->past[--p->npast]);
    kfree(p->px);
    kfree(p);
}
void open_paint_file(struct node *n) {
    int pw = 480, ph = 320;
    u32 *px = n ? picture_load(n, &pw, &ph) : NULL;
    if (n && !px) return;
    Win *w = win_new("paint", "", 720, 500, p_draw);
    if (!w) { kfree(px); return; }
    struct paint *p = kmalloc(sizeof *p);
    if (!px) {
        px = kmalloc(pw * ph * 4);
        for (int i = 0; i < pw * ph; i++) px[i] = 0xf5f5f5;
    }
    p->px = px;
    p->w = pw;
    p->h = ph;
    p->size = 2;
    p->color = colors[0];
    if (n) { fs_path(n, p->path, sizeof p->path); if (!starts(p->path, HOME "/")) p->path[0] = 0; }
    w->data = p;
    w->key = p_key;
    w->closed = p_closed;
    p_title(w);
}
void open_paint(void) { open_paint_file(NULL); }
