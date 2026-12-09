// SPDX-License-Identifier: MIT
// Copyright (c) 2026 korbolajnennikolaj

#ifndef RMI_ASSERT_H
#define RMI_ASSERT_H

#include <stdio.h>
#include <stdlib.h>

#ifdef __cplusplus
extern "C" {
#endif

void __assert_fail(const char *expr, const char *file, int line, const char *func);

#ifdef __cplusplus
}
#endif

#ifdef NDEBUG
#define assert(expr) ((void)0)
#else
#define assert(expr) \
    ((void)sizeof((expr) ? 1 : 0), __extension__({ \
        if (expr) \
            ; \
        else \
            __assert_fail(#expr, __FILE__, __LINE__, __func__); \
    }))
#endif

#endif
