#ifndef YVAK_MATH_H
#define YVAK_MATH_H
#ifdef __cplusplus
extern "C" {
#endif
typedef double double_t;
typedef float float_t;
#define NAN __builtin_nan("")
#define INFINITY __builtin_inf()
#define HUGE_VAL __builtin_huge_val()
#define HUGE_VALF __builtin_huge_valf()
#define FP_NAN 0
#define FP_INFINITE 1
#define FP_ZERO 2
#define FP_SUBNORMAL 3
#define FP_NORMAL 4
#define fpclassify(x) __builtin_fpclassify(FP_NAN, FP_INFINITE, FP_NORMAL, FP_SUBNORMAL, FP_ZERO, x)
#define isnan(x) __builtin_isnan(x)
#define isinf(x) __builtin_isinf(x)
#define isfinite(x) __builtin_isfinite(x)
#define isnormal(x) __builtin_isnormal(x)
#define signbit(x) __builtin_signbit(x)
#define isgreater(x, y) __builtin_isgreater(x, y)
#define isless(x, y) __builtin_isless(x, y)
#define isunordered(x, y) __builtin_isunordered(x, y)
#define M_PI 3.14159265358979323846
#define M_E 2.7182818284590452354
#define M_LN2 0.69314718055994530942
#define M_LN10 2.30258509299404568402
#define M_LOG2E 1.4426950408889634074
#define M_LOG10E 0.43429448190325182765
#define M_SQRT2 1.41421356237309504880
#define M_SQRT1_2 0.70710678118654752440
double acos(double), acosh(double), asin(double), asinh(double), atan(double), atan2(double, double), atanh(double);
double cbrt(double), ceil(double), copysign(double, double), cos(double), cosh(double), exp(double), expm1(double);
double fabs(double), floor(double), fmod(double, double), frexp(double, int*), hypot(double, double);
double log(double), log10(double), log1p(double), log2(double), modf(double, double*), pow(double, double);
double round(double), scalbn(double, int), sin(double), sinh(double), sqrt(double), tan(double), tanh(double), trunc(double);
double ldexp(double, int), fmin(double, double), fmax(double, double), rint(double), nearbyint(double);
long lrint(double);
float fabsf(float), sqrtf(float), frexpf(float, int*), ldexpf(float, int);
#ifdef __cplusplus
}
#endif
#endif
