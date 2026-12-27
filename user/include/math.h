#ifndef _MATH_H
#define _MATH_H
extern const double __huge_val;
#define HUGE_VAL __huge_val
double acos(double x), asin(double x), atan(double x), atan2(double y, double x), cos(double x), sin(double x), tan(double x);
double cosh(double x), sinh(double x), tanh(double x), exp(double x), frexp(double x, int *e), ldexp(double x, int e);
double log(double x), log10(double x), modf(double x, double *whole), pow(double x, double y), sqrt(double x);
double ceil(double x), fabs(double x), floor(double x), fmod(double x, double y);
#endif
