// SPDX-License-Identifier: MIT
// Copyright (c) 2026 korbolajnennikolaj

#ifndef RMI_STDLIB_H
#define RMI_STDLIB_H

#ifdef __cplusplus
extern "C" {
#endif

#include <stddef.h>

void *malloc(size_t n);
void *calloc(size_t n, size_t size);
void *realloc(void *p, size_t n);
void free(void *p);
#define EXIT_SUCCESS 0
#define EXIT_FAILURE 1

void exit(int code) __attribute__((noreturn));
void abort(void) __attribute__((noreturn));
int atoi(const char *s);
long strtol(const char *s, char **end, int base);
unsigned long strtoul(const char *s, char **end, int base);
void qsort(void *base, size_t n, size_t size, int (*cmp)(const void *, const void *));
void *bsearch(const void *key, const void *base, size_t n, size_t size,
              int (*cmp)(const void *, const void *));
int abs(int v);
long labs(long v);
double atof(const char *s);
double strtod(const char *s, char **end);
int rand(void);
void srand(unsigned int seed);
char *getenv(const char *name);

typedef struct {
    int quot;
    int rem;
} div_t;

typedef struct {
    long quot;
    long rem;
} ldiv_t;

div_t div(int num, int den);
ldiv_t ldiv(long num, long den);

#ifdef __cplusplus
}
#endif

#endif
