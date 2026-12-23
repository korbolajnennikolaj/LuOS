// SPDX-License-Identifier: MIT
// Copyright (c) 2026 korbolajnennikolaj

#include <math.h>
#include <stdint.h>
#include <string.h>

union d64 {
    double d;
    uint64_t u;
};

double copysign(double x, double y) {
    union d64 a, b;
    a.d = x;
    b.d = y;
    a.u = (a.u & 0x7FFFFFFFFFFFFFFFULL) | (b.u & 0x8000000000000000ULL);
    return a.d;
}

double fabs(double x) {
    union d64 v;
    v.d = x;
    v.u &= 0x7FFFFFFFFFFFFFFFULL;
    return v.d;
}

double fmin(double x, double y) {
    return x < y ? x : y;
}

double fmax(double x, double y) {
    return x > y ? x : y;
}

double fdim(double x, double y) {
    return x > y ? x - y : 0.0;
}

double floor(double x) {
    if (x != x) return x;
    if (x >= 9.223372036854775e18 || x <= -9.223372036854775e18) return x;
    int64_t i = (int64_t)x;
    double d = (double)i;
    if (x < 0 && d != x) d -= 1.0;
    return d;
}

double ceil(double x) {
    if (x != x) return x;
    if (x >= 9.223372036854775e18 || x <= -9.223372036854775e18) return x;
    int64_t i = (int64_t)x;
    double d = (double)i;
    if (x > 0 && d != x) d += 1.0;
    return d;
}

double trunc(double x) {
    if (x != x) return x;
    if (x >= 9.223372036854775e18 || x <= -9.223372036854775e18) return x;
    return (double)(int64_t)x;
}

double round(double x) {
    if (x != x) return x;
    if (x >= 9.223372036854775e18 || x <= -9.223372036854775e18) return x;
    return x >= 0 ? floor(x + 0.5) : ceil(x - 0.5);
}

double rint(double x) {
    return round(x);
}

double nearbyint(double x) {
    return round(x);
}

double cbrt(double x) {
    if (x == 0.0 || x != x) return x;
    double y = x < 0 ? -exp(log(-x) / 3.0) : exp(log(x) / 3.0);
    for (int i = 0; i < 8; i++) y = (2.0 * y + x / (y * y)) / 3.0;
    return y;
}

double hypot(double x, double y) {
    x = fabs(x);
    y = fabs(y);
    if (x < y) {
        double t = x;
        x = y;
        y = t;
    }
    if (x == 0.0) return 0.0;
    double r = y / x;
    return x * sqrt(1.0 + r * r);
}

double modf(double x, double *iptr) {
    double i = trunc(x);
    if (iptr) *iptr = i;
    return x - i;
}

double exp2(double x) {
    return exp(x * M_LN2);
}

double expm1(double x) {
    if (fabs(x) < 1e-5) return x + 0.5 * x * x;
    return exp(x) - 1.0;
}

double log2(double x) {
    return log(x) / M_LN2;
}

double log10(double x) {
    return log(x) / M_LN10;
}

double log1p(double x) {
    if (fabs(x) < 1e-5) return x - 0.5 * x * x;
    return log(1.0 + x);
}

static double sin_series(double x) {
    double x2 = x * x;
    double term = x;
    double sum = x;
    for (int i = 1; i <= 10; i++) {
        term *= -x2 / (double)((2 * i) * (2 * i + 1));
        sum += term;
    }
    return sum;
}

static double cos_series(double x) {
    double x2 = x * x;
    double term = 1.0;
    double sum = 1.0;
    for (int i = 1; i <= 10; i++) {
        term *= -x2 / (double)((2 * i - 1) * (2 * i));
        sum += term;
    }
    return sum;
}

static double reduce_pi(double x) {
    double r = fmod(x, 2.0 * M_PI);
    if (r > M_PI) r -= 2.0 * M_PI;
    if (r < -M_PI) r += 2.0 * M_PI;
    return r;
}

void sincos(double x, double *s, double *c) {
    double r = reduce_pi(x);
    *s = sin_series(r);
    *c = cos_series(r);
}

double sin(double x) {
    if (x != x || fabs(x) > 1.0e20) return x != x ? x : 0.0;
    return sin_series(reduce_pi(x));
}

double cos(double x) {
    if (x != x || fabs(x) > 1.0e20) return x != x ? x : 1.0;
    return cos_series(reduce_pi(x));
}

double tan(double x) {
    double c = cos(x);
    if (c == 0.0) return 1.0 / 0.0;
    return sin(x) / c;
}

double atan(double x) {
    if (x != x) return x;
    int neg = x < 0.0;
    if (neg) x = -x;
    double y;
    if (x > 1.0) {
        y = M_PI_2 - atan(1.0 / x);
    } else if (x > 0.5) {
        y = M_PI_4 + atan((x - 1.0) / (x + 1.0));
    } else {
        double x2 = x * x;
        double term = x;
        double sum = x;
        for (int i = 1; i <= 20; i++) {
            term *= -x2;
            sum += term / (double)(2 * i + 1);
        }
        y = sum;
    }
    return neg ? -y : y;
}

double atan2(double y, double x) {
    if (x != x || y != y) return nan("");
    if (x == 0.0) {
        if (y > 0.0) return M_PI_2;
        if (y < 0.0) return -M_PI_2;
        return 0.0;
    }
    double r = atan(y / x);
    if (x < 0.0) r += y >= 0.0 ? M_PI : -M_PI;
    return r;
}

double asin(double x) {
    if (x < -1.0 || x > 1.0) return nan("");
    return atan2(x, sqrt(1.0 - x * x));
}

double acos(double x) {
    if (x < -1.0 || x > 1.0) return nan("");
    return M_PI_2 - asin(x);
}

double sinh(double x) {
    if (x > 20.0) return 0.5 * exp(x);
    if (x < -20.0) return -0.5 * exp(-x);
    return 0.5 * (exp(x) - exp(-x));
}

double cosh(double x) {
    if (x > 20.0 || x < -20.0) return 0.5 * exp(fabs(x));
    return 0.5 * (exp(x) + exp(-x));
}

double tanh(double x) {
    if (x > 20.0) return 1.0;
    if (x < -20.0) return -1.0;
    double e = exp(2.0 * x);
    return (e - 1.0) / (e + 1.0);
}

int isnan(double x) {
    union d64 v;
    v.d = x;
    return (v.u & 0x7FFFFFFFFFFFFFFFULL) > 0x7FF0000000000000ULL;
}

int isinf(double x) {
    union d64 v;
    v.d = x;
    return (v.u & 0x7FFFFFFFFFFFFFFFULL) == 0x7FF0000000000000ULL;
}

int isfinite(double x) {
    return !isnan(x) && !isinf(x);
}

int signbit(double x) {
    union d64 v;
    v.d = x;
    return (int)(v.u >> 63);
}

double nan(const char *tag) {
    (void)tag;
    union d64 v;
    v.u = 0x7FF8000000000000ULL;
    return v.d;
}
