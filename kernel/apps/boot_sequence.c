// The boot sequence. It really does binary-search 8192 sorted values while a
// linear scan gets the same number of comparisons, then draws why that matters.
#include "os.h"

#define COLS 128
#define ROWS 64
#define N (COLS * ROWS)
static u32 value[N];
static bool skip;

static float ease(float t) { t = CLAMP(t, 0.0f, 1.0f); return t * t * (3 - 2 * t); }
static void show(void) { flush(0, 0, back.w, back.h); }

// Waits until ms after t0; a key press or click skips to the desktop.
static bool pause_until(u32 t0, u32 ms) {
    do {
        struct event e;
        while (event_pop(&e))
            if (e.type == EV_HOST) shell_host(host_cmd);
            else {
                if (e.type == EV_KEY) key_translate(e.key, e.down);
                if (e.type == EV_KEY ? e.down : (e.buttons & 1)) skip = true;
            }
        if (skip) return false;
        if (ticks_ms - t0 < ms) __asm__ volatile("hlt");
    } while (ticks_ms - t0 < ms);
    return true;
}

static void kernel_log(void) {
    const char *p = klog_buf;
    int y = 20;
    u32 t = ticks_ms;
    fill(&back, 0, 0, back.w, back.h, C_BG);
    for (int i = 0; *p && y < back.h - 30; i++, y += 20) {
        char l[160];
        int n = 0;
        for (; *p && *p != '\n'; p++)
            if (n < (int)sizeof l - 1) l[n++] = *p;
        l[n] = 0;
        if (*p) p++;
        char *body = strstr(l, "] ");
        if (body) {
            body[1] = 0;
            int x = text(&back, &F_TEXT, 20, y, l, C_EDGE);
            text(&back, &F_TEXT, x + 8, y, body + 2, C_TEXT);
        }
        show();
        if (!pause_until(t, (i + 1) * 60)) return;
    }
    pause_until(t, 1000);
}

static int gx, gy, cell;
static void draw_cell(int i, u32 c) {
    fill(&back, gx + i % COLS * cell, gy + i / COLS * cell, MAX(1, cell - 1), MAX(1, cell - 1), c);
}
static u32 heat(int i) { // sorted values, so brightness simply rises
    u32 c = mix(0x3a1d12, C_ORANGE, i * 255 / N);
    return mix(c, 0, (i * 2654435761u >> 27));
}
static void search(void) {
    cell = MAX(2, MIN((back.w - 32) / COLS, (back.h - 190) / ROWS));
    gx = (back.w - COLS * cell) / 2;
    gy = (back.h - ROWS * cell) / 2 - 10;
    u32 v = 0;
    for (int i = 0; i < N; i++) value[i] = v += 1 + rnd() % 15;
    // Pick a target the search only meets at the very end, for the full 13 steps.
    int at = rnd_range(N / 2, N) | 1; // odd slots are the leaves of the search
    u32 target = value[at];

    fill(&back, 0, 0, back.w, back.h, C_BG);
    int ty = gy - 40, by = gy + ROWS * cell + 14;
    fill(&back, gx, ty + 2, 88, 18, C_GREEN);
    text(&back, &F_BOLD, gx + 8, ty + 2, "sub1inear", C_BG);
    textf(&back, &F_TEXT, gx + 104, ty + 2, C_DIM, COLS * cell > 460 ? "%d sorted values" : "n = %d", N);
    textf(&back, &F_BOLD, gx + COLS * cell - 17 * 8, ty + 2, C_YELLOW, "looking for %5u", target);

    u32 t = ticks_ms;
    for (int r = 0; r < ROWS; r += 4) { // the field pours in
        for (int i = r * COLS; i < (r + 4) * COLS; i++) draw_cell(i, heat(i));
        show();
        if (!pause_until(t, r * 6)) return;
    }
    int lo = 0, hi = N, steps = 0, mid, line2 = by + 22;
    for (;;) {
        t = ticks_ms;
        mid = (lo + hi) / 2;
        steps++;
        draw_cell(steps - 1, C_BLUE); // meanwhile, the linear scan
        fill(&back, gx, by, COLS * cell, 44, C_BG);
        int x = text(&back, &F_BOLD, gx, by, "binary ", C_WHITE);
        x = text(&back, &F_TEXT, x, by, "O(log n)", C_GREEN);
        textf(&back, &F_TEXT, x + 16, by, C_DIM, "%d comparisons, %d left", steps, hi - lo);
        x = text(&back, &F_BOLD, gx, line2, "linear ", C_WHITE);
        x = text(&back, &F_TEXT, x, line2, "O(n)", C_BLUE);
        textf(&back, &F_TEXT, x + 48, line2, C_DIM, "%d comparisons, %d left", steps, N - steps);
        for (int k = lo; k < hi && hi - lo > COLS; k++) // the row we probe glows
            if (k / COLS == mid / COLS) draw_cell(k, mix(heat(k), C_YELLOW, 110));
        fill(&back, gx + mid % COLS * cell - 1, gy + mid / COLS * cell - 1, cell + 1, cell + 1, C_YELLOW);
        show();
        int len = MAX(150, 520 - steps * 45);
        if (!pause_until(t, len / 3)) return;
        if (value[mid] == target) break;
        // Throw half away, sweeping in from the far end.
        int from = target < value[mid] ? hi - 1 : lo, to = target < value[mid] ? mid : mid + 1;
        int dir = from >= to ? -1 : 1, count = target < value[mid] ? hi - mid : mid + 1 - lo, frames = 10;
        for (int f = 0, done = 0; f < frames; f++) {
            for (int want = count * (f + 1) / frames; done < want; done++) draw_cell(from + dir * done, C_PANEL);
            flush(gx - 2, gy - 2, COLS * cell + 4, ROWS * cell + 4);
            if (!pause_until(t, len / 3 + (len / 2) * (f + 1) / frames)) return;
        }
        // Leave a small mark where we looked.
        fill(&back, gx + mid % COLS * cell - 1, gy + mid / COLS * cell - 1, cell + 1, cell + 1, C_BG);
        draw_cell(mid, mix(C_PANEL, C_YELLOW, 150));
        if (target < value[mid]) hi = mid;
        else lo = mid + 1;
        for (int k = lo; k < hi; k++) draw_cell(k, heat(k));
    }
    fill(&back, gx, by, COLS * cell, 44, C_BG);
    textf(&back, &F_BOLD, gx, by, C_GREEN, "✓ found in %d comparisons", steps);
    textf(&back, &F_TEXT, gx, line2, C_BLUE, "linear is %d%% done", steps * 100 / N);
    show();
    if (!pause_until(ticks_ms, 850)) return;

    // The found cell swallows the screen.
    int cx = gx + mid % COLS * cell, cy = gy + mid / COLS * cell;
    t = ticks_ms;
    for (float k = 0; k < 1;) {
        k = (ticks_ms - t) / 420.0f;
        float e = ease(k);
        e *= e;
        int x0 = cx - (int)(cx * e), y0 = cy - (int)(cy * e);
        int x1 = cx + cell + (int)((back.w - cx - cell) * e), y1 = cy + cell + (int)((back.h - cy - cell) * e);
        fill(&back, x0, y0, x1 - x0, y1 - y0, mix(C_YELLOW, C_ORANGE, (int)(MIN(e, 1.0f) * 255)));
        show();
        if (!pause_until(ticks_ms, 4)) return;
    }
}

// All curves share one origin and the same axes as the wallpaper.
static void growth(Surf *paper) {
    int w = back.w, h = back.h;
    float base = h * 0.94f, span = h * 0.5f;
    Surf plain = surf_new(w, h);
    int step = MAX(w / 16, 48);
    fill(&plain, 0, 0, w, h, 0x141415);
    for (int x = step; x < w; x += step) fill(&plain, x, 0, 1, h, 0x1a1a1c);
    for (int y = h - step; y > 0; y -= step) fill(&plain, 0, y, w, 1, 0x1a1a1c);

    static const char name[] = "sub1inear", tag[] = "why look at everything?";
    Font *logo = &F_LOGO;
    int lw = LEN(name) - 1, lx = (w - lw * logo->w) / 2, ly = (int)(h * 0.19f);
    u32 t0 = ticks_ms;
    for (;;) {
        u32 t = ticks_ms - t0;
        float sweep = ease(t / 1500.0f), wipe = ease(t / 380.0f), fade = ease(((int)t - 2700) / 500.0f);
        int reach = (int)(w * sweep), a = 255 - (int)(fade * 255);
        blit(&back, 0, 0, &plain);
        clip_set(&back, 0, 0, reach, h); // the finished wallpaper is revealed left to right
        blit(&back, 0, 0, paper);
        clip_reset(&back);
        float pl = base, pq = base;
        for (int x = 0; x < reach; x++) {
            float f = (float)(x + 1) / w, l = base - f * h * 1.5f, q = base - f * f * h * 42;
            vspan(&back, x, l - 1, pl + 1, C_BLUE, a * 3 / 4);
            if (pq > 0) vspan(&back, x, q - 1, pq + 1, C_RED, a * 3 / 4);
            pl = l;
            pq = q;
        }
        if (reach < w && reach > 2) { // spark at the tip
            int y = (int)(base - curve_log((float)reach / w) * span);
            fill_round(&back, reach - 7, y - 7, 15, 15, 7, C_WHITE);
        }
        for (int i = 0; i < lw; i++) { // letters rise as the curve passes under them
            float k = ease(((int)t - 250 - i * 90) / 350.0f);
            char ch[2] = {name[i], 0};
            text_a(&back, logo, lx + i * logo->w, ly + (int)((1 - k) * 40), ch, i == 3 ? C_ORANGE : C_WHITE, (int)(k * a));
        }
        char typed[LEN(tag)];
        strlcpy(typed, tag, CLAMP(((int)t - 1300) / 28, 0, LEN(tag) - 1) + 1);
        text_a(&back, &F_HEAD, (w - (LEN(tag) - 1) * F_HEAD.w) / 2, ly + logo->h + 12, typed, C_DIM, a);
        if (wipe < 1) fill(&back, 0, 0, w, (int)(h * (1 - wipe)), C_ORANGE);
        show();
        if (fade >= 1 || !pause_until(ticks_ms, 4)) break;
    }
    kfree(plain.px);
}

void boot_sequence(void) {
    skip = false;
    clip_reset(&back);
    kernel_log();
    if (!skip) search();
    if (skip) return;
    Surf paper = surf_new(back.w, back.h);
    draw_wallpaper(&paper);
    growth(&paper);
    kfree(paper.px);
}
