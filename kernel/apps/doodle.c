// The name on the browser's start page, and what it wears on holidays.
// Look at any of them with the address os:doodle/NAME.
#include "os.h"

enum { STILL, FALL, RISE, DRIFT, BURST };
struct sprite { const char *rows[12]; };
static const struct sprite
    heart = {{" rr rr ", "rrrrrrr", "rrrrrrr", " rrrrr ", "  rrr  ", "   r   "}},
    clover = {{"  gg gg  ", " ggggggg ", "  ggggg  ", " gg g gg ", "gggggggg ", " gg g gg ", "    g    ", "   g     "}},
    flake = {{"   w   ", " w w w ", "  www  ", "wwwwwww", "  www  ", " w w w ", "   w   "}},
    leaf = {{"   o   ", "  ooo  ", " ooyoo ", "ooyyyoo", " ooyoo ", "  oyo  ", "   n   "}},
    bat = {{"k   k k   k", "kk kkkkk kk", "kkkkykykkkk", "k kkkkkkk k", "   kk kk   "}},
    pumpkin = {{"     g     ", "  ooogooo  ", " ooooooooo ", "ooykoookyoo", "ookkoookkoo", "oooookooooo", "oykykykykyo", " okykykyko ", "  ooooooo  "}},
    tree = {{"     y     ", "     g     ", "    ggg    ", "   grggg   ", "    ggg    ", "   ggyggg  ", "  gggggrgg ", "   ggggg   ", " grggggygg ", "ggggyggggrg", "     n     ", "     n     "}},
    egg = {{"  ppp  ", " ppppp ", "ppwpwpp", "bbbbbbb", "ppwpwpp", "ppppppp", " ppppp ", "  ppp  "}},
    lantern = {{"    y    ", "  yyyyy  ", " rrrrrrr ", "rrryryrrr", "rrryryrrr", "rrryryrrr", " rrrrrrr ", "  yyyyy  ", "    y    ", "   y y   "}},
    lamp = {{"    y    ", "   yoy   ", "    y    ", "n   n   n", "nnnnnnnnn", " nnnnnnn ", "  nnnnn  "}},
    candle = {{" y ", " o ", " w ", " b ", " w ", " b ", " w ", " b "}},
    turkey = {{"  r o y  ", " rroooyy ", "rrroooyyy", "rrnnnnnyy", " rnwnwnn ", "  nnynn  ", "  nnrnn  ", "   nnn   ", "   y y   "}},
    pie = {{"  nnnnnnn  ", " nyyyyyyyn ", "nyykkkkkyyn", "nyyykykyyyn", "nyyykykyyyn", " nyykyykyn ", "  nnnnnnn  "}},
    globe = {{"  bbggb  ", " bgggbbb ", "bbggggbbb", "bbbggbbgb", "bbbbgbggg", " bbbgbbg ", "  bbbbb  "}};
static const struct doodle {
    const char *name, *title;
    const struct sprite *falling, *beside; // beside: next to the name
    int motion;
    u32 colors[3];
} doodles[] = {
    {"new-year", "Happy New Year!", NULL, NULL, BURST, {C_YELLOW, C_BLUE, C_RED}},
    {"lunar-new-year", "Happy Lunar New Year!", NULL, &lantern, BURST, {C_RED, C_YELLOW, C_RED}},
    {"valentine", "Happy Valentine's Day!", &heart, &heart, RISE, {0xf07f9c, C_RED, 0xf07f9c}},
    {"pi", "Happy Pi Day!", NULL, &pie, STILL, {C_YELLOW, 0xe87932, C_YELLOW}},
    {"st-patrick", "Happy St. Patrick's Day!", &clover, &clover, FALL, {C_GREEN, 0x66d977, C_GREEN}},
    {"easter", "Happy Easter!", &egg, &egg, DRIFT, {0xf0a5c8, 0x7db2f0, C_YELLOW}},
    {"earth-day", "Happy Earth Day!", &leaf, &globe, FALL, {C_GREEN, C_BLUE, C_GREEN}},
    {"july-4", "Happy Independence Day!", NULL, NULL, BURST, {C_RED, C_WHITE, C_BLUE}},
    {"halloween", "Happy Halloween!", &bat, &pumpkin, DRIFT, {0xe87932, 0xb57edc, 0xe87932}},
    {"diwali", "Happy Diwali!", NULL, &lamp, BURST, {C_YELLOW, 0xe87932, 0xb57edc}},
    {"thanksgiving", "Happy Thanksgiving!", &leaf, &turkey, FALL, {0xe87932, C_YELLOW, C_RED}},
    {"hanukkah", "Happy Hanukkah!", &flake, &candle, FALL, {C_BLUE, C_WHITE, C_BLUE}},
    {"christmas", "Merry Christmas!", &flake, &tree, FALL, {C_RED, C_GREEN, C_WHITE}},
};
static u32 color_of(char c) {
    switch (c) {
    case 'r': return C_RED;
    case 'g': return C_GREEN;
    case 'y': return C_YELLOW;
    case 'o': return 0xe87932;
    case 'b': return C_BLUE;
    case 'p': return 0xf0a5c8;
    case 'n': return 0x8a5a33;
    case 'k': return 0x5b4a6e;
    }
    return C_WHITE;
}
void draw_art(Surf *s, const char *const *rows, int n, int x, int y, int scale, u32 tint) { // tint 0: its own colours
    for (int j = 0; j < n && rows[j]; j++)
        for (int i = 0; rows[j][i]; i++)
            if (rows[j][i] != ' ') fill(s, x + i * scale, y + j * scale, scale, scale, tint ? tint : color_of(rows[j][i]));
}
static int art_w(const struct sprite *p) { return strlen(p->rows[p->rows[1] ? 1 : 0]); }
static int art_h(const struct sprite *p) { int n = 0; while (n < 12 && p->rows[n]) n++; return n; }

// ---- which day is it? -----------------------------------------------------------------
static bool easter(int y, int m, int d) { // Sunday after the first full moon of spring, by Gauss
    int a = y % 19, b = y / 100, c = y % 100, e = (19 * a + b - b / 4 - (b - (b + 8) / 25 + 1) / 3 + 15) % 30;
    int l = (32 + 2 * (b % 4) + 2 * (c / 4) - e - c % 4) % 7, n = (a + 11 * e + 22 * l) / 451, k = e + l - 7 * n + 114;
    return m == k / 31 && d == k % 31 + 1;
}
static bool listed(const u16 *days, int n, int y, int m, int d, int length) { // first days from 2026 on, as month * 100 + day
    if (y < 2026 || y >= 2026 + n) return false;
    static const u8 lengths[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    int fm = days[y - 2026] / 100, fd = days[y - 2026] % 100, since = m == fm ? d - fd : m == fm % 12 + 1 ? d + lengths[fm - 1] - fd : -1;
    return since >= 0 && since < length;
}
static const struct doodle *named(const char *name) {
    for (int i = 0; i < LEN(doodles); i++) if (!strcmp(doodles[i].name, name)) return &doodles[i];
    return NULL;
}
static const struct doodle *today(void) {
    static const u16 lunar[] = {217, 206, 126, 213, 203, 123, 211, 131, 219, 208}, diwali[] = {1108, 1029, 1017, 1105, 1026},
                     hanukkah[] = {1204, 1224, 1212, 1201, 1220};
    struct tm t;
    to_tm(now_epoch(), &t);
    int m = t.mon, d = t.day;
    if ((m == 12 && d == 31) || (m == 1 && d == 1)) return named("new-year");
    if (m == 12 && d >= 24 && d <= 26) return named("christmas");
    if (listed(lunar, LEN(lunar), t.year, m, d, 2)) return named("lunar-new-year");
    if (m == 2 && d == 14) return named("valentine");
    if (m == 3 && d == 14) return named("pi");
    if (m == 3 && d == 17) return named("st-patrick");
    if (easter(t.year, m, d)) return named("easter");
    if (m == 4 && d == 22) return named("earth-day");
    if (m == 7 && d == 4) return named("july-4");
    if (m == 10 && d == 31) return named("halloween");
    if (listed(diwali, LEN(diwali), t.year, m, d, 1)) return named("diwali");
    if (m == 11 && t.wday == 4 && d >= 22 && d <= 28) return named("thanksgiving");
    if (listed(hanukkah, LEN(hanukkah), t.year, m, d, 8)) return named("hanukkah");
    return NULL;
}

// ---- drawing --------------------------------------------------------------------------
static u32 hash(u32 x) { x = (x ^ 61) ^ x >> 16; x *= 9; x ^= x >> 4; x *= 0x27d4eb2d; return x ^ x >> 15; }
static int wave(u32 t) { // -64..64, once every 256
    int x = (t & 127) - 64, y = 64 - x * x / 64;
    return t & 128 ? -y : y;
}
static void particles(Win *w, const struct doodle *d, int top, int h) {
    u32 t = ticks_ms;
    if (d->motion == BURST) {
        for (u32 k = 0; k < 3; k++) { // fireworks: sparks fly out, sink and fade
            u32 clock = t + k * 700, age = clock % 2100, r = hash(clock / 2100 * 3 + k);
            int cx = w->w / 8 + r % (w->w * 3 / 4), cy = top + h / 10 + (r >> 12) % (h / 4 + 1);
            for (u32 i = 0; i < 40; i++) {
                u32 q = hash(r + i);
                int speed = 30 + q % 70, a = 255 - age * 255 / 2100;
                int x = cx + wave(q >> 8) * speed / 64 * (int)MIN(age, 900u) / 900, y = cy + wave((q >> 8) + 64) * speed / 64 * (int)MIN(age, 900u) / 900 + (int)(age * age / 60000);
                if (y > top && y < top + h) fill_a(&w->s, x, y, 3, 3, d->colors[(k + i % 2) % 3], a);
            }
        }
        return;
    }
    if (d->motion == STILL || !d->falling) return;
    int n = CLAMP(w->w / 36, 8, 36);
    for (int i = 0; i < n; i++) {
        u32 r = hash(i + 77), speed = 24 + r % 40;
        int size = 1 + (r >> 8) % 3, pw = art_w(d->falling) * size, ph = art_h(d->falling) * size, span = h + ph, way = w->w + pw, x, y;
        int at = (u32)(t / 1000.0f * speed + (r >> 4) % 5000);
        if (d->motion == DRIFT) x = at % way - pw, y = top + (r >> 10) % h + wave(t / 16 + r) / 6;
        else {
            y = at % span;
            y = d->motion == RISE ? top + h - y : top + y - ph;
            x = (r >> 6) % w->w + wave(t / 24 + r) / 5;
        }
        draw_art(&w->s, d->falling->rows, 12, x, y, size, 0);
    }
}
// The name is one grey picture; every letter gets a colour of its own.
static void draw_name(Surf *s, int x, int y, int w, int h, const u32 *colors, int ncolors) {
    struct image *im = image_find("logo");
    if (!im) return;
    static struct { u8 *a; int w, h; } big; // filtered once per size
    int pw = w * gfx_scale >> 2, ph = h * gfx_scale >> 2, ox = x * gfx_scale >> 2, oy = y * gfx_scale >> 2;
    const u8 *src = (const u8 *)(im->pal + im->colors);
    if (big.w != pw || big.h != ph) {
        kfree(big.a);
        big.a = kmalloc(pw * ph);
        big.w = pw;
        big.h = ph;
        for (int j = 0; j < ph; j++)
            for (int i = 0; i < pw; i++) { // the average of what each pixel covers
                int x0 = i * im->w / pw, x1 = MAX(x0 + 1, (i + 1) * im->w / pw), y0 = j * im->h / ph, y1 = MAX(y0 + 1, (j + 1) * im->h / ph), sum = 0;
                for (int b = y0; b < y1; b++) for (int a = x0; a < x1; a++) sum += src[b * im->w + a];
                big.a[j * pw + i] = sum / ((x1 - x0) * (y1 - y0));
            }
    }
    for (int j = 0; j < ph; j++)
        for (int i = 0; i < pw; i++) {
            int a = big.a[j * pw + i], px = ox + i, py = oy + j;
            if (a && px >= 0 && px < s->pw && py >= 0 && py < s->ph)
                s->px[py * s->pw + px] = mix(s->px[py * s->pw + px], colors[i * 9 / pw % ncolors], a);
        }
}
// Fills top..top+h of the window; returns where the search box goes.
int draw_doodle(Win *w, const char *name, int top, int h) {
    static const u32 usual[] = {C_BLUE, C_RED, C_YELLOW, 0xe87932, C_GREEN, C_BLUE, C_RED, C_YELLOW, C_GREEN};
    const struct doodle *d = *name ? named(name) : settings.doodles ? today() : NULL;
    int lw = CLAMP(w->w * 45 / 100, 216, 432) / 9 * 9, lh = lw * 5 / 24, x = (w->w - lw) / 2, y = top + MAX(24, h * 24 / 100);
    if (d) {
        w->anim_ms = d->motion == STILL ? 0 : 50;
        particles(w, d, top, h);
        if (d->beside) {
            int k = MAX(2, lh / 14), aw = art_w(d->beside) * k, ah = art_h(d->beside) * k;
            if (x > aw + 20) {
                draw_art(&w->s, d->beside->rows, 12, x - aw - 16, y + lh - ah, k, 0);
                draw_art(&w->s, d->beside->rows, 12, x + lw + 16, y + lh - ah, k, 0);
            }
        }
        text(&w->s, &F_BOLD, (w->w - text_cols(d->title) * 8) / 2, y + lh + 10, d->title, C_TEXT);
    }
    draw_name(&w->s, x, y, lw, lh, d ? d->colors : usual, d ? 3 : 9);
    return y + lh + 44;
}
