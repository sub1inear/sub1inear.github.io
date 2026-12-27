// ArduDemon's dungeon generator: rooms, corridors, one bit per tile.
#include "os.h"

static void free_data(Win *w) { kfree(w->data); }

#define DW 48
#define DH 48
#define ROOMS 20
struct rect { int x, y, w, h; };
struct corridor { int x0, y0, x1, y1; bool middle; };
struct dungeon {
    u8 bits[DW * DH / 8]; // 1 = wall, eight rows per byte like the Arduboy screen
    struct rect room[ROOMS];
    struct corridor cor[ROOMS];
    int want, rooms, step, tries;
};
static bool overlaps(struct rect *a, struct dungeon *d, int n) {
    for (int i = 0; i < n; i++) { // grown by two so no rooms sit flush
        struct rect *b = &d->room[i];
        if (a->x - 2 < b->x + b->w && b->x < a->x + a->w + 2 && a->y - 2 < b->y + b->h && b->y < a->y + a->h + 2) return true;
    }
    return false;
}
static struct corridor connect(struct rect *a, struct rect *b) {
    struct corridor c = {0};
    if (a->y < b->y + b->h && b->y < a->y + a->h) { // side by side
        c.x0 = a->x < b->x ? a->x + a->w : a->x;
        c.y0 = c.y1 = rnd_range(MAX(a->y + 1, b->y), MIN(b->y + b->h, a->y + a->h - 1));
        c.x1 = a->x < b->x ? b->x : b->x + b->w;
    } else if (a->x < b->x + b->w && b->x < a->x + a->w) { // above and below
        c.x0 = c.x1 = rnd_range(MAX(a->x + 1, b->x), MIN(b->x + b->w, a->x + a->w - 1));
        c.y0 = a->y < b->y ? a->y + a->h : a->y;
        c.y1 = a->y < b->y ? b->y : b->y + b->h;
    } else { // L-shaped
        c.x0 = rnd_range(a->x + 1, a->x + a->w - 1);
        c.y0 = a->y < b->y ? a->y + a->h : a->y;
        c.x1 = a->x < b->x ? b->x : b->x + b->w;
        c.y1 = rnd_range(b->y + 1, b->y + b->h - 1);
        c.middle = true;
    }
    return c;
}
static void carve(struct dungeon *d, int x0, int y0, int x1, int y1) {
    for (int y = MIN(y0, y1); y <= MAX(y0, y1); y++)
        for (int x = MIN(x0, x1); x <= MAX(x0, x1); x++)
            if (x > 0 && y > 0 && x < DW - 1 && y < DH - 1) d->bits[x + y / 8 * DW] &= ~(1 << (y & 7));
}
static void dungeon_new(struct dungeon *d) {
    memset(d->bits, 0xff, sizeof d->bits);
    d->rooms = d->step = d->tries = 0;
    for (int i = 0; i < d->want; i++) {
        struct rect r;
        int t = 0;
        do {
            r.w = rnd_range(5, 11);
            r.h = rnd_range(5, 11);
            r.x = rnd_range(1, DW - r.w - 1);
            r.y = rnd_range(1, DH - r.h - 1);
            d->tries++;
        } while (overlaps(&r, d, d->rooms) && ++t < 60);
        if (t < 60) d->room[d->rooms++] = r;
    }
    for (int i = 0; i + 1 < d->rooms; i++) d->cor[i] = connect(&d->room[i], &d->room[i + 1]);
}
static void dungeon_draw(Win *w) {
    struct dungeon *d = w->data;
    Surf *s = &w->s;
    int n = d->rooms;
    if (w->anim_ms && d->step < 2 * n - 1) { // carve one room or corridor per frame
        int k = d->step++;
        if (k < n) carve(d, d->room[k].x, d->room[k].y, d->room[k].x + d->room[k].w - 1, d->room[k].y + d->room[k].h - 1);
        else {
            struct corridor *c = &d->cor[k - n];
            if (c->middle) carve(d, c->x0, c->y0, c->x0, c->y1), carve(d, c->x0, c->y1, c->x1, c->y1);
            else carve(d, c->x0, c->y0, c->x1, c->y1);
        }
    }
    w->anim_ms = d->step < 2 * n - 1 ? 70 : 0;
    fill(s, 0, 0, w->w, w->h, C_BG);
    int scale = MAX(2, MIN(w->w - 24, w->h - 132) / DW), x0 = (w->w - DW * scale) / 2, y0 = 12;
#define WALL(x, y) ((x) < 0 || (y) < 0 || (x) >= DW || (y) >= DH || d->bits[(x) + (y) / 8 * DW] >> ((y) & 7) & 1)
    fill(s, x0, y0, DW * scale, DH * scale, 0x101113);
    for (int y = 0; y < DH; y++)
        for (int x = 0; x < DW; x++) {
            int px = x0 + x * scale, py = y0 + y * scale;
            if (!WALL(x, y)) {
                fill(s, px, py, scale, scale, (x + y) & 1 ? 0x2a2320 : 0x2f2723);
                continue;
            }
            // A wall tile looks at its eight neighbours to decide how to draw itself.
            if (!WALL(x, y + 1)) fill(s, px, py, scale, scale, C_ACCENT);
            else if (!WALL(x - 1, y) || !WALL(x + 1, y) || !WALL(x, y - 1) || !WALL(x - 1, y - 1) || !WALL(x + 1, y - 1) ||
                     !WALL(x - 1, y + 1) || !WALL(x + 1, y + 1)) fill(s, px, py, scale, scale, C_ACCENT_DIM);
        }
    if (d->step >= 2 * n - 1 && n > 1)
        for (int i = 0; i < 2; i++) { // entrance in room 0, exit in room 1
            struct rect *r = &d->room[i];
            fill(s, x0 + (r->x + r->w / 2) * scale, y0 + (r->y + r->h / 2) * scale, scale, scale, i ? C_GREEN : C_YELLOW);
        }
    int y = y0 + DH * scale + 12;
    textf(s, &F_TEXT, 14, y, C_DIM, "%d rooms, %d attempts, %d bytes of RAM", n, d->tries, (int)sizeof d->bits);
    y += 28;
    if (ui_button(w, 14, y, "Generate", true)) dungeon_new(d), w->anim_ms = 70, w->dirty = true;
    int lx = 132;
    textf(s, &F_TEXT, lx, y + 5, C_TEXT, "Rooms %2d", d->want);
    int v = ui_slider(w, 1, lx + 90, y + 5, MIN(150, w->w - lx - 110), d->want, 2, ROOMS);
    if (v != d->want) d->want = v, dungeon_new(d), w->anim_ms = 70, w->dirty = true;
    y += 38;
    fill(s, 14, y + 5, 8, 8, C_YELLOW);
    text(s, &F_TEXT, 28, y, "entrance", C_DIM);
    fill(s, 112, y + 5, 8, 8, C_GREEN);
    text(s, &F_TEXT, 126, y, "exit", C_DIM);
}
void open_dungeon(void) {
    Win *w = win_new("dungeon", "from ArduDemon", 412, 524, dungeon_draw);
    if (!w) return;
    struct dungeon *d = w->data = kmalloc(sizeof *d);
    w->closed = free_data;
    d->want = 14;
    dungeon_new(d);
    w->anim_ms = 70;
}
