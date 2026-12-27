// Software rendering into 32-bit surfaces.
//
// Everything above this file works in logical pixels. A surface stores real
// pixels, gfx_scale / 4 times as many in each direction, and the functions here
// convert edges on the way in. Text and curves are drawn at full resolution.
#include "os.h"
#include "fonts.h"

Font F_TEXT, F_BOLD, F_HEAD;
Surf screen, back;
int gfx_scale;
extern const u8 fonts_blob[];

#define PX(v) ((v) * gfx_scale >> 2)
#define HAIR (gfx_scale >> 2) // thickness of a one-pixel line

static void dispi(u16 reg, u16 v) { outw(0x1ce, reg); outw(0x1cf, v); }
Surf surf_new(int w, int h) {
    int pw = (w * gfx_scale + 3) >> 2, ph = (h * gfx_scale + 3) >> 2;
    return (Surf){kmalloc(pw * ph * 4), w, h, 0, 0, w, h, pw, ph};
}
// Bochs/QEMU/v86 adapters accept any size; elsewhere we keep the VBE mode.
void gfx_mode(int w, int h, int scale) {
    struct bootinfo *b = BOOTINFO;
    int stride = b->pitch / 4;
    outw(0x1ce, 0);
    if ((inw(0x1cf) & 0xfff0) == 0xb0c0 && w >= 320 && h >= 320) {
        dispi(4, 0);
        dispi(1, w & ~7);
        dispi(2, h);
        dispi(3, 32);
        dispi(4, 0x41);
        outw(0x1ce, 1); // the adapter has its own limits, so ask what we got
        w = stride = inw(0x1cf);
        outw(0x1ce, 2);
        h = inw(0x1cf);
    } else {
        w = b->width;
        h = b->height;
    }
    int step = 0; // the largest scale we have fonts for that is not above the request
    while (step + 1 < LEN(font_scales) && font_scales[step + 1] <= scale) step++;
    gfx_scale = font_scales[step];
    screen = (Surf){.px = (u32 *)b->fb, .pw = stride, .ph = h};
    kfree(back.px);
    back = surf_new((w * 4 + gfx_scale - 1) / gfx_scale, (h * 4 + gfx_scale - 1) / gfx_scale);
    screen.w = MIN(w, back.pw); // real pixels to copy per row
    screen.h = MIN(h, back.ph);

    Font *fonts[] = {&F_TEXT, &F_BOLD, &F_HEAD};
    const u32 *p = (const u32 *)fonts_blob + step * NFONTS * (4 + NGLYPHS);
    for (int i = 0; i < NFONTS; i++, p += 4 + NGLYPHS) *fonts[i] = (Font){p[0], p[1], p[2], p[3], p + 4, fonts_blob};
}
void gfx_init(void) {
    struct bootinfo *b = BOOTINFO;
    gfx_mode(b->want_w, b->want_h, b->want_scale);
    klog("video: %dx%dx32 at %08x, scale %d%%", screen.w, screen.h, b->fb, gfx_scale * 25);
}

void clip_reset(Surf *s) { s->x0 = s->y0 = 0; s->x1 = s->w; s->y1 = s->h; }
void clip_set(Surf *s, int x, int y, int w, int h) {
    s->x0 = CLAMP(x, 0, s->w);
    s->y0 = CLAMP(y, 0, s->h);
    s->x1 = CLAMP(x + w, s->x0, s->w);
    s->y1 = CLAMP(y + h, s->y0, s->h);
}
u32 mix(u32 bg, u32 fg, int a) {
    a += a >> 7;
    u32 rb = bg & 0xff00ff, g = bg & 0xff00;
    rb += (((fg & 0xff00ff) - rb) * a) >> 8;
    g += (((fg & 0xff00) - g) * a) >> 8;
    return (rb & 0xff00ff) | (g & 0xff00);
}

// ---- real pixels ------------------------------------------------------------
// The far edges round up, so a surface has no unpainted last row or column.
static int right(Surf *s, int x) { return x >= s->w ? s->pw : PX(x); }
static int below(Surf *s, int y) { return y >= s->h ? s->ph : PX(y); }
// Declares cx0..cy1: the box in real pixels, clipped.
#define CLIP(s, ax0, ay0, ax1, ay1)                                              \
    int cx0 = MAX(ax0, PX((s)->x0)), cy0 = MAX(ay0, PX((s)->y0));                \
    int cx1 = MIN(ax1, right(s, (s)->x1)), cy1 = MIN(ay1, below(s, (s)->y1));    \
    if (cx0 >= cx1 || cy0 >= cy1) return

static void raw_fill(Surf *s, int x0, int y0, int x1, int y1, u32 c) {
    CLIP(s, x0, y0, x1, y1);
    for (int j = cy0; j < cy1; j++) fill32(s->px + j * s->pw + cx0, c, cx1 - cx0);
}
static void raw_plot(Surf *s, int x, int y, u32 c, int a) {
    CLIP(s, x, y, x + 1, y + 1);
    u32 *p = s->px + cy0 * s->pw + cx0;
    *p = mix(*p, c, CLAMP(a, 0, 255));
}
static void raw_vspan(Surf *s, int x, float y0, float y1, u32 c, int a) { // antialiased ends
    float top = PX(s->y0), bottom = below(s, s->y1);
    int a0 = (int)(MAX(y0, top) * 256), a1 = (int)(MIN(y1, bottom) * 256);
    for (int y = a0 >> 8; y << 8 < a1; y++)
        raw_plot(s, x, y, c, (MIN(a1, (y + 1) << 8) - MAX(a0, y << 8)) * a >> 8);
}

// ---- shapes -------------------------------------------------------------------
void fill(Surf *s, int x, int y, int w, int h, u32 c) { raw_fill(s, PX(x), PX(y), right(s, x + w), below(s, y + h), c); }
void fill_a(Surf *s, int x, int y, int w, int h, u32 c, int a) {
    if (a <= 0) return;
    CLIP(s, PX(x), PX(y), right(s, x + w), below(s, y + h));
    for (int j = cy0; j < cy1; j++)
        for (u32 *p = s->px + j * s->pw + cx0, *e = p + cx1 - cx0; p < e; p++) *p = mix(*p, c, a);
}
// Darkens towards black, for shadows.
void shade(Surf *s, int x, int y, int w, int h, int a) {
    CLIP(s, PX(x), PX(y), right(s, x + w), below(s, y + h));
    u32 keep = 256 - a;
    for (int j = cy0; j < cy1; j++)
        for (u32 *p = s->px + j * s->pw + cx0, *e = p + cx1 - cx0; p < e; p++)
            *p = ((*p & 0xff00ff) * keep >> 8 & 0xff00ff) | ((*p & 0xff00) * keep >> 8 & 0xff00);
}
void hline(Surf *s, int x, int y, int w, u32 c) { raw_fill(s, PX(x), PX(y), right(s, x + w), PX(y) + HAIR, c); }
void vline(Surf *s, int x, int y, int h, u32 c) { raw_fill(s, PX(x), PX(y), PX(x) + HAIR, below(s, y + h), c); }
void frame(Surf *s, int x, int y, int w, int h, u32 c) {
    int x0 = PX(x), y0 = PX(y), x1 = right(s, x + w), y1 = below(s, y + h);
    raw_fill(s, x0, y0, x1, y0 + HAIR, c);
    raw_fill(s, x0, y1 - HAIR, x1, y1, c);
    raw_fill(s, x0, y0, x0 + HAIR, y1, c);
    raw_fill(s, x1 - HAIR, y0, x1, y1, c);
}
static int corner_inset(int r, int row) { // 24.8 fixed point
    if (row >= r) return 0;
    int dy = 2 * (r - row) - 1; // half pixels from the arc centre
    return 256 * r - isqrt((4 * r * r - dy * dy) << 14);
}
static void rounded(Surf *s, int x, int y, int w, int h, int r, u32 c, bool bottom) {
    int x0 = PX(x), y0 = PX(y), x1 = right(s, x + w), y1 = below(s, y + h);
    r = PX(r);
    if (x1 <= PX(s->x0) || x0 >= right(s, s->x1)) return;
    for (int j = MAX(y0, PX(s->y0)), end = MIN(y1, below(s, s->y1)); j < end; j++) {
        int in = corner_inset(r, bottom ? MIN(j - y0, y1 - 1 - j) : j - y0), px = (in + 255) >> 8;
        raw_fill(s, x0 + px, j, x1 - px, j + 1, c);
        if (in & 255) {
            raw_plot(s, x0 + px - 1, j, c, 256 - (in & 255));
            raw_plot(s, x1 - px, j, c, 256 - (in & 255));
        }
    }
}
void fill_round(Surf *s, int x, int y, int w, int h, int r, u32 c) { rounded(s, x, y, w, h, r, c, true); }
void fill_tab(Surf *s, int x, int y, int w, int h, int r, u32 c) { rounded(s, x, y, w, h, r, c, false); }
void blit(Surf *d, int x, int y, Surf *s) {
    int ox = PX(x), oy = PX(y);
    CLIP(d, ox, oy, MIN(right(d, x + s->w), ox + s->pw), MIN(below(d, y + s->h), oy + s->ph));
    for (int j = cy0; j < cy1; j++)
        copy32(d->px + j * d->pw + cx0, s->px + (j - oy) * s->pw + cx0 - ox, cx1 - cx0);
}
void grip(Surf *s, int x, int y, u32 c) { // three diagonals ending at the corner (x, y)
    int cx = PX(x) - 1, cy = PX(y) - 1;
    for (int i = 1; i <= 3; i++)
        for (int k = 0; k <= PX(4 * i); k++) raw_plot(s, cx - k, cy - PX(4 * i) + k, c, 255);
}
// Plots f over 0..1; both axes run from the bottom left of the box.
void graph(Surf *s, int x, int y, int w, int h, float (*f)(float), int thick, u32 c, int a) {
    int x0 = PX(x), pw = PX(x + w) - x0;
    float base = PX(y + h), ph = PX(h), half = thick * gfx_scale / 8.0f, prev = base - f(0) * ph;
    for (int i = 0; i < pw; i++) {
        float v = base - f((float)(i + 1) / pw) * ph;
        raw_vspan(s, x0 + i, MIN(v, prev) - half, MAX(v, prev) + half, c, a);
        prev = v;
    }
}

// ---- text ---------------------------------------------------------------------
int utf8_glyph(const char **p) {
    u8 c = *(*p)++;
    if (c < 0x80) return c >= 32 && c < 127 ? c - 32 : 0;
    int extra = c >= 0xf0 ? 3 : c >= 0xe0 ? 2 : 1;
    u32 v = c & (0x3f >> extra);
    while (extra-- && (**p & 0xc0) == 0x80) v = v << 6 | (*(*p)++ & 0x3f);
    for (int i = 0; i < LEN(extra_glyphs); i++)
        if (extra_glyphs[i] == v) return 95 + i;
    return '?' - 32;
}
int glyph_utf8(int g, char *b) {
    int v = g < 95 ? g + 32 : g - 95 < LEN(extra_glyphs) ? extra_glyphs[g - 95] : '?';
    if (v < 0x80) return b[0] = v, 1;
    if (v < 0x800) return b[0] = 0xc0 | v >> 6, b[1] = 0x80 | (v & 63), 2;
    return b[0] = 0xe0 | v >> 12, b[1] = 0x80 | (v >> 6 & 63), b[2] = 0x80 | (v & 63), 3;
}
int text_cols(const char *s) {
    int n = 0;
    for (; *s; s++) n += (*s & 0xc0) != 0x80;
    return n;
}
void draw_glyph(Surf *s, Font *f, int x, int y, int g, u32 c) {
    if (!g) return;
    int ox = PX(x), oy = PX(y), stride = (f->pw + 1) / 2;
    CLIP(s, ox, oy, ox + f->pw, oy + f->ph);
    const u8 *bits = f->bits + f->offs[g] + (cy0 - oy) * stride;
    // Text nearly always sits on one colour, so its 16 blends are kept.
    static u32 bg, fg, blend[16];
    u32 under = s->px[cy0 * s->pw + cx0];
    if (under != bg || c != fg || !blend[15]) {
        bg = under;
        fg = c;
        for (int v = 0; v < 16; v++) blend[v] = mix(bg, fg, v * 17);
        blend[15] = c | 0xff000000;
    }
    for (int j = cy0; j < cy1; j++, bits += stride) {
        u32 *row = s->px + j * s->pw;
        for (int i = cx0; i < cx1; i++) {
            int k = i - ox, v = bits[k >> 1];
            if (!(k & 1) && !v) { i++; continue; } // two empty pixels
            v = v >> ((k & 1) * 4) & 15;
            if (v) row[i] = v == 15 ? c : row[i] == bg ? blend[v] : mix(row[i], c, v * 17);
        }
    }
}
int text(Surf *s, Font *f, int x, int y, const char *str, u32 c) {
    for (; *str; x += f->w) draw_glyph(s, f, x, y, utf8_glyph(&str), c);
    return x;
}
int textf(Surf *s, Font *f, int x, int y, u32 c, const char *fmt, ...) {
    char b[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(b, sizeof b, fmt, ap);
    va_end(ap);
    return text(s, f, x, y, b, c);
}
void flush(int x, int y, int w, int h) {
    CLIP(&back, PX(x), PX(y), MIN(right(&back, x + w), screen.w), MIN(below(&back, y + h), screen.h));
    for (int j = cy0; j < cy1; j++)
        copy32(screen.px + j * screen.pw + cx0, back.px + j * back.pw + cx0, cx1 - cx0);
}

// ---- images ---------------------------------------------------------------------
struct image *image_find(const char *name) {
    struct node *dir = fs_find(NULL, "/usr/share/img"), *n = dir ? fs_child(dir, name) : NULL;
    return n ? (struct image *)n->data : NULL;
}
// Filters a picture to its exact size in real pixels.
static void resample(struct image *im, u32 *out, int pw, int ph) {
    const u8 *data = (const u8 *)(im->pal + im->colors);
    int fx = (im->w << 8) / pw, fy = (im->h << 8) / ph; // 24.8 source step
    for (int j = 0; j < ph; j++) {
        int v = MAX(0, j * fy + fy / 2 - 128), v0 = MIN(v >> 8, im->h - 1), v1 = MIN(v0 + 1, im->h - 1);
        const u8 *a = data + v0 * im->w, *b = data + v1 * im->w;
        for (int i = 0; i < pw; i++) {
            int u = MAX(0, i * fx + fx / 2 - 128), u0 = MIN(u >> 8, im->w - 1), u1 = MIN(u0 + 1, im->w - 1);
            u32 top = mix(im->pal[a[u0]], im->pal[a[u1]], u & 255), low = mix(im->pal[b[u0]], im->pal[b[u1]], u & 255);
            *out++ = mix(top, low, v & 255);
        }
    }
}
// Pixel art keeps hard edges. Pictures are filtered once and the result kept,
// since scrolling draws them again and again.
void draw_image(Surf *s, struct image *im, int x, int y, int w, int h, int f) {
    static struct { struct image *im; int pw, ph; u32 used, *px; } cache[3];
    static u32 clock;
    int ox = PX(x), oy = PX(y), pw = w * gfx_scale >> 2, ph = h * gfx_scale >> 2;
    CLIP(s, ox, oy, ox + pw, oy + ph);
    if (im->bpp == 1) {
        int stride = (im->w + 7) / 8;
        const u8 *data = (const u8 *)(im->pal + im->colors) + f % im->frames * stride * im->h;
        for (int j = cy0; j < cy1; j++) {
            const u8 *src = data + (j - oy) * im->h / ph * stride;
            u32 *row = s->px + j * s->pw;
            for (int i = cx0; i < cx1; i++) {
                int k = (i - ox) * im->w / pw;
                row[i] = im->pal[src[k >> 3] >> (7 - (k & 7)) & 1];
            }
        }
        return;
    }
    int hit = -1, oldest = 0;
    for (int i = 0; i < LEN(cache); i++) {
        if (cache[i].im == im && cache[i].pw == pw && cache[i].ph == ph) hit = i;
        if (cache[i].used < cache[oldest].used) oldest = i;
    }
    if (hit < 0) {
        hit = oldest;
        kfree(cache[hit].px);
        cache[hit].im = im;
        cache[hit].pw = pw;
        cache[hit].ph = ph;
        cache[hit].px = kmalloc(pw * ph * 4);
        resample(im, cache[hit].px, pw, ph);
    }
    cache[hit].used = ++clock;
    for (int j = cy0; j < cy1; j++)
        copy32(s->px + j * s->pw + cx0, cache[hit].px + (j - oy) * pw + cx0 - ox, cx1 - cx0);
}

// Any picture at any size: averaged when it shrinks, square pixels when it grows.
void draw_pixels(Surf *s, const u32 *px, int iw, int ih, int x, int y, int w, int h) {
    int ox = PX(x), oy = PX(y), pw = PX(x + w) - ox, ph = PX(y + h) - oy;
    if (pw < 1 || ph < 1) return;
    CLIP(s, ox, oy, ox + pw, oy + ph);
    for (int j = cy0; j < cy1; j++) {
        int v0 = (int)((float)(j - oy) * ih / ph), v1 = CLAMP((int)((float)(j - oy + 1) * ih / ph), v0 + 1, ih);
        u32 *row = s->px + j * s->pw;
        for (int i = cx0; i < cx1; i++) {
            int u0 = (int)((float)(i - ox) * iw / pw), u1 = CLAMP((int)((float)(i - ox + 1) * iw / pw), u0 + 1, iw);
            if (v0 >= ih || u0 >= iw) continue;
            u32 r = 0, g = 0, b = 0, n = 0;
            for (int v = v0; v < v1 && v < v0 + 6; v++)
                for (int u = u0; u < u1 && u < u0 + 6; u++, n++) { u32 c = px[v * iw + u]; r += c >> 16 & 255; g += c >> 8 & 255; b += c & 255; }
            row[i] = n <= 1 ? px[v0 * iw + u0] : (r / n) << 16 | (g / n) << 8 | b / n;
        }
    }
}

// ---- wallpaper: O(log n), drawn to scale -------------------------------------------
float curve_log(float t) { return t <= 0 ? 0 : log2f_(1 + t * 63) / 6; }
static float curve_line(float t) { return t; }
static float curve_square(float t) { return t * t; }
void draw_wallpaper(Surf *s) {
    int w = s->w, h = s->h, step = MAX(w / 16, 48), top = h * 44 / 100, span = h / 2;
    fill(s, 0, 0, w, h, 0x141415);
    for (int x = step; x < w; x += step) vline(s, x, 0, h, 0x1a1a1c);
    for (int y = h - step; y > 0; y -= step) hline(s, 0, y, w, 0x1a1a1c);
    if (!strcmp(settings.wallpaper, "plain")) fill(s, 0, 0, w, h, 0x141415);
    if (!strcmp(settings.wallpaper, "plain") || !strcmp(settings.wallpaper, "grid")) return;
    if (!strcmp(settings.wallpaper, "growth")) {
        graph(s, 0, top - span / 2, w + 1, span * 3 / 2, curve_square, 2, C_RED, 150);
        graph(s, 0, top - span / 2, w + 1, span * 3 / 2, curve_line, 2, C_BLUE, 150);
    }
    if (settings.wallpaper[0] == '/') { // a picture, cut to fill the screen
        struct node *n = fs_find(NULL, settings.wallpaper);
        int iw, ih;
        u32 *px = n ? picture_load(n, &iw, &ih) : NULL;
        if (px) {
            int pw = w, ph = ih * w / iw;
            if (ph < h) ph = h, pw = iw * h / ih;
            draw_pixels(s, px, iw, ih, (w - pw) / 2, (h - ph) / 2, pw, ph);
            fill_a(s, 0, 0, w, h, 0x141415, 90); // icons stay readable
            kfree(px);
            return;
        }
    }
    // A warm wash below the curve that fades out with depth.
    int depth = PX(h * 42 / 100), base = PX(top + span);
    for (int x = 0; x < s->pw; x++) {
        int y = base - (int)(curve_log((float)(x + 1) / s->pw) * PX(span));
        u32 *p = s->px + y * s->pw + x;
        for (int j = 0; j < depth && y + j < s->ph; j++, p += s->pw) *p = mix(*p, C_ACCENT_DIM, 42 - j * 42 / depth);
    }
    graph(s, 0, top, w + 1, span, curve_log, 9, C_ACCENT_DIM, 60);
    graph(s, 0, top, w + 1, span, curve_log, 2, C_ACCENT, 255);
}
