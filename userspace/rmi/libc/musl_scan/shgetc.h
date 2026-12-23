// SPDX-License-Identifier: MIT
#ifndef RMI_SCAN_INPUT_H
#define RMI_SCAN_INPUT_H
#include <stdio.h>
#include <stddef.h>
#include <stdint.h>

/* String conversions allow rollback across a partially matched prefix.
 * Stream conversions only require the one byte of pushback ISO C guarantees. */
typedef struct {
    FILE *stream;
    const unsigned char *str;
    size_t pos, count, limit;
    int last, string_conversion, c23;
} scan_input;
static inline void shlim(scan_input *f, size_t width)
{
    f->count = 0;
    f->limit = width;
    f->last = EOF;
}
static inline int shgetc(scan_input *f)
{
    int c = EOF;
    if (!f->limit || f->count < f->limit) {
        if (f->stream) c = fgetc(f->stream);
        else if (f->str[f->pos] || f->string_conversion) c = f->str[f->pos++];
    }
    if (c != EOF) f->count++;
    return f->last = c;
}
static inline void shunget(scan_input *f)
{
    if (!f->count || f->last == EOF) return;
    if (!f->stream) {
        --f->pos;
        --f->count;
    } else if (ungetc(f->last, f->stream) != EOF) {
        --f->count;
        f->last = EOF;
    }
}
#define shcnt(f) ((f)->count)
unsigned long long __rmi_intscan(scan_input *, unsigned, int, unsigned long long);
long double __rmi_floatscan(scan_input *, int, int);
#endif
