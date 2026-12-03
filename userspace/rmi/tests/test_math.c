// SPDX-License-Identifier: MIT
// Copyright (c) 2026 korbolajnennikolaj

#include <math.h>
#include <stdio.h>

static int checks;
static int fails;

static void chk(double a, double b, double eps) {
    checks++;
    double d = a - b;
    if (d < 0) d = -d;
    if (d > eps) {
        fails++;
        printf("FAIL: %.17g != %.17g\n", a, b);
    }
}

int main(void) {
    chk(sqrt(2.0), 1.4142135623730951, 1e-9);
    chk(sqrt(9.0), 3.0, 1e-12);
    chk(sin(0.0), 0.0, 1e-12);
    chk(cos(0.0), 1.0, 1e-12);
    chk(sin(M_PI_2), 1.0, 1e-9);
    chk(exp(0.0), 1.0, 1e-12);
    chk(exp(1.0), M_E, 1e-9);
    chk(log(1.0), 0.0, 1e-12);
    chk(log(M_E), 1.0, 1e-9);
    chk(log2(8.0), 3.0, 1e-9);
    chk(log10(1000.0), 3.0, 1e-9);
    chk(pow(2.0, 10.0), 1024.0, 1e-6);
    chk(pow(3.0, 0.0), 1.0, 0.0);
    chk(floor(-1.2), -2.0, 0.0);
    chk(ceil(1.2), 2.0, 0.0);
    chk(round(2.5), 3.0, 0.0);
    chk(trunc(-2.7), -2.0, 0.0);
    chk(fabs(-3.5), 3.5, 0.0);
    chk(fmod(7.0, 3.0), 1.0, 1e-12);
    chk(atan2(1.0, 1.0), 0.7853981633974483, 1e-9);
    chk(tanh(0.0), 0.0, 1e-12);
    chk(hypot(3.0, 4.0), 5.0, 1e-9);
    printf("math: %d checks, %d failures\n", checks, fails);
    return fails ? 1 : 0;
}
