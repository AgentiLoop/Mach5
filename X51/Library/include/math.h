#ifndef X51_MATH_H
#define X51_MATH_H
#define M_PI 3.14159265358979323846
#ifdef __clang__
#define HUGE_VAL __builtin_huge_val()
#define INFINITY __builtin_inff()
#define NAN __builtin_nanf("")
#define isnan(x) __builtin_isnan(x)
#define isinf(x) __builtin_isinf(x)
#define isfinite(x) __builtin_isfinite(x)
#define signbit(x) __builtin_signbit(x)
#else   // X51's own compiler has none of these
#define HUGE_VAL (1e308 * 10)
#define INFINITY HUGE_VAL
#define NAN (HUGE_VAL - HUGE_VAL)
static inline int isnan(double x) { return x != x; }
static inline int isinf(double x) { return x == HUGE_VAL || x == -HUGE_VAL; }
static inline int isfinite(double x) { return x - x == 0; }
static inline int signbit(double x) { union { double value; unsigned long bits; } number = { x }; return (int)(number.bits >> 63); }
#endif
double copysign(double x, double sign);
double floor(double x);
double ceil(double x);
double trunc(double x);
double round(double x);         // halves go away from 0
double rint(double x);          // halves go to the even one
long lrint(double x);
double fmod(double x, double y);
double fmin(double x, double y);
double fmax(double x, double y);
double fma(double x, double y, double z);         // x * y + z, rounded once
double frexp(double x, int *exponent);
double scalbn(double x, int exponent);      // x * 2^exponent
double ldexp(double x, int exponent);
double sqrt(double x);
double fabs(double x);
double cbrt(double x);
double hypot(double x, double y);
double sin(double x);
double cos(double x);
double tan(double x);
double asin(double x);
double acos(double x);
double atan(double x);
double atan2(double y, double x);
double sinh(double x);
double cosh(double x);
double tanh(double x);
double asinh(double x);
double acosh(double x);
double atanh(double x);
double exp(double x);
double expm1(double x);
double log(double x);
double log1p(double x);
double log2(double x);
double log10(double x);
double pow(double x, double y);
#ifdef __clang__        // one instruction each
#define fabs(x) __builtin_fabs(x)
#define fma(x, y, z) __builtin_fma(x, y, z)
#ifdef __aarch64__
#define floor(x) __builtin_floor(x)
#define ceil(x) __builtin_ceil(x)
#define fmin(x, y) __builtin_fmin(x, y)
#define fmax(x, y) __builtin_fmax(x, y)
#endif
#endif
#endif
