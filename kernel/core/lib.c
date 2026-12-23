// The bits of libc a kernel misses most.
#include "os.h"

void *memcpy(void *d, const void *s, size_t n) {
    void *r = d;
    size_t words = n >> 2;
    __asm__ volatile("rep movsl" : "+D"(d), "+S"(s), "+c"(words)::"memory");
    n &= 3;
    __asm__ volatile("rep movsb" : "+D"(d), "+S"(s), "+c"(n)::"memory");
    return r;
}
void *memmove(void *d, const void *s, size_t n) {
    if ((u8 *)d <= (const u8 *)s || (u8 *)d >= (const u8 *)s + n) return memcpy(d, s, n);
    u8 *dd = (u8 *)d + n - 1;
    const u8 *ss = (const u8 *)s + n - 1;
    __asm__ volatile("std; rep movsb; cld" : "+D"(dd), "+S"(ss), "+c"(n)::"memory");
    return d;
}
void *memset(void *d, int c, size_t n) {
    void *r = d;
    u32 v = (u8)c * 0x01010101u;
    size_t words = n >> 2;
    __asm__ volatile("rep stosl" : "+D"(d), "+c"(words) : "a"(v) : "memory");
    n &= 3;
    __asm__ volatile("rep stosb" : "+D"(d), "+c"(n) : "a"(v) : "memory");
    return r;
}
void fill32(u32 *d, u32 v, int n) {
    __asm__ volatile("rep stosl" : "+D"(d), "+c"(n) : "a"(v) : "memory");
}
void copy32(u32 *d, const u32 *s, int n) {
    __asm__ volatile("rep movsl" : "+D"(d), "+S"(s), "+c"(n)::"memory");
}
int memcmp(const void *a, const void *b, size_t n) {
    const u8 *x = a, *y = b;
    for (; n; n--, x++, y++)
        if (*x != *y) return *x - *y;
    return 0;
}
int strlen(const char *s) {
    const char *p = s;
    while (*p) p++;
    return p - s;
}
int strcmp(const char *a, const char *b) {
    while (*a && *a == *b) a++, b++;
    return (u8)*a - (u8)*b;
}
int strncmp(const char *a, const char *b, int n) {
    for (; n > 0; n--, a++, b++)
        if (*a != *b || !*a) return (u8)*a - (u8)*b;
    return 0;
}
char *strchr(const char *s, int c) {
    for (;; s++) {
        if (*s == (char)c) return (char *)s;
        if (!*s) return NULL;
    }
}
char *strstr(const char *s, const char *sub) {
    int n = strlen(sub);
    for (; *s; s++)
        if (!strncmp(s, sub, n)) return (char *)s;
    return n ? NULL : (char *)s;
}
void strlcpy(char *d, const char *s, int cap) {
    int i = 0;
    for (; i < cap - 1 && s[i]; i++) d[i] = s[i];
    if (cap > 0) d[i] = 0;
}
bool starts(const char *s, const char *prefix) { return !strncmp(s, prefix, strlen(prefix)); }
int atoi(const char *s) {
    int v = 0, neg = *s == '-';
    for (s += neg; *s >= '0' && *s <= '9'; s++) v = v * 10 + *s - '0';
    return neg ? -v : v;
}

// Supports %s %c %d %u %x %% with '-', '0' and width (or '*').
int vsnprintf(char *buf, int cap, const char *fmt, va_list ap) {
    int n = 0;
#define PUT(ch) do { if (n < cap - 1) buf[n++] = (ch); } while (0)
    for (; *fmt; fmt++) {
        if (*fmt != '%') { PUT(*fmt); continue; }
        bool left = false, zero = false;
        int width = 0;
        for (fmt++; *fmt == '-' || *fmt == '0'; fmt++) *fmt == '-' ? (left = true) : (zero = true);
        if (*fmt == '*') {
            width = va_arg(ap, int);
            fmt++;
        } else
            for (; *fmt >= '0' && *fmt <= '9'; fmt++) width = width * 10 + *fmt - '0';
        char tmp[16];
        const char *s = tmp;
        int len = 0, pad;
        if (*fmt == 's') {
            s = va_arg(ap, const char *);
            if (!s) s = "(null)";
            len = strlen(s);
            pad = width - text_cols(s);
        } else if (*fmt == 'c') {
            tmp[0] = va_arg(ap, int);
            len = 1;
            pad = width - 1;
        } else if (*fmt == 'd' || *fmt == 'u' || *fmt == 'x') {
            u32 v = va_arg(ap, u32), base = *fmt == 'x' ? 16 : 10;
            bool neg = *fmt == 'd' && (int)v < 0;
            if (neg) v = -v;
            char *p = tmp + sizeof tmp;
            do *--p = "0123456789abcdef"[v % base]; while (v /= base);
            if (neg && !zero) *--p = '-';
            s = p;
            len = tmp + sizeof tmp - p;
            pad = width - len;
        } else {
            tmp[0] = *fmt;
            len = 1;
            pad = 0;
            if (!*fmt) break;
        }
        if (!left) for (; pad > 0; pad--) PUT(zero ? '0' : ' ');
        for (int i = 0; i < len; i++) PUT(s[i]);
        if (left) for (; pad > 0; pad--) PUT(' ');
    }
#undef PUT
    if (cap > 0) buf[n] = 0;
    return n;
}
int snprintf(char *buf, int cap, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, cap, fmt, ap);
    va_end(ap);
    return n;
}

static u32 rng = 2463534242u;
void rnd_seed(u32 s) { rng = s ? s : 1; }
u32 rnd(void) {
    rng ^= rng << 13;
    rng ^= rng >> 17;
    return rng ^= rng << 5;
}
int rnd_range(int lo, int hi) { return hi <= lo ? lo : lo + (int)(rnd() % (u32)(hi - lo)); }

float log2f_(float x) {
    float r;
    __asm__("fyl2x" : "=t"(r) : "0"(x), "u"(1.0f) : "st(1)");
    return r;
}
float sqrtf_(float x) {
    __asm__("fsqrt" : "+t"(x));
    return x;
}
int isqrt(int v) { return v <= 0 ? 0 : (int)sqrtf_((float)v); }
