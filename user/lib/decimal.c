#include <string.h>
#include "decimal.h"

// A number in base 1e9: w[0] is the most significant word, and the first
// `point` words are the whole part. Halving and doubling are exact.
#define BASE 1000000000u
#define WORDS 300
struct dec { int n, point; uint32_t w[WORDS]; };

static void trim(struct dec *d) {
    int k = 0;
    while (k < d->n && !d->w[k]) k++;
    if (k) memmove(d->w, d->w + k, (d->n -= k) * 4), d->point -= k;
    while (d->n && !d->w[d->n - 1]) d->n--;
}
static void shift_left(struct dec *d, int bits) { // at most 29
    uint32_t carry = 0;
    for (int i = d->n - 1; i >= 0; i--) {
        uint64_t v = ((uint64_t)d->w[i] << bits) + carry;
        d->w[i] = div_small(&v, BASE);
        carry = v;
    }
    if (carry) memmove(d->w + 1, d->w, d->n++ * 4), d->w[0] = carry, d->point++;
    trim(d);
}
static void shift_right(struct dec *d, int bits) { // at most 9
    uint32_t carry = 0;
    for (int i = 0; i < d->n; i++) {
        uint32_t v = d->w[i];
        d->w[i] = (v >> bits) + carry;
        carry = (v & ((1u << bits) - 1)) * (BASE >> bits);
    }
    if (carry && d->n < WORDS - 1) d->w[d->n++] = carry;
    trim(d);
}
int __digits(double v, char *digits, int *count) {
    union { double d; uint64_t u; } x = {v};
    int e = x.u >> 52 & 2047, n = 0;
    uint64_t m = x.u & ((1ull << 52) - 1);
    if (e) m |= 1ull << 52;
    else e = 1;
    e -= 1075;
    struct dec d = {.point = 3};
    for (int i = 2; i >= 0; i--) d.w[i] = div_small(&m, BASE);
    d.n = 3;
    trim(&d);
    for (int k = e; k > 0; k -= 29) shift_left(&d, k < 29 ? k : 29);
    for (int k = -e; k > 0; k -= 9) shift_right(&d, k < 9 ? k : 9);
    for (int i = 0; i < d.n; i++) {
        uint32_t w = d.w[i];
        for (int k = 8; k >= 0; k--, w /= 10) digits[n + k] = '0' + w % 10;
        n += 9;
    }
    int lead = 0;
    while (lead < n && digits[lead] == '0') lead++;
    while (n > lead && digits[n - 1] == '0') n--;
    memmove(digits, digits + lead, n - lead);
    *count = n - lead;
    return d.point * 9 - lead;
}
// range: set to 1 for overflow, -1 for underflow.
double __from_digits(const char *s, int n, int exponent, int *range) {
    union { uint64_t u; double d; } r = {0};
    while (n && *s == '0') s++, n--, exponent--;
    if (!n) return 0;
    if (exponent > 310) { *range = 1; r.u = 2047ull << 52; return r.d; }
    if (exponent < -330) { *range = -1; return 0; }
    struct dec d = {0};
    int whole = exponent >= 0 ? (exponent + 8) / 9 : -(-exponent / 9), pad = whole * 9 - exponent;
    d.point = whole;
    for (int at = -pad; at < n && d.n < 120; d.n++) { // 1000 digits are more than ever matter
        uint32_t w = 0;
        for (int k = 0; k < 9; k++, at++) w = w * 10 + (at >= 0 && at < n ? s[at] - '0' : 0);
        d.w[d.n] = w;
    }
    trim(&d);
    // Scale until the whole part has exactly 53 bits, or the exponent bottoms out.
    int e = 0;
    for (;;) {
        uint64_t v = 0;
        bool big = d.point > 2;
        for (int i = 0; !big && i < d.point; i++) v = v * BASE + (i < d.n ? d.w[i] : 0);
        if (big || v >> 53) {
            int by = 1;
            while (!big && by < 9 && v >> (53 + by)) by++;
            if (big) by = 9;
            shift_right(&d, by);
            e += by;
        } else if (!(v >> 52) && e > -1074) {
            int by = 1;
            while (by < 29 && !(v << by >> 52) && e - by > -1074) by++;
            shift_left(&d, by);
            e -= by;
        } else if (e < -1074) { // too small for full precision
            int by = -1074 - e < 9 ? -1074 - e : 9;
            shift_right(&d, by);
            e += by;
        } else {
            // Round to nearest, ties to even.
            int first = d.point < 0 ? -1 : d.point, half = 0;
            if (first >= 0 && first < d.n)
                half = d.w[first] > BASE / 2 || (d.w[first] == BASE / 2 && d.n > first + 1) ? 2 : d.w[first] == BASE / 2;
            if (half == 2 || (half == 1 && (v & 1))) v++;
            if (v >> 53) v >>= 1, e++;
            if (!v) { *range = -1; return 0; }
            if (e + 1075 >= 2047) { *range = 1; r.u = 2047ull << 52; return r.d; }
            r.u = v >> 52 ? (uint64_t)(e + 1075) << 52 | (v & ((1ull << 52) - 1)) : v;
            if (!(v >> 52)) *range = -1;
            return r.d;
        }
    }
}
