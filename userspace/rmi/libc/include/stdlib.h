// SPDX-License-Identifier: MIT
// Copyright (c) 2026 korbolajnennikolaj

#ifndef RMI_STDLIB_H
#define RMI_STDLIB_H

#ifdef __cplusplus
extern "C" {
#endif

#include <stddef.h>

void *malloc(size_t n);
int posix_memalign(void **out,size_t alignment,size_t size);
void *aligned_alloc(size_t alignment,size_t size);
#include <stdint.h>
uint32_t arc4random(void);
void arc4random_buf(void *buf,size_t len);
void *calloc(size_t n, size_t size);
void *realloc(void *p, size_t n);
int mkstemp(char *template_name);
char *mkdtemp(char *template_name);
char *realpath(const char *path,char *resolved);
void free(void *p);
#define EXIT_SUCCESS 0
#define EXIT_FAILURE 1

int atexit(void (*)(void));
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
long long strtoll(const char *s, char **end, int base);
unsigned long long strtoull(const char *s, char **end, int base);
float strtof(const char *s, char **end);
long double strtold(const char *s, char **end);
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
