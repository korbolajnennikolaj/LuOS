// SPDX-License-Identifier: MIT
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int getc(FILE *f) { return fgetc(f); }
int putc(int c, FILE *f) { return fputc(c, f); }
int fileno(FILE *f)
{
    if (!f || f->fd < 0) { errno = EBADF; return -1; }
    return f->fd;
}
void clearerr(FILE *f)
{
    if (f) {
        __atomic_store_n(&f->eof, 0, __ATOMIC_RELAXED);
        __atomic_store_n(&f->err, 0, __ATOMIC_RELAXED);
    }
}
FILE *fopen64(const char *path, const char *mode) { return fopen(path, mode); }
int fseeko(FILE *f, long off, int whence) { return fseek(f, off, whence); }
long ftello(FILE *f) { return ftell(f); }
extern __typeof(fseeko) fseeko64 __attribute__((alias("fseeko")));
extern __typeof(ftello) ftello64 __attribute__((alias("ftello")));

void *__memcpy_chk(void *dst, const void *src, size_t n, size_t cap)
{
    if (n > cap) abort();
    return memcpy(dst, src, n);
}
void *__memmove_chk(void *dst, const void *src, size_t n, size_t cap)
{
    if (n > cap) abort();
    return memmove(dst, src, n);
}
void *__memset_chk(void *dst, int c, size_t n, size_t cap)
{
    if (n > cap) abort();
    return memset(dst, c, n);
}
int __vsnprintf_chk(char *dst, size_t n, int level, size_t cap, const char *fmt, va_list ap)
{
    (void)level; /* Native printf has no %n write conversion. */
    if (n > cap) abort();
    return vsnprintf(dst, n, fmt, ap);
}
int __snprintf_chk(char *dst, size_t n, int level, size_t cap, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int result = __vsnprintf_chk(dst, n, level, cap, fmt, ap);
    va_end(ap);
    return result;
}
int __vfprintf_chk(FILE *fp, int level, const char *fmt, va_list ap)
{
    (void)level;
    return vfprintf(fp, fmt, ap);
}
int __fprintf_chk(FILE *fp, int level, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int result = __vfprintf_chk(fp, level, fmt, ap);
    va_end(ap);
    return result;
}
