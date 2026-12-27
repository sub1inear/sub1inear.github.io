// The x87 does the hard parts.
#include <errno.h>
#include <math.h>
#include <stdint.h>

typedef union { double d; uint64_t u; } bits;
const double __huge_val = __builtin_huge_val();
static double nan_(void) { errno = EDOM; return (bits){.u = 0x7ff8ull << 48}.d; }
static int is_nan(double x) { return x != x; }
static int is_inf(double x) { return x == __huge_val || x == -__huge_val; }

double fabs(double x) { __asm__("fabs" : "+t"(x)); return x; }
double sqrt(double x) {
    if (x < 0) return nan_();
    __asm__("fsqrt" : "+t"(x));
    return x;
}
static double round_as(double x, uint16_t mode) {
    uint16_t old, cw;
    __asm__ volatile("fnstcw %0" : "=m"(old));
    cw = (old & ~0xc00) | mode;
    __asm__ volatile("fldcw %1; frndint; fldcw %2" : "+t"(x) : "m"(cw), "m"(old));
    return x;
}
double floor(double x) { return round_as(x, 0x400); }
double ceil(double x) { return round_as(x, 0x800); }
double modf(double x, double *whole) {
    *whole = round_as(x, 0xc00);
    return is_inf(x) ? 0 : x - *whole;
}
double fmod(double x, double y) {
    if (y == 0 || is_inf(x)) return nan_();
    __asm__ volatile("1: fprem; fnstsw %%ax; testb $4, %%ah; jnz 1b" : "+t"(x) : "u"(y) : "ax", "cc");
    return x;
}
double frexp(double x, int *e) {
    bits b = {x};
    int k = b.u >> 52 & 2047;
    *e = 0;
    if (x == 0 || k == 2047) return x;
    if (!k) b.d = x * 18014398509481984.0, k = (int)(b.u >> 52 & 2047) - 54; // 2^54
    *e = k - 1022;
    b.u = (b.u & ~(2047ull << 52)) | 1022ull << 52;
    return b.d;
}
double ldexp(double x, int e) {
    volatile double r; // rounds to a double
    long double v;
    if (e > 5000) e = 5000;
    if (e < -5000) e = -5000;
    __asm__("fscale" : "=t"(v) : "0"((long double)x), "u"((long double)e));
    r = v;
    if (x != 0 && !is_inf(x) && (is_inf(r) || r == 0)) errno = ERANGE;
    return r;
}
static long double exp2l_(long double x) { // 2^x
    long double n = x, r;
    __asm__("frndint" : "+t"(n));
    x -= n;
    __asm__("f2xm1" : "+t"(x)); // 2^x - 1, for |x| <= 1
    __asm__("fscale" : "=t"(r) : "0"(x + 1), "u"(n));
    return r;
}
static long double log2l_(long double x) { // of x > 0
    long double r;
    __asm__("fyl2x" : "=t"(r) : "0"(x), "u"(1.0L) : "st(1)");
    return r;
}
static long double constant_l2e(void) { long double r; __asm__("fldl2e" : "=t"(r)); return r; }
static long double constant_ln2(void) { long double r; __asm__("fldln2" : "=t"(r)); return r; }
static long double constant_lg2(void) { long double r; __asm__("fldlg2" : "=t"(r)); return r; }
double exp(double x) {
    if (is_nan(x)) return x;
    if (x > 709.782712893384) { if (!is_inf(x)) errno = ERANGE; return __huge_val; }
    if (x < -745.2) { if (!is_inf(x)) errno = ERANGE; return 0; }
    // Splitting x keeps the product with log2(e) accurate.
    long double n = round_as(x * 1.4426950408889634, 0);
    long double r = (x - n * 0.693145751953125L) - n * 1.42860682030941723212e-6L;
    return ldexp(1, (int)n) * exp2l_(r * constant_l2e());
}
double log(double x) {
    if (is_nan(x) || x == __huge_val) return x;
    if (x < 0) return nan_();
    if (x == 0) { errno = ERANGE; return -__huge_val; }
    return log2l_(x) * constant_ln2();
}
double log10(double x) {
    if (is_nan(x) || x == __huge_val) return x;
    if (x < 0) return nan_();
    if (x == 0) { errno = ERANGE; return -__huge_val; }
    double r = log2l_(x) * constant_lg2(), n = round_as(r, 0);
    // Powers of ten come out whole, even where the hardware is a little off.
    return r != n && fabs(r - n) < 1e-12 && fabs(n) < 300 && pow(10, n) == x ? n : r;
}
double pow(double x, double y) {
    if (y == 0 || x == 1) return 1;
    if (is_nan(x) || is_nan(y)) return x + y;
    int whole = floor(y) == y, odd = whole && fabs(y) < 9007199254740992.0 && fmod(y, 2) != 0;
    if (x == 0) {
        if (y < 0) { errno = ERANGE; return odd && (bits){x}.u >> 63 ? -__huge_val : __huge_val; }
        return odd ? x : 0;
    }
    if (is_inf(y)) {
        double a = fabs(x);
        return a == 1 ? 1 : (a > 1) == (y > 0) ? __huge_val : 0;
    }
    if (is_inf(x)) return y < 0 ? 0 : x < 0 && odd ? -__huge_val : __huge_val;
    if (x < 0 && !whole) return nan_();
    if (whole && fabs(y) <= 64) { // exact when the result is
        long double r = 1, b = x;
        for (int n = fabs(y); n; n >>= 1, b *= b)
            if (n & 1) r *= b;
        volatile double v = y < 0 ? 1 / r : r;
        if (is_inf(v) || v == 0) errno = ERANGE;
        return v;
    }
    int e;
    long double m = frexp(fabs(x), &e);
    if (m < 0.70710678118654752) m *= 2, e--;
    // y * (e + log2 m), with the whole part taken out before rounding can hurt.
    long double t = y * (long double)e, f = y * log2l_(m);
    if (t + f > 1100 || t + f < -1200) { errno = ERANGE; return t + f < 0 ? 0 : x < 0 && odd ? -__huge_val : __huge_val; }
    double n = round_as(t + f, 0);
    double r = ldexp(exp2l_((t - n) + f), (int)n);
    return x < 0 && odd ? -r : r;
}

// fsin and friends only take up to 2^63, and drift long before that.
static double reduce(double x) {
    if (fabs(x) < 1e9) return x;
    long double pi2 = 6.28318530717958647693L;
    __asm__ volatile("1: fprem1; fnstsw %%ax; testb $4, %%ah; jnz 1b" : "+t"(x) : "u"(pi2) : "ax", "cc");
    return x;
}
double sin(double x) { if (is_inf(x)) return nan_(); x = reduce(x); __asm__("fsin" : "+t"(x)); return x; }
double cos(double x) { if (is_inf(x)) return nan_(); x = reduce(x); __asm__("fcos" : "+t"(x)); return x; }
double tan(double x) {
    if (is_inf(x)) return nan_();
    x = reduce(x);
    double one, r;
    __asm__("fptan" : "=t"(one), "=u"(r) : "0"(x));
    return r / one;
}
double atan2(double y, double x) {
    double r;
    __asm__("fpatan" : "=t"(r) : "0"(x), "u"(y) : "st(1)");
    return r;
}
double atan(double x) { return atan2(x, 1); }
double asin(double x) { return fabs(x) > 1 ? nan_() : atan2(x, sqrt((1 - x) * (1 + x))); }
double acos(double x) { return fabs(x) > 1 ? nan_() : atan2(sqrt((1 - x) * (1 + x)), x); }
double sinh(double x) {
    double a = fabs(x);
    if (a < 0.3) { // where the two halves would cancel
        double t = x, sum = x;
        for (int i = 2; i < 16; i += 2) sum += t *= x * x / (i * (i + 1));
        return sum;
    }
    double e = exp(a / 2), r = a > 40 ? e / 2 * e : (e * e - 1 / (e * e)) / 2;
    return x < 0 ? -r : r;
}
double cosh(double x) { double e = exp(fabs(x) / 2); return fabs(x) > 40 ? e / 2 * e : (e * e + 1 / (e * e)) / 2; }
double tanh(double x) { return x > 22 ? 1 : x < -22 ? -1 : sinh(x) / cosh(x); }
