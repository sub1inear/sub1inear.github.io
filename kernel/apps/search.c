// A race between linear and binary search, over a chart of how they grow.
#include "os.h"

static void free_data(Win *w) { kfree(w->data); }

struct race { int bits, target, lin, lo, hi, steps, mid; bool done_b, done_l; u32 next, last; };
static void race_start(struct race *r) {
    int n = 1 << r->bits;
    *r = (struct race){.bits = r->bits, .target = rnd_range(n / 4, n), .hi = n, .mid = -1, .next = ticks_ms + 400, .last = ticks_ms};
}
static void race_draw(Win *w) {
    struct race *r = w->data;
    Surf *s = &w->s;
    int n = 1 << r->bits, x = 20, cw = w->w - 40, y = 16;
    if (!r->done_b && (int)(ticks_ms - r->next) >= 0) {
        r->mid = (r->lo + r->hi) / 2;
        r->steps++;
        if (r->mid == r->target) r->done_b = true;
        else if (r->target < r->mid) r->hi = r->mid;
        else r->lo = r->mid + 1;
        r->next = ticks_ms + 260;
    }
    if (!r->done_l && r->steps) { // both sides get the same comparisons per second
        while (ticks_ms - r->last >= 65) r->last += 65, r->lin++;
        if (r->lin > r->target) r->lin = r->target + 1, r->done_l = true;
    } else
        r->last = ticks_ms;
    fill(s, 0, 0, w->w, w->h, C_BG);
    textf(s, &F_BOLD, x, y, C_WHITE, "Find %d in %d sorted values", r->target, n);
    y += 34;
    for (int k = 0; k < 2; k++, y += 66) {
        bool done = k ? r->done_b : r->done_l;
        u32 c = k ? C_GREEN : C_BLUE;
        int cx = text(s, &F_BOLD, x, y, k ? "binary" : "linear", C_WHITE);
        cx = text(s, &F_TEXT, cx + 8, y, k ? "O(log n)" : "O(n)", c);
        textf(s, &F_TEXT, x + 150, y, done ? c : C_DIM, "comparisons %d%s", k ? r->steps : r->lin, done ? "  ✓ found" : "");
        int by = y + 24;
        fill(s, x, by, cw, 18, C_RAISED);
#define POS(v) (int)((float)(v) / n * cw)
        if (k) {
            fill(s, x + POS(r->lo), by, MAX(2, POS(r->hi) - POS(r->lo)), 18, done ? C_RAISED : 0x245c2e);
            if (r->mid >= 0) fill(s, x + POS(r->mid) - 1, by - 3, 3, 24, done ? C_GREEN : C_YELLOW);
        } else
            fill(s, x, by, MAX(r->lin ? 2 : 0, POS(r->lin)), 18, 0x27486d);
        fill(s, x + POS(r->target), by + 18, 2, 5, C_ORANGE);
    }
    if (ui_button(w, x, y, "Race again", true)) race_start(r);
    int sx = x + 130;
    textf(s, &F_TEXT, sx, y + 5, C_TEXT, "n = 2^%-2d", r->bits);
    int v = ui_slider(w, 1, sx + 80, y + 5, MAX(60, MIN(220, cw - 230)), r->bits, 3, 24);
    if (v != r->bits) r->bits = v, race_start(r);
    y += 46;
    int gh = w->h - y - 36;
    if (gh < 50) return;
    fill(s, x, y, 1, gh, C_EDGE);
    fill(s, x, y + gh, cw, 1, C_EDGE);
    float p[3] = {0};
    static const u32 col[] = {C_RED, C_BLUE, C_GREEN};
    clip_set(s, x, y, cw, gh);
    for (int i = 0; i < cw; i++) {
        float t = (float)(i + 1) / cw, q[3] = {32 * t * t, t, log2f_(1 + 31 * t) / 32};
        for (int c = 0; c < 3; c++) {
            float a = y + gh - p[c] * gh, b = y + gh - q[c] * gh;
            vspan(s, x + i, b - 1, a + 1, col[c], 255);
            p[c] = q[c];
        }
    }
    clip_reset(s);
    int lx = text(s, &F_TEXT, x, y + gh + 8, "O(n²)", C_RED);
    lx = text(s, &F_TEXT, lx + 20, y + gh + 8, "O(n)", C_BLUE);
    text(s, &F_TEXT, lx + 20, y + gh + 8, "O(log n)", C_GREEN);
}
void open_search(void) {
    Win *w = win_new("search", "why look at everything?", 560, 500, race_draw);
    if (!w) return;
    struct race *r = w->data = kmalloc(sizeof *r);
    w->closed = free_data;
    w->anim_ms = 33;
    r->bits = 10;
    race_start(r);
}
