// Exact conversion between doubles and decimal digits.
#pragma once
#include <stdbool.h>
#include <stdint.h>
// Divides *n by d in place and returns the remainder.
static inline uint32_t div_small(uint64_t *n, uint32_t d) {
    uint32_t hi = *n >> 32, lo = *n, q = hi / d, r = hi % d;
    __asm__("divl %2" : "+a"(lo), "+d"(r) : "r"(d));
    *n = (uint64_t)q << 32 | lo;
    return r;
}
#define DIGITS_MAX 1200
// All digits of v > 0, without leading or trailing zeros. v is 0.DIGITS times 10 to the result.
int __digits(double v, char *digits, int *count);
double __from_digits(const char *digits, int n, int exponent, int *range);
