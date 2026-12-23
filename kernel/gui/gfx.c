// Software rendering into 32-bit surfaces.
#include "os.h"
#include "fonts.h"

Font F_TEXT, F_BOLD, F_HEAD, F_LOGO;
Surf screen, back;
extern const u8 fonts_blob[];

// Bochs/QEMU/v86 adapters accept any size; elsewhere we keep the VBE mode.
static void dispi(u16 reg, u16 v) { outw(0x1ce, reg); outw(0x1cf, v); }
void gfx_init(void) {
    struct bootinfo *b = BOOTINFO;
    int w = b->width, h = b->height, stride = b->pitch / 4;
    outw(0x1ce, 0);
    if ((inw(0x1cf) & 0xfff0) == 0xb0c0 && b->want_w >= 320 && b->want_h >= 320) {
        w = MIN(b->want_w, 1920u) & ~7;
        h = MIN(b->want_h, 1200u);
        stride = w;
        dispi(4, 0);
        dispi(1, w);
        dispi(2, h);
        dispi(3, 32);
        dispi(4, 0x41);
    }
    screen = (Surf){(u32 *)b->fb, stride, h, 0, 0, w, h};
    back = surf_new(w, h);
    Font *fonts[] = {&F_TEXT, &F_BOLD, &F_HEAD, &F_LOGO};
    const u32 *p = (const u32 *)fonts_blob;
    for (int i = 0; i < NFONTS; i++, p += 2 + NGLYPHS) *fonts[i] = (Font){p[0], p[1], p + 2, fonts_blob};
    klog("video: %dx%dx32 at %08x", w, h, b->fb);
}
Surf surf_new(int w, int h) { return (Surf){kmalloc(w * h * 4), w, h, 0, 0, w, h}; }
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
#define CLIP(s, x, y, w, h)                      \
    int cx0 = MAX(x, (s)->x0), cy0 = MAX(y, (s)->y0); \
    int cx1 = MIN((x) + (w), (s)->x1), cy1 = MIN((y) + (h), (s)->y1); \
    if (cx0 >= cx1 || cy0 >= cy1) return

void fill(Surf *s, int x, int y, int w, int h, u32 c) {
    CLIP(s, x, y, w, h);
    for (int j = cy0; j < cy1; j++) fill32(s->px + j * s->w + cx0, c, cx1 - cx0);
}
void fill_a(Surf *s, int x, int y, int w, int h, u32 c, int a) {
    if (a <= 0) return;
    CLIP(s, x, y, w, h);
    for (int j = cy0; j < cy1; j++)
        for (u32 *p = s->px + j * s->w + cx0, *e = p + cx1 - cx0; p < e; p++) *p = mix(*p, c, a);
}
void frame(Surf *s, int x, int y, int w, int h, u32 c) {
    fill(s, x, y, w, 1, c);
    fill(s, x, y + h - 1, w, 1, c);
    fill(s, x, y, 1, h, c);
    fill(s, x + w - 1, y, 1, h, c);
}
void plot_a(Surf *s, int x, int y, u32 c, int a) {
    if (x < s->x0 || x >= s->x1 || y < s->y0 || y >= s->y1 || a <= 0) return;
    u32 *p = s->px + y * s->w + x;
    *p = mix(*p, c, MIN(a, 255));
}
int corner_inset(int r, int row) {
    if (row >= r) return 0;
    int dy = 2 * (r - row) - 1; // half pixels from the arc centre
    return 256 * r - isqrt((4 * r * r - dy * dy) << 14);
}
void fill_round(Surf *s, int x, int y, int w, int h, int r, u32 c) {
    for (int j = 0; j < h; j++) {
        int in = corner_inset(r, MIN(j, h - 1 - j)), px = (in + 255) >> 8;
        fill(s, x + px, y + j, w - 2 * px, 1, c);
        if (in & 255) {
            plot_a(s, x + px - 1, y + j, c, 256 - (in & 255));
            plot_a(s, x + w - px, y + j, c, 256 - (in & 255));
        }
    }
}
void blit(Surf *d, int x, int y, Surf *s) {
    CLIP(d, x, y, s->w, s->h);
    for (int j = cy0; j < cy1; j++)
        copy32(d->px + j * d->w + cx0, s->px + (j - y) * s->w + cx0 - x, cx1 - cx0);
}
void vspan(Surf *s, int x, float y0, float y1, u32 c, int a) {
    if (x < s->x0 || x >= s->x1 || y1 <= s->y0 || y0 >= s->y1) return;
    y0 = MAX(y0, (float)s->y0);
    y1 = MIN(y1, (float)s->y1);
    int a0 = (int)(y0 * 256), a1 = (int)(y1 * 256);
    for (int y = a0 >> 8; y << 8 < a1; y++) {
        int cover = MIN(a1, (y + 1) << 8) - MAX(a0, y << 8);
        plot_a(s, x, y, c, cover * a >> 8);
    }
}
void line(Surf *s, int x0, int y0, int x1, int y1, u32 c) {
    int dx = x1 > x0 ? x1 - x0 : x0 - x1, dy = y1 > y0 ? y0 - y1 : y1 - y0;
    int sx = x0 < x1 ? 1 : -1, sy = y0 < y1 ? 1 : -1, err = dx + dy;
    for (;;) {
        plot_a(s, x0, y0, c, 255);
        if (x0 == x1 && y0 == y1) return;
        int e2 = 2 * err;
        if (e2 >= dy) err += dy, x0 += sx;
        if (e2 <= dx) err += dx, y0 += sy;
    }
}

// ---- text ---------------------------------------------------------------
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
int text_cols(const char *s) {
    int n = 0;
    for (; *s; s++) n += (*s & 0xc0) != 0x80;
    return n;
}
static void glyph_a(Surf *s, Font *f, int x, int y, int g, u32 c, int alpha) {
    if (!g || !f->offs[g]) return;
    CLIP(s, x, y, f->w, f->h);
    int stride = (f->w + 1) / 2;
    const u8 *bits = f->bits + f->offs[g] + (cy0 - y) * stride;
    for (int j = cy0; j < cy1; j++, bits += stride) {
        u32 *row = s->px + j * s->w;
        for (int i = cx0; i < cx1; i++) {
            int k = i - x, v = bits[k >> 1] >> ((k & 1) * 4) & 15;
            if (v) row[i] = v == 15 && alpha == 255 ? c : mix(row[i], c, v * 17 * alpha / 255);
        }
    }
}
void draw_glyph(Surf *s, Font *f, int x, int y, int g, u32 c) { glyph_a(s, f, x, y, g, c, 255); }
void text_a(Surf *s, Font *f, int x, int y, const char *str, u32 c, int a) {
    for (; *str; x += f->w) glyph_a(s, f, x, y, utf8_glyph(&str), c, a);
}
int text(Surf *s, Font *f, int x, int y, const char *str, u32 c) {
    for (; *str; x += f->w) glyph_a(s, f, x, y, utf8_glyph(&str), c, 255);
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
    CLIP(&back, x, y, w, h);
    for (int j = cy0; j < cy1; j++)
        copy32(screen.px + j * screen.w + cx0, back.px + j * back.w + cx0, cx1 - cx0);
}

// ---- images -----------------------------------------------------------------
struct image *image_find(const char *name) {
    struct node *dir = fs_find(NULL, "/usr/share/img"), *n = dir ? fs_child(dir, name) : NULL;
    return n ? (struct image *)n->data : NULL;
}
void draw_image(Surf *s, struct image *im, int x, int y, int f, int scale) {
    const u8 *data = (const u8 *)(im->pal + im->colors);
    int stride = im->bpp == 1 ? (im->w + 7) / 8 : im->w;
    data += f % im->frames * stride * im->h;
    CLIP(s, x, y, im->w * scale, im->h * scale);
    for (int j = cy0; j < cy1; j++) {
        const u8 *src = data + (j - y) / scale * stride;
        u32 *row = s->px + j * s->w;
        for (int i = cx0; i < cx1; i++) {
            int k = (i - x) / scale;
            row[i] = im->pal[im->bpp == 1 ? src[k >> 3] >> (7 - (k & 7)) & 1 : src[k]];
        }
    }
}

// ---- wallpaper: O(log n), drawn to scale --------------------------------------
float curve_log(float t) { return t <= 0 ? 0 : log2f_(1 + t * 63) / 6; }
void draw_wallpaper(Surf *s) {
    int w = s->w, h = s->h, step = MAX(w / 16, 48);
    fill(s, 0, 0, w, h, 0x141415);
    for (int x = step; x < w; x += step) fill(s, x, 0, 1, h, 0x1a1a1c);
    for (int y = h - step; y > 0; y -= step) fill(s, 0, y, w, 1, 0x1a1a1c);
    float base = h * 0.94f, span = h * 0.5f, prev = base;
    for (int x = 0; x < w; x++) {
        float y = base - curve_log((float)(x + 1) / w) * span;
        // a warm wash below the curve that fades out with depth
        for (int j = (int)y; j < h; j++) {
            int a = 42 - (int)((j - y) * 42 / (h * 0.42f));
            if (a <= 0) break;
            plot_a(s, x, j, C_RUST, a);
        }
        vspan(s, x, MIN(y, prev) - 4, MAX(y, prev) + 5, C_RUST, 60);
        vspan(s, x, MIN(y, prev) - 1, MAX(y, prev) + 1.5f, C_ORANGE, 255);
        prev = y;
    }
}
