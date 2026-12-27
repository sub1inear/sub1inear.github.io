// Pictures as plain pixels: read from this OS's own format or BMP, written as BMP.
#include "os.h"

u32 *picture_load(struct node *n, int *w, int *h) { // kmalloc'd, or NULL
    if (n->dir || n->gen || !fs_load(n) || n->size < 54) return NULL;
    const u8 *d = n->data;
    char path[256];
    fs_path(n, path, sizeof path);
    if (starts(path, "/usr/share/img/")) {
        const struct image *im = (const struct image *)d;
        const u8 *px = (const u8 *)(im->pal + im->colors);
        u32 *out = kmalloc((*w = im->w) * (*h = im->h) * 4);
        for (int i = 0; i < *w * *h; i++)
            out[i] = im->pal[im->bpp == 8 ? px[i] : px[i / *w * ((*w + 7) / 8) + i % *w / 8] >> (7 - i % *w % 8) & 1];
        return out;
    }
    if (d[0] != 'B' || d[1] != 'M') return NULL;
    u32 at = *(const u32 *)(d + 10), header = *(const u32 *)(d + 14);
    int bw = *(const int *)(d + 18), bh = *(const int *)(d + 22), bpp = *(const u16 *)(d + 28), packing = *(const int *)(d + 30);
    bool down = bh < 0;
    bh = ABS(bh);
    if (bw < 1 || bh < 1 || bw > 8000 || bh > 8000 || (bpp != 24 && bpp != 32 && bpp != 8) || (packing && packing != 3)) return NULL;
    u32 stride = (bw * bpp / 8 + 3) & ~3u;
    if (at > n->size || stride > (n->size - at) / bh || (bpp == 8 && 14 + header + 1024 > at)) return NULL;
    u32 *out = kmalloc_try(bw * bh * 4);
    if (!out) return NULL;
    for (int y = 0; y < bh; y++) {
        const u8 *row = d + at + (down ? y : bh - 1 - y) * stride;
        for (int x = 0; x < bw; x++)
            if (bpp == 8) out[y * bw + x] = *(const u32 *)(d + 14 + header + row[x] * 4) & 0xffffff;
            else { const u8 *q = row + x * bpp / 8; out[y * bw + x] = q[0] | q[1] << 8 | q[2] << 16; }
    }
    *w = bw;
    *h = bh;
    return out;
}
bool picture_save(struct node *n, const u32 *px, int w, int h) {
    u32 stride = (w * 3 + 3) & ~3u, size = 54 + stride * h;
    u8 *b = kmalloc_try(size);
    if (!b) return false;
    memset(b, 0, size);
    b[0] = 'B', b[1] = 'M';
    *(u32 *)(b + 2) = size;
    *(u32 *)(b + 10) = 54;
    *(u32 *)(b + 14) = 40;
    *(int *)(b + 18) = w;
    *(int *)(b + 22) = h;
    *(u16 *)(b + 26) = 1;
    *(u16 *)(b + 28) = 24;
    *(u32 *)(b + 34) = stride * h;
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            u8 *q = b + 54 + (h - 1 - y) * stride + x * 3;
            u32 c = px[y * w + x];
            q[0] = c, q[1] = c >> 8, q[2] = c >> 16;
        }
    bool ok = fs_write(n, b, size, false);
    kfree(b);
    return ok;
}
