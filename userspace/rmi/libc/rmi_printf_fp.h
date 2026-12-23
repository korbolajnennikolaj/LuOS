// SPDX-License-Identifier: MIT
#ifndef RMI_PRINTF_FP_H
#define RMI_PRINTF_FP_H
#include <stddef.h>
#include <stdarg.h>
struct sink {
    char *buf;
    size_t cap;
    size_t used;
};


enum { RMI_FMT_ALT = 1u << ('#' - ' '), RMI_FMT_ZERO = 1u << ('0' - ' '),
       RMI_FMT_LEFT = 1u << ('-' - ' '), RMI_FMT_SPACE = 1u, RMI_FMT_PLUS = 1u << ('+' - ' ') };
int rmi_format_float(struct sink *, va_list, int long_double, int width, int precision, unsigned flags, int specifier);
#endif
