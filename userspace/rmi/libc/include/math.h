// SPDX-License-Identifier: MIT
// Copyright (c) 2026 korbolajnennikolaj

#ifndef RMI_MATH_H
#define RMI_MATH_H

#ifdef __cplusplus
extern "C" {
#endif

/* The native x86-64 SDK uses SSE2 floating evaluation. */
#if __FLT_EVAL_METHOD__ == 2
typedef long double float_t;
typedef long double double_t;
#elif __FLT_EVAL_METHOD__ == 1
typedef double float_t;
typedef double double_t;
#else
typedef float float_t;
typedef double double_t;
#endif

#define HUGE_VAL (__builtin_huge_val())
#define HUGE_VALF (__builtin_huge_valf())
#define HUGE_VALL (__builtin_huge_vall())
#define INFINITY (__builtin_inff())
#define NAN (__builtin_nanf(""))

#define M_E 2.7182818284590452354
#define M_LOG2E 1.4426950408889634074
#define M_LOG10E 0.43429448190325182765
#define M_LN2 0.69314718055994530942
#define M_LN10 2.30258509299404568402
#define M_PI 3.14159265358979323846
#define M_PI_2 1.57079632679489661923
#define M_PI_4 0.78539816339744830962
#define M_1_PI 0.31830988618379067154
#define M_2_PI 0.63661977236758134308
#define M_2_SQRTPI 1.12837916709551257390
#define M_SQRT2 1.41421356237309504880
#define M_SQRT1_2 0.70710678118654752440

double fabs(double x);
double copysign(double x, double y);
double fmod(double x, double y);
double remainder(double x, double y);
double fmin(double x, double y);
double fmax(double x, double y);
double fdim(double x, double y);
double floor(double x);
double ceil(double x);
double round(double x);
long long llround(double x);
double trunc(double x);
double rint(double x);
double nearbyint(double x);
double sqrt(double x);
double cbrt(double x);
double hypot(double x, double y);
double exp(double x);
double exp2(double x);
double expm1(double x);
double log(double x);
double log2(double x);
double log10(double x);
double log1p(double x);
double pow(double x, double y);
void sincos(double x, double *s, double *c);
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
double ldexp(double x, int exp);
double frexp(double x, int *exp);
double modf(double x, double *iptr);
int isnan(double x);
int isinf(double x);
int isfinite(double x);
int signbit(double x);
double nan(const char *tag);

/* Native single-precision functions and scaled exponents. */
float powf(float, float);
float sinf(float);
float cosf(float);
float tanf(float);
float asinf(float);
float acosf(float);
float atanf(float);
float atan2f(float, float);
void sincosf(float, float *, float *);
float sqrtf(float);
float floorf(float);
float ceilf(float);
float roundf(float);
long lroundf(float);
long lround(double);
float fmodf(float, float);
float expm1f(float);
float logf(float);
float fabsf(float);
float ldexpf(float, int);
float scalbnf(float, int);
double scalbn(double, int);
double remquo(double, double, int *);

double acosh(double);
double asinh(double);
double atanh(double);
float cbrtf(float);
float expf(float);
float fmaxf(float,float);
float fminf(float,float);
float frexpf(float,int *);
float hypotf(float,float);
float log10f(float);
float log2f(float);
float modff(float,float *);
float sinhf(float);

#ifdef __cplusplus
}
#endif

#endif
