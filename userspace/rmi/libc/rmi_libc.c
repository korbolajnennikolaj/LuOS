// SPDX-License-Identifier: MIT
// Copyright (c) 2026 korbolajnennikolaj

#include "rmi.h"
#include "rmi_libc.h"
#include "rmi_thread_state.h"
#include <rmi/file_lock.h>

#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#undef errno
int errno;

int *__errno_location(void) {
    struct rmi_thread_state *state = rmi_thread_state_current();
    return rmi_initial_thread_state(state) ? &errno : &state->c_error;
}

#define errno (*__errno_location())

#include "rmi_printf_fp.h"

static void sink_char(struct sink *s, char c) {
    if (s->used + 1 < s->cap) s->buf[s->used] = c;
    s->used++;
}

static void sink_text(struct sink *s, const char *p, size_t n) {
    for (size_t i = 0; i < n; i++) sink_char(s, p[i]);
}

static const char digits_lower[] = "0123456789abcdef";
static const char digits_upper[] = "0123456789ABCDEF";

static size_t utoa(uint64_t v, unsigned base, int upper, char *out) {
    char tmp[32];
    size_t n = 0;
    if (!v) tmp[n++] = '0';
    while (v) {
        unsigned d = (unsigned)(v % base);
        tmp[n++] = upper ? digits_upper[d] : digits_lower[d];
        v /= base;
    }
    for (size_t i = 0; i < n; i++) out[i] = tmp[n - 1 - i];
    out[n] = '\0';
    return n;
}

static void pad(struct sink *s, int width, int zero, int negative, size_t len) {
    int total = width - (int)len - (negative ? 1 : 0);
    for (int i = 0; i < total; i++) sink_char(s, zero ? '0' : ' ');
}

static void fmt_unsigned(struct sink *s, uint64_t v, unsigned base, int upper, int width, int prec, int zero,
                         int left, int alt) {
    char tmp[32];
    size_t n = utoa(v, base, upper, tmp);
    if (alt && base == 16 && v) {
        sink_char(s, '0');
        sink_char(s, upper ? 'X' : 'x');
        if (width > 2) width -= 2;
    }
    int npad = prec > 0 && (int)n < prec ? prec - (int)n : 0;
    int total = (int)n + npad;
    if (!left && !zero) pad(s, width, 0, 0, (size_t)total);
    if (!left && zero) {
        int z = width - (int)n - npad;
        for (int i = 0; i < z; i++) sink_char(s, '0');
    }
    for (int i = 0; i < npad; i++) sink_char(s, '0');
    sink_text(s, tmp, n);
    if (left) pad(s, width, 0, 0, (size_t)total);
}

static void fmt_signed(struct sink *s, int64_t v, int width, int prec, int zero, int left, int plus) {
    int neg = v < 0;
    uint64_t mag = neg ? (uint64_t)(-(v + 1)) + 1 : (uint64_t)v;
    char tmp[32];
    size_t n = utoa(mag, 10, 0, tmp);
    int npad = prec > 0 && (int)n < prec ? prec - (int)n : 0;
    int total = (int)n + npad + (neg || plus ? 1 : 0);
    if (!left && !zero) pad(s, width, 0, neg || plus, (size_t)(total - (neg || plus ? 1 : 0)));
    if (neg) sink_char(s, '-');
    else if (plus) sink_char(s, '+');
    if (!left && zero) {
        int z = width - total;
        for (int i = 0; i < z; i++) sink_char(s, '0');
    }
    for (int i = 0; i < npad; i++) sink_char(s, '0');
    sink_text(s, tmp, n);
    if (left) pad(s, width, 0, 0, (size_t)total);
}

static void fmt_string(struct sink *s, const char *str, int width, int prec, int left) {
    if (!str) str = "(null)";
    size_t n = strlen(str);
    if (prec >= 0 && (size_t)prec < n) n = (size_t)prec;
    if (!left) pad(s, width, 0, 0, n);
    sink_text(s, str, n);
    if (left) pad(s, width, 0, 0, n);
}

int vsnprintf(char *buf, size_t cap, const char *fmt, va_list ap) {
    struct sink s = { buf, cap, 0 };
    if (!buf || !cap) {
        s.buf = (char *)0;
        s.cap = 0;
    }
    for (const char *p = fmt; *p; p++) {
        if (*p != '%') {
            sink_char(&s, *p);
            continue;
        }
        p++;
        if (*p == '%') {
            sink_char(&s, '%');
            continue;
        }
        int left = 0, zero = 0, plus = 0, space = 0, alt = 0;
        for (;; p++) {
            if (*p == '-') left = 1;
            else if (*p == '0') zero = 1;
            else if (*p == '+') plus = 1;
            else if (*p == ' ') space = 1;
            else if (*p == '#') alt = 1;
            else break;
        }
        int width = 0;
        if (*p == '*') {
            width = va_arg(ap, int);
            if (width < 0) {
                left = 1;
                width = -width;
            }
            p++;
        } else {
            while (*p >= '0' && *p <= '9') width = width * 10 + (*p++ - '0');
        }
        int prec = -1;
        if (*p == '.') {
            p++;
            prec = 0;
            if (*p == '*') {
                prec = va_arg(ap, int);
                p++;
            } else {
                while (*p >= '0' && *p <= '9') prec = prec * 10 + (*p++ - '0');
            }
        }
        int lmod = 0, llmod = 0, zmod = 0, hmod = 0, long_double = 0;
        for (;; p++) {
            if (*p == 'l' && p[1] == 'l') {
                llmod = 1;
                p++;
            } else if (*p == 'l') lmod = 1;
            else if (*p == 'z') zmod = 1;
            else if (*p == 'h') hmod++;
            else if (*p == 'L') long_double = 1;
            else break;
        }
        char c = *p;
        if (c == 'd' || c == 'i') {
            int64_t v = llmod ? va_arg(ap, long long)
                      : lmod ? (long long)va_arg(ap, long)
                      : zmod ? (int64_t)va_arg(ap, intptr_t)
                      : hmod == 2 ? (int8_t)va_arg(ap, int)
                      : hmod == 1 ? (int16_t)va_arg(ap, int)
                                  : (int64_t)va_arg(ap, int);
            if (space && v >= 0) sink_char(&s, ' ');
            fmt_signed(&s, v, width, prec, zero, left, plus);
        } else if (c == 'u') {
            uint64_t v = llmod ? va_arg(ap, unsigned long long)
                       : lmod ? (uint64_t)va_arg(ap, unsigned long)
                       : zmod ? (uint64_t)va_arg(ap, size_t)
                       : hmod == 2 ? (uint8_t)va_arg(ap, unsigned int)
                       : hmod == 1 ? (uint16_t)va_arg(ap, unsigned int)
                                   : (uint64_t)va_arg(ap, unsigned int);
            fmt_unsigned(&s, v, 10, 0, width, prec, zero, left, 0);
        } else if (c == 'x' || c == 'X') {
            uint64_t v = llmod ? va_arg(ap, unsigned long long)
                       : lmod ? (uint64_t)va_arg(ap, unsigned long)
                       : zmod ? (uint64_t)va_arg(ap, size_t)
                       : (uint64_t)va_arg(ap, unsigned int);
            fmt_unsigned(&s, v, 16, c == 'X', width, prec, zero, left, alt);
        } else if (c == 'o') {
            uint64_t v = lmod ? (uint64_t)va_arg(ap, unsigned long) : (uint64_t)va_arg(ap, unsigned int);
            fmt_unsigned(&s, v, 8, 0, width, prec, zero, left, alt);
        } else if (c == 'p') {
            uintptr_t v = (uintptr_t)va_arg(ap, void *);
            sink_text(&s, "0x", 2);
            fmt_unsigned(&s, (uint64_t)v, 16, 0, width > 2 ? width - 2 : 0, prec, zero, left, 0);
        } else if (c == 'c') {
            char ch = (char)va_arg(ap, int);
            if (!left) pad(&s, width, 0, 0, 1);
            sink_char(&s, ch);
            if (left) pad(&s, width, 0, 0, 1);
        } else if (c == 's') {
            const char *str = va_arg(ap, const char *);
            fmt_string(&s, str, width, prec, left);
        } else if (c && strchr("aAeEfFgG", c)) {
            unsigned flags = (alt ? RMI_FMT_ALT : 0) | (zero ? RMI_FMT_ZERO : 0) |
                (left ? RMI_FMT_LEFT : 0) | (space ? RMI_FMT_SPACE : 0) | (plus ? RMI_FMT_PLUS : 0);
            if (rmi_format_float(&s, ap, long_double, width, prec, flags, c) < 0) {
                errno = EOVERFLOW;
                return -1;
            }
        } else if (c == 'n') {
            int *out = va_arg(ap, int *);
            if (out) *out = (int)s.used;
        } else if (c) {
            sink_char(&s, c);
        }
        if (!c) break;
    }
    if (s.buf && s.cap) s.buf[s.used < s.cap ? s.used : s.cap - 1] = '\0';
    return (int)s.used;
}

int snprintf(char *buf, size_t cap, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int r = vsnprintf(buf, cap, fmt, ap);
    va_end(ap);
    return r;
}

int sprintf(char *buf, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int r = vsnprintf(buf, (size_t)-1, fmt, ap);
    va_end(ap);
    return r;
}

static rmi_space_t sp_console;
static rmi_space_t sp_fs;
static rmi_space_t sp_time;
static rmi_space_t sp_proc;

static rmi_space_t space_named(rmi_space_t *cache, const char *name) {
    return rmi_libc_space(cache, name);
}

/* Standard streams initially use the native console; after freopen they
 * follow their redirected descriptors even when called through printf/puts. */
#define FILE_REDIRECTED (1u << 29)
static int console_write(const char *s, size_t n) {
    if (stdout->fd < 0 || ((unsigned)stdout->mode & FILE_REDIRECTED))
        return fwrite(s, 1, n, stdout) == n ? 0 : -1;
    rmi_space_t sp = space_named(&sp_console, "console");
    if (!sp) return -1;
    rmi_value_t a[1], ret[1];
    memset(a, 0, sizeof(a));
    memset(ret, 0, sizeof(ret));
    a[0].type = RMI_STR;
    a[0].u.s = s;
    int nret = 0;
    int r = rmi_call(sp, "write", a, 1, ret, 1, &nret);
    if (r == RMI_OK && nret > 0) rmi_value_free(&ret[0]);
    (void)n;
    return r;
}

int vprintf(const char *fmt, va_list ap) {
    char buf[1024];
    va_list copy;
    va_copy(copy, ap);
    int n = vsnprintf(buf, sizeof(buf), fmt, copy);
    va_end(copy);
    if (n < (int)sizeof(buf)) {
        return console_write(buf, (size_t)n) < 0 ? -1 : n;
    }
    char *big = malloc((size_t)n + 1);
    if (!big) return -1;
    vsnprintf(big, (size_t)n + 1, fmt, ap);
    if (console_write(big, (size_t)n) < 0) n = -1;
    free(big);
    return n;
}

int printf(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int r = vprintf(fmt, ap);
    va_end(ap);
    return r;
}

int puts(const char *s) {
    size_t n = strlen(s);
    char *buf = malloc(n + 2);
    if (!buf) return -1;
    memcpy(buf, s, n);
    buf[n] = '\n';
    buf[n + 1] = '\0';
    int rc = console_write(buf, n + 1);
    free(buf);
    return rc < 0 ? EOF : (int)n + 1;
}

int putchar(int c) {
    char ch[2] = {(char)c, '\0'};
    return console_write(ch, 1) < 0 ? EOF : (unsigned char)ch[0];
}

int fflush(FILE *stream) {
    (void)stream;
    return 0;
}

/* Rust's slice comparison lowers to bcmp(); the freestanding libc only
 * had memcmp(), which left Rust servants with an unresolved symbol. */
int bcmp(const void *a, const void *b, size_t n) {
    return memcmp(a, b, n);
}

void *memcpy(void *dst, const void *src, size_t n) {
    unsigned char *d = (unsigned char *)dst;
    const unsigned char *s = (const unsigned char *)src;
    while (n--) *d++ = *s++;
    return dst;
}

void *memset(void *dst, int c, size_t n) {
    unsigned char *d = (unsigned char *)dst;
    while (n--) *d++ = (unsigned char)c;
    return dst;
}

void *memmove(void *dst, const void *src, size_t n) {
    unsigned char *d = (unsigned char *)dst;
    const unsigned char *s = (const unsigned char *)src;
    if (d < s) {
        while (n--) *d++ = *s++;
    } else if (d > s) {
        d += n;
        s += n;
        while (n--) *--d = *--s;
    }
    return dst;
}

int memcmp(const void *a, const void *b, size_t n) {
    const unsigned char *x = (const unsigned char *)a;
    const unsigned char *y = (const unsigned char *)b;
    for (size_t i = 0; i < n; i++)
        if (x[i] != y[i]) return (int)x[i] - (int)y[i];
    return 0;
}

size_t strlen(const char *s) {
    size_t n = 0;
    while (s[n]) n++;
    return n;
}

char *strcpy(char *dst, const char *src) {
    char *d = dst;
    while ((*d++ = *src++)) {}
    return dst;
}

char *strncpy(char *dst, const char *src, size_t n) {
    size_t i = 0;
    for (; i < n && src[i]; i++) dst[i] = src[i];
    for (; i < n; i++) dst[i] = '\0';
    return dst;
}

char *strcat(char *dst, const char *src) {
    char *d = dst + strlen(dst);
    while ((*d++ = *src++)) {}
    return dst;
}

char *strncat(char *dst, const char *src, size_t n) {
    char *d = dst + strlen(dst);
    size_t i = 0;
    for (; i < n && src[i]; i++) d[i] = src[i];
    d[i] = '\0';
    return dst;
}

int strcoll(const char *a, const char *b) {
    return strcmp(a, b);
}

size_t strxfrm(char *dst, const char *src, size_t n) {
    size_t len = strlen(src);
    if (n > len) {
        memcpy(dst, src, len + 1);
        return len;
    }
    return len;
}

int strcmp(const char *a, const char *b) {
    while (*a && *a == *b) {
        a++;
        b++;
    }
    return (int)(unsigned char)*a - (int)(unsigned char)*b;
}

int strncmp(const char *a, const char *b, size_t n) {
    for (size_t i = 0; i < n; i++) {
        if (a[i] != b[i]) return (int)(unsigned char)a[i] - (int)(unsigned char)b[i];
        if (!a[i]) return 0;
    }
    return 0;
}

char *strchr(const char *s, int c) {
    for (; *s; s++)
        if (*s == (char)c) return (char *)s;
    return (char)c == '\0' ? (char *)s : NULL;
}

char *strrchr(const char *s, int c) {
    const char *last = NULL;
    for (; *s; s++)
        if (*s == (char)c) last = s;
    if ((char)c == '\0') return (char *)s;
    return (char *)last;
}

char *strstr(const char *hay, const char *needle) {
    if (!*needle) return (char *)hay;
    for (; *hay; hay++) {
        const char *a = hay;
        const char *b = needle;
        while (*a && *b && *a == *b) {
            a++;
            b++;
        }
        if (!*b) return (char *)hay;
    }
    return NULL;
}

char *strdup(const char *s) {
    size_t n = strlen(s) + 1;
    char *p = malloc(n);
    if (p) memcpy(p, s, n);
    return p;
}

struct block {
    size_t size;
    int used;
    struct block *next;
    struct block *prev;
};

static struct block *heap_head;
static unsigned int heap_lock;
static const size_t heap_page = 4096;

/* Free-list links occupy the block payload only while it is free.
 * The ordinary header and the position of aligned_alloc pointers do not change. */
struct free_links { struct block *next, *prev; };
static struct block *heap_bins[64];

static unsigned heap_bin(size_t n) {
    if (n <= 512) return (unsigned)((n - 1) / 16);
    return 32 + (unsigned)(8 * sizeof(unsigned long) - 1 -
                            __builtin_clzl((unsigned long)(n - 1)) - 9);
}

static struct free_links *links(struct block *b) { return (struct free_links *)(b + 1); }

static void bin_add(struct block *b) {
    unsigned k = heap_bin(b->size);
    struct block *head = heap_bins[k];
    links(b)->next = head;
    links(b)->prev = NULL;
    if (head) links(head)->prev = b;
    heap_bins[k] = b;
}

static void bin_remove(struct block *b) {
    struct block *n = links(b)->next, *p = links(b)->prev;
    if (p) links(p)->next = n;
    else heap_bins[heap_bin(b->size)] = n;
    if (n) links(n)->prev = p;
}

static void heap_add(struct block *b) {
    b->prev = NULL;
    b->next = heap_head;
    if (heap_head) heap_head->prev = b;
    heap_head = b;
}

static int heap_grow(size_t need) {
    if (need > (size_t)1 << 30) return 0;
    size_t bytes = need + sizeof(struct block) + 32;
    if (bytes < 65536) bytes = 65536;
    bytes = (bytes + heap_page - 1) & ~(heap_page - 1);
    if (bytes > (size_t)1 << 30) return 0;
    uint8_t *mem = (uint8_t *)rmi_vm_map((uint64_t)bytes);
    if (!mem) return 0;
    struct block *b = (struct block *)mem;
    b->size = bytes - sizeof(struct block);
    b->used = 0;
    heap_add(b);
    bin_add(b);
    return 1;
}

static void heap_split(struct block *b, size_t need) {
    if (b->size >= need + sizeof(struct block) + 32) {
        struct block *nb = (struct block *)((uint8_t *)b + sizeof(struct block) + need);
        nb->size = b->size - need - sizeof(struct block);
        nb->used = 0;
        nb->prev = b;
        nb->next = b->next;
        if (b->next) b->next->prev = nb;
        b->next = nb;
        b->size = need;
        bin_add(nb);
    }
}

static void *malloc_locked(size_t n) {
    if (!n) n = 1;
    if (n > (size_t)-16) return NULL;
    size_t need = (n + 15) & ~(size_t)15;
    if (need < n) return NULL;
    if (need > (size_t)1 << 30) return NULL;
    for (int pass = 0; pass < 2; pass++) {
        for (unsigned k = heap_bin(need); k < 64; k++) {
            for (struct block *b = heap_bins[k]; b; b = links(b)->next) {
                if (b->size < need) continue;
                bin_remove(b);
                heap_split(b, need);
                b->used = 1;
                return b + 1;
            }
        }
        if (!pass && !heap_grow(need)) break;
    }
    return NULL;
}

static void free_locked(void *p) {
    if (!p) return;
    struct block *b = (struct block *)((uint8_t *)p - sizeof(struct block));
    b->used = 0;
    if (b->next && !b->next->used &&
        (uint8_t *)b + sizeof(struct block) + b->size == (uint8_t *)b->next) {
        bin_remove(b->next);
        b->size += sizeof(struct block) + b->next->size;
        b->next = b->next->next;
        if (b->next) b->next->prev = b;
    }
    if (b->prev && !b->prev->used &&
        (uint8_t *)b->prev + sizeof(struct block) + b->prev->size == (uint8_t *)b) {
        bin_remove(b->prev);
        b->prev->size += sizeof(struct block) + b->size;
        b->prev->next = b->next;
        if (b->next) b->next->prev = b->prev;
        b = b->prev;
    }
    bin_add(b);
}

void *malloc(size_t n) {
    rmi_runtime_lock(&heap_lock);
    void *p = malloc_locked(n);
    rmi_runtime_unlock(&heap_lock);
    if (!p) errno = ENOMEM;
    return p;
}

/* Split a free block *before* the requested aligned payload. The ordinary
 * block header stays immediately before the returned address, so free and
 * realloc need no special side table or offset cookie. */
static void *malloc_aligned_locked(size_t alignment,size_t size) {
    if(alignment<=16)return malloc_locked(size);
    if(!size)size=1;
    if(size>(1u<<30)||alignment>(1u<<30)||size+alignment+sizeof(struct block)+64>(1u<<30))return NULL;
    size_t need=(size+15)&~(size_t)15;
    for(int pass=0;pass<2;pass++) {
        for(unsigned k=heap_bin(need);k<64;k++)
        for(struct block *b=heap_bins[k];b;b=links(b)->next) {
            if(b->used||b->size<need)continue;
            uintptr_t start=(uintptr_t)b+sizeof(*b),mask=alignment-1;
            if(start>UINTPTR_MAX-mask)continue;
            uintptr_t aligned=(start+mask)&~mask;
            size_t lead=aligned-start;
            while(lead&&lead<sizeof(*b)+32) {
                if(aligned>UINTPTR_MAX-alignment){lead=b->size+1;break;}
                aligned+=alignment;lead=aligned-start;
            }
            if(lead>b->size||need>b->size-lead)continue;
            bin_remove(b);
            if(lead) {
                struct block *nb=(struct block*)(aligned-sizeof(*b));
                nb->size=b->size-lead;nb->used=0;nb->prev=b;nb->next=b->next;
                if(b->next)b->next->prev=nb;
                b->next=nb;b->size=lead-sizeof(*b);bin_add(b);b=nb;
            }
            heap_split(b,need);b->used=1;return (uint8_t*)b+sizeof(*b);
        }
        if(!pass&&!heap_grow(need+alignment+sizeof(struct block)+32))break;
    }
    return NULL;
}
int posix_memalign(void **out,size_t alignment,size_t size) {
    if(!out||alignment<sizeof(void*)||(alignment&(alignment-1))||(alignment%sizeof(void*)))return EINVAL;
    rmi_runtime_lock(&heap_lock);void *p=malloc_aligned_locked(alignment,size);rmi_runtime_unlock(&heap_lock);
    if(!p)return ENOMEM;
    *out=p;return 0;
}
void *aligned_alloc(size_t alignment,size_t size) {
    if(!alignment||(alignment&(alignment-1))||size%alignment){errno=EINVAL;return NULL;}
    void *p=NULL;if(alignment<sizeof(void*))alignment=sizeof(void*);
    int r=posix_memalign(&p,alignment,size);if(r){errno=r;return NULL;}return p;
}

void free(void *p) {
    rmi_runtime_lock(&heap_lock);
    free_locked(p);
    rmi_runtime_unlock(&heap_lock);
}

void *calloc(size_t n, size_t size) {
    if (n && size > (size_t)-1 / n) { errno = ENOMEM; return NULL; }
    size_t total = n * size;
    void *p = malloc(total);
    if (p) memset(p, 0, total);
    return p;
}

void *realloc(void *p, size_t n) {
    if (!p) return malloc(n);
    if (!n) {
        free(p);
        return NULL;
    }
    rmi_runtime_lock(&heap_lock);
    struct block *b = (struct block *)((uint8_t *)p - sizeof(struct block));
    if (b->size >= n) {
        rmi_runtime_unlock(&heap_lock);
        return p;
    }
    void *np = malloc_locked(n);
    if (np) {
        memcpy(np, p, b->size);
        free_locked(p);
    }
    rmi_runtime_unlock(&heap_lock);
    if (!np) errno = ENOMEM;
    return np;
}

extern void rmi_run_atexit(void) __attribute__((weak));
extern void __cxa_finalize(void*) __attribute__((weak));
extern void rmi_cxx_thread_finalize(void) __attribute__((weak));
void exit(int code) {
    if(rmi_cxx_thread_finalize)rmi_cxx_thread_finalize();
    if(rmi_run_atexit)rmi_run_atexit();
    if(__cxa_finalize)__cxa_finalize(NULL);
    rmi_exit(code);
}

void abort(void) {
    rmi_exit(134);
    for (;;) {}
}

void _exit(int code) {
    rmi_exit(code);
}

static int digit_of(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'z') return c - 'a' + 10;
    if (c >= 'A' && c <= 'Z') return c - 'A' + 10;
    return 99;
}

/* The common part of strtol() and strtoul(): the magnitude, the sign and
 * whether it did not fit into unsigned long. */
static unsigned long strto_ul(const char *s, char **end, int base, int *neg, int *range) {
    const char *start = s;
    *neg = 0;
    *range = 0;
    while (*s == ' ' || *s == '\t' || *s == '\n' || *s == '\r') s++;
    if (*s == '-' || *s == '+') *neg = *s++ == '-';
    if ((base == 0 || base == 16) && s[0] == '0' && (s[1] == 'x' || s[1] == 'X') && digit_of(s[2]) < 16) {
        s += 2;
        base = 16;
    } else if (base == 0 && s[0] == '0') {
        base = 8;
    } else if (base == 0) {
        base = 10;
    }
    unsigned long v = 0;
    int any = 0;
    for (; base >= 2 && base <= 36 && *s; s++) {
        int d = digit_of(*s);
        if (d >= base) break;
        if (v > (~0UL - (unsigned long)d) / (unsigned long)base) *range = 1;
        v = v * (unsigned long)base + (unsigned long)d;
        any = 1;
    }
    if (end) *end = (char *)(any ? s : start);
    return v;
}

long strtol(const char *s, char **end, int base) {
    int neg = 0, range = 0;
    unsigned long v = strto_ul(s, end, base, &neg, &range);
    unsigned long limit = neg ? (unsigned long)LONG_MAX + 1UL : (unsigned long)LONG_MAX;
    if (range || v > limit) {
        errno = ERANGE;
        return neg ? LONG_MIN : LONG_MAX;
    }
    return neg ? (long)(0UL - v) : (long)v;
}

unsigned long strtoul(const char *s, char **end, int base) {
    int neg = 0, range = 0;
    unsigned long v = strto_ul(s, end, base, &neg, &range);
    if (range) {
        errno = ERANGE;
        return ~0UL;
    }
    return neg ? 0UL - v : v;
}

int atoi(const char *s) {
    return (int)strtol(s, NULL, 10);
}

int abs(int v) {
    return v < 0 ? -v : v;
}

static void sort_swap(unsigned char *a, unsigned char *b, size_t size) {
    while (size--) {
        unsigned char t = *a;
        *a++ = *b;
        *b++ = t;
    }
}

static void sort_insert(unsigned char *b, size_t lo, size_t hi, size_t size,
                        int (*cmp)(const void *, const void *), unsigned char *tmp) {
    for (size_t i = lo + 1; i <= hi; i++) {
        size_t j = i;
        while (j > lo && cmp(b + (j - 1) * size, b + j * size) > 0) {
            if (tmp) {
                memcpy(tmp, b + (j - 1) * size, size);
                memmove(b + (j - 1) * size, b + j * size, size);
                memcpy(b + j * size, tmp, size);
            } else {
                sort_swap(b + (j - 1) * size, b + j * size, size);
            }
            j--;
        }
    }
}

static void sort_quick(unsigned char *b, size_t lo, size_t hi, size_t size,
                       int (*cmp)(const void *, const void *), unsigned char *tmp) {
    while (lo < hi) {
        if (hi - lo < 8) {
            sort_insert(b, lo, hi, size, cmp, tmp);
            return;
        }
        size_t mid = lo + (hi - lo) / 2;
        if (cmp(b + mid * size, b + lo * size) < 0) sort_swap(b + mid * size, b + lo * size, size);
        if (cmp(b + hi * size, b + mid * size) < 0) sort_swap(b + hi * size, b + mid * size, size);
        if (cmp(b + mid * size, b + lo * size) < 0) sort_swap(b + mid * size, b + lo * size, size);
        memcpy(tmp, b + mid * size, size);
        sort_swap(b + mid * size, b + hi * size, size);
        size_t store = lo;
        for (size_t j = lo; j < hi; j++) {
            if (cmp(b + j * size, tmp) <= 0) {
                sort_swap(b + store * size, b + j * size, size);
                store++;
            }
        }
        sort_swap(b + store * size, b + hi * size, size);
        if (store - lo < hi - store) {
            sort_quick(b, lo, store ? store - 1 : lo, size, cmp, tmp);
            lo = store + 1;
        } else {
            sort_quick(b, store + 1, hi, size, cmp, tmp);
            hi = store ? store - 1 : lo;
        }
    }
}

void qsort(void *base, size_t n, size_t size, int (*cmp)(const void *, const void *)) {
    unsigned char *b = (unsigned char *)base;
    if (n < 2 || !size) return;
    unsigned char *tmp = (unsigned char *)malloc(size);
    if (!tmp) {
        sort_insert(b, 0, n - 1, size, cmp, (unsigned char *)0);
        return;
    }
    sort_quick(b, 0, n - 1, size, cmp, tmp);
    free(tmp);
}

void perror(const char *s) {
    if (s && *s) printf("%s: errno %d\n", s, errno);
    else printf("errno %d\n", errno);
}

static int fs_errno(int r) {
    switch (r) {
        case RMI_ERR_INVAL: return EINVAL;
        case RMI_ERR_NOMEM: return ENOMEM;
        case RMI_ERR_NOENT: return ENOENT;
        case RMI_ERR_EXIST: return EEXIST;
        case RMI_ERR_ACCESS: return EACCES;
        case RMI_ERR_PERM: return EPERM;
        case RMI_ERR_BUSY: return EBUSY;
        case RMI_ERR_TOOBIG: return ENOSPC;
        case RMI_ERR_NOSYS: return ENOSYS;
        case RMI_ERR_BADFD: return EBADF;
        case RMI_ERR_AGAIN: return EAGAIN;
        case RMI_ERR_NOIMPL: return EOPNOTSUPP;
        case RMI_ERR_XDEV: return EXDEV;
        case RMI_ERR_NOTDIR: return ENOTDIR;
        case RMI_ERR_ISDIR: return EISDIR;
        case RMI_ERR_NOTEMPTY: return ENOTEMPTY;
        case RMI_ERR_ROFS: return EROFS;
        case RMI_ERR_NAMETOOLONG: return ENAMETOOLONG;
        default: return EIO;
    }
}

static long fs_call(const char *fn, const rmi_value_t *a, int n, int64_t *out) {
    rmi_space_t sp = space_named(&sp_fs, "fs");
    if (!sp) return -1;
    rmi_value_t ret[1];
    memset(ret, 0, sizeof(ret));
    int nret = 0;
    int r = rmi_call(sp, fn, a, n, ret, 1, &nret);
    if (r != RMI_OK) {
        errno = fs_errno(r);
        return -1;
    }
    if (out) *out = nret > 0 ? ret[0].u.i : 0;
    if (nret > 0) rmi_value_free(&ret[0]);
    return 0;
}

static int file_lock_call(const char *op, int fd) {
    rmi_value_t arg = { .type = RMI_INT, .u.i = fd };
    int64_t result;
    return fs_call(op, &arg, 1, &result) ? -1 : (int)result;
}

int rmi_fs_try_lock(int fd) { return file_lock_call("try_lock", fd); }
int rmi_fs_unlock(int fd) { return file_lock_call("unlock", fd); }
int rmi_fs_lock_held(int fd) { return file_lock_call("lock_held", fd); }

int open(const char *path, int flags, ...) {
    int mode = 0644;
    if (flags & O_CREAT) {
        va_list ap;
        va_start(ap, flags);
        mode = va_arg(ap, int);
        va_end(ap);
    }
    rmi_value_t a[3];
    memset(a, 0, sizeof(a));
    a[0].type = RMI_STR;
    a[0].u.s = path;
    a[1].type = RMI_INT;
    a[1].u.i = flags;
    a[2].type = RMI_INT;
    a[2].u.i = mode;
    int64_t fd = -1;
    if (fs_call("open", a, 3, &fd)) return -1;
    return (int)fd;
}

int close(int fd) {
    rmi_value_t a[1];
    memset(a, 0, sizeof(a));
    a[0].type = RMI_INT;
    a[0].u.i = fd;
    int64_t r = 0;
    if (fs_call("close", a, 1, &r)) return -1;
    return (int)r;
}

long read(int fd, void *buf, size_t n) {
    rmi_space_t sp = space_named(&sp_fs, "fs");
    if (!sp) return -1;
    /* The fs space caps one read at RMI_FS_MAX_READ (60000) bytes. */
    if (n > 60000) n = 60000;
    rmi_value_t a[2], ret[1];
    memset(a, 0, sizeof(a));
    memset(ret, 0, sizeof(ret));
    a[0].type = RMI_INT;
    a[0].u.i = fd;
    a[1].type = RMI_INT;
    a[1].u.i = (int64_t)n;
    int nret = 0;
    int r = rmi_call(sp, "read", a, 2, ret, 1, &nret);
    if (r != RMI_OK) {
        errno = fs_errno(r);
        return -1;
    }
    long got = 0;
    if (nret > 0 && ret[0].type == RMI_BYTES) {
        got = (long)(ret[0].u.b.len < n ? ret[0].u.b.len : n);
        if (got) memcpy(buf, ret[0].u.b.data, (size_t)got);
    }
    if (nret > 0) rmi_value_free(&ret[0]);
    return got;
}

#define FS_CHUNK 60000

long write(int fd, const void *buf, size_t n) {
    rmi_space_t sp = space_named(&sp_fs, "fs");
    if (!sp) return -1;
    long total = 0;
    while ((size_t)total < n) {
        size_t chunk = n - (size_t)total > FS_CHUNK ? FS_CHUNK : n - (size_t)total;
        rmi_value_t a[2], ret[1];
        memset(a, 0, sizeof(a));
        memset(ret, 0, sizeof(ret));
        a[0].type = RMI_INT;
        a[0].u.i = fd;
        a[1].type = RMI_BYTES;
        a[1].u.b.data = (const uint8_t *)buf + total;
        a[1].u.b.len = (uint32_t)chunk;
        int nret = 0;
        int r = rmi_call(sp, "write", a, 2, ret, 1, &nret);
        if (r != RMI_OK) {
            errno = fs_errno(r);
            return total ? total : -1;
        }
        long done = nret > 0 ? (long)ret[0].u.i : 0;
        if (nret > 0) rmi_value_free(&ret[0]);
        if (done <= 0) break;
        total += done;
    }
    return total;
}

long lseek(int fd, long off, int whence) {
    rmi_value_t a[3];
    memset(a, 0, sizeof(a));
    a[0].type = RMI_INT;
    a[0].u.i = fd;
    a[1].type = RMI_INT;
    a[1].u.i = off;
    a[2].type = RMI_INT;
    a[2].u.i = whence;
    int64_t r = 0;
    if (fs_call("lseek", a, 3, &r)) return -1;
    return (long)r;
}

static int fs_path_call(const char *fn, const char *path) {
    rmi_value_t a[1];
    memset(a, 0, sizeof(a));
    a[0].type = RMI_STR;
    a[0].u.s = path;
    int64_t r = 0;
    if (fs_call(fn, a, 1, &r)) return -1;
    return (int)r;
}

int unlink(const char *path) {
    return fs_path_call("unlink", path);
}

int rmdir(const char *path) {
    return fs_path_call("rmdir", path);
}

int mkdir(const char *path, unsigned int mode) {
    (void)mode;
    return fs_path_call("mkdir", path);
}

int rename(const char *from, const char *to) {
    rmi_value_t a[2];
    memset(a, 0, sizeof(a));
    a[0].type = RMI_STR;
    a[0].u.s = from;
    a[1].type = RMI_STR;
    a[1].u.s = to;
    int64_t r = 0;
    if (fs_call("rename", a, 2, &r)) return -1;
    return (int)r;
}

int chdir(const char *path) {
    return fs_path_call("chdir", path);
}

char *getcwd(char *buf, size_t cap) {
    rmi_space_t sp = space_named(&sp_fs, "fs");
    if (!sp) return NULL;
    rmi_value_t ret[1];
    memset(ret, 0, sizeof(ret));
    int nret = 0;
    if (rmi_call(sp, "getcwd", NULL, 0, ret, 1, &nret) != RMI_OK) return NULL;
    const char *src = nret > 0 && ret[0].type == RMI_STR && ret[0].u.s ? ret[0].u.s : "/";
    if (!buf) {
        buf = malloc(strlen(src) + 1);
        if (!buf) return NULL;
        cap = strlen(src) + 1;
    }
    if (!cap) return NULL;
    strncpy(buf, src, cap - 1);
    buf[cap - 1] = '\0';
    if (nret > 0) rmi_value_free(&ret[0]);
    return buf;
}

unsigned int sleep(unsigned int seconds) {
    sleep_ms((uint64_t)seconds * 1000u);
    return 0;
}

uint64_t uptime_ms(void) {
    rmi_space_t sp = space_named(&sp_time, "time");
    if (!sp) return 0;
    rmi_value_t v;
    if (rmi_get(sp, "uptime_ms", &v) != RMI_OK) return 0;
    uint64_t r = (uint64_t)v.u.i;
    rmi_value_free(&v);
    return r;
}

uint64_t monotonic_ns(void) {
    rmi_space_t sp = space_named(&sp_time, "time");
    if (!sp) return 0;
    rmi_value_t v;
    if (rmi_get(sp, "monotonic_ns", &v) != RMI_OK) return 0;
    uint64_t r = (uint64_t)v.u.i;
    rmi_value_free(&v);
    return r;
}

uint64_t realtime_ns(void) {
    rmi_space_t sp = space_named(&sp_time, "time");
    if (!sp) return 0;
    rmi_value_t v;
    if (rmi_get(sp, "realtime_ns", &v) != RMI_OK) return 0;
    uint64_t r = (uint64_t)v.u.i;
    rmi_value_free(&v);
    return r;
}

int sleep_ms(uint64_t ms) {
    rmi_space_t sp = space_named(&sp_time, "time");
    if (!sp) return -1;
    rmi_value_t a[1], ret[1];
    memset(a, 0, sizeof(a));
    memset(ret, 0, sizeof(ret));
    a[0].type = RMI_INT;
    a[0].u.i = (int64_t)ms;
    int nret = 0;
    int r = rmi_call(sp, "sleep_ms", a, 1, ret, 1, &nret);
    if (r == RMI_OK && nret > 0) rmi_value_free(&ret[0]);
    return r;
}

int usleep(uint64_t us) {
    return sleep_ms((us + 999) / 1000);
}

char *time_date(char *buf, unsigned int cap) {
    rmi_space_t sp = space_named(&sp_time, "time");
    if (!sp || !buf || !cap) return NULL;
    rmi_value_t ret[1];
    memset(ret, 0, sizeof(ret));
    int nret = 0;
    if (rmi_call(sp, "date", NULL, 0, ret, 1, &nret) != RMI_OK) return NULL;
    const char *src = nret > 0 && ret[0].type == RMI_STR && ret[0].u.s ? ret[0].u.s : "";
    strncpy(buf, src, cap - 1);
    buf[cap - 1] = '\0';
    if (nret > 0) rmi_value_free(&ret[0]);
    return buf;
}

int getpid(void) {
    rmi_space_t sp = space_named(&sp_proc, "process");
    if (!sp) return -1;
    rmi_value_t v;
    if (rmi_get(sp, "pid", &v) != RMI_OK) return -1;
    int pid = (int)v.u.i;
    rmi_value_free(&v);
    return pid;
}

void __assert_fail(const char *expr, const char *file, int line, const char *func) {
    printf("assertion failed: %s (%s:%d, %s)\n", expr, file, line, func);
    abort();
}

static FILE __rmi_stdin = { 0, 0, 0, 0 };
static FILE __rmi_stdout = { 1, 0, 0, O_WRONLY };
static FILE __rmi_stderr = { 2, 0, 0, O_WRONLY };

FILE *stdin = &__rmi_stdin;
FILE *stdout = &__rmi_stdout;
FILE *stderr = &__rmi_stderr;

static int file_mode(const char *mode) {
    if (!mode || (*mode != 'r' && *mode != 'w' && *mode != 'a')) {
        errno = EINVAL;
        return -1;
    }
    int base = *mode++, plus = 0, binary = 0, exclusive = 0;
    while (*mode) {
        if (*mode == '+' && !plus) plus = 1;
        else if (*mode == 'b' && !binary) binary = 1;
        else if (*mode == 'x' && base == 'w' && !exclusive) exclusive = O_EXCL;
        else { errno = EINVAL; return -1; }
        ++mode;
    }
    int flags = plus ? O_RDWR : base == 'r' ? O_RDONLY : O_WRONLY;
    return flags | exclusive | (base == 'w' ? O_CREAT|O_TRUNC : base == 'a' ? O_CREAT|O_APPEND : 0);
}

static FILE *file_alloc(int fd, int flags) {
    FILE *f = malloc(sizeof(*f));
    if (f) *f = (FILE){.fd=fd, .mode=flags};
    return f;
}

FILE *fopen(const char *path, const char *mode) {
    int flags = file_mode(mode);
    if (flags < 0) return NULL;
    if (!path) { errno = EINVAL; return NULL; }
    int fd = open(path, flags, 0644);
    if (fd < 0) return NULL;
    FILE *f = file_alloc(fd, flags);
    if (!f) close(fd);
    return f;
}

FILE *fdopen(int fd, const char *mode) {
    int flags = file_mode(mode);
    if (flags < 0) return NULL;
    rmi_value_t arg = { .type = RMI_INT, .u.i = fd };
    int64_t actual;
    if (fs_call("open_flags", &arg, 1, &actual)) {
        if (errno == ENOENT || errno == EINVAL) errno = EBADF;
        return NULL;
    }
    if ((actual & 3) != O_RDWR && (actual & 3) != (flags & 3)) {
        errno = EINVAL;
        return NULL;
    }
    /* A seek before every write is not atomic append. Require the descriptor
     * to have been opened with O_APPEND rather than weakening that guarantee. */
    if ((flags & O_APPEND) && !(actual & O_APPEND)) { errno = EOPNOTSUPP; return NULL; }
    return file_alloc(fd, flags);
}

int fclose(FILE *f) {
    if (!f) { errno = EINVAL; return EOF; }
    int result = close(f->fd);
    if (f == &__rmi_stdin || f == &__rmi_stdout || f == &__rmi_stderr) f->fd = -1;
    else free(f);
    return result;
}

FILE *freopen(const char *path, const char *mode, FILE *f) {
    if (!f) { errno = EINVAL; return NULL; }
    int flags = file_mode(mode);
    if (flags >= 0 && !path) errno = EOPNOTSUPP;
    int fd = flags < 0 || !path ? -1 : open(path, flags, 0644);
    if (fd >= 0) {
        if (fd == f->fd || f->fd < 0) {
            *f = (FILE){.fd=fd, .mode=flags|FILE_REDIRECTED};
            return f;
        }
        rmi_value_t args[] = {{.type=RMI_INT,.u.i=fd}, {.type=RMI_INT,.u.i=f->fd}};
        int64_t dst;
        int rc = fs_call("dup_to", args, 2, &dst);
        int e = errno;
        close(fd);
        if (!rc) {
            *f = (FILE){.fd=(int)dst, .mode=flags|FILE_REDIRECTED};
            return f;
        }
        errno = e;
    }
    int e = errno;
    fclose(f);
    errno = e;
    return NULL;
}

static int file_access(FILE *f, int writing) {
    int bad = !f || f->fd < 0 || ((f->mode & 3) == (writing ? O_RDONLY : O_WRONLY));
    if (bad) {
        if (f) __atomic_store_n(&f->err, 1, __ATOMIC_RELAXED);
        errno = EBADF;
    }
    return !bad;
}

/* One byte of pushback fits alongside the native open flags. The public
 * FILE layout remains unchanged. Sharing a stream requires caller locking. */
#define FILE_PUSH_VALID (1u << 28)
#define FILE_PUSH_MASK ((255u << 20) | FILE_PUSH_VALID)

int ungetc(int c, FILE *f) {
    if (!f || c == EOF || ((unsigned)f->mode & FILE_PUSH_VALID)) return EOF;
    f->mode = (int)(((unsigned)f->mode & ~FILE_PUSH_MASK) |
                    FILE_PUSH_VALID | ((unsigned)(unsigned char)c << 20));
    __atomic_store_n(&f->eof, 0, __ATOMIC_RELAXED);
    return (unsigned char)c;
}

int fgetc(FILE *f) {
    unsigned char c;
    return fread(&c, 1, 1, f) == 1 ? c : EOF;
}

size_t fread(void *ptr, size_t size, size_t n, FILE *f) {
    if (!f || !ptr || !size) return 0;
    if (!n || !file_access(f,0)) return 0;
    if (n > (size_t)-1 / size) { errno = EINVAL; return 0; }
    size_t want = size * n;
    size_t got = 0;
    if (want && ((unsigned)f->mode & FILE_PUSH_VALID)) {
        ((unsigned char *)ptr)[got++] = (unsigned char)((unsigned)f->mode >> 20);
        f->mode = (int)((unsigned)f->mode & ~FILE_PUSH_MASK);
    }
    /* The RMI fs space returns at most RMI_MSG_BUF_MAX (64 KiB) per call,
     * so a large read (a DOOM WAD lump, for example) arrives in several
     * pieces.  fread() must behave like POSIX fread(): keep going until
     * the whole request is satisfied or EOF. */
    while (got < want) {
        long r = read(f->fd, (unsigned char *)ptr + got, want - got);
        if (r < 0) {
            __atomic_store_n(&f->err, 1, __ATOMIC_RELAXED);
            break;
        }
        if (r == 0) {
            __atomic_store_n(&f->eof, 1, __ATOMIC_RELAXED);
            break;
        }
        got += (size_t)r;
    }
    return got / size;
}

size_t fwrite(const void *ptr, size_t size, size_t n, FILE *f) {
    if (!f || !ptr || !size) return 0;
    if (!n || !file_access(f,1)) return 0;
    if (n > (size_t)-1 / size) { errno = EINVAL; return 0; }
    size_t total = size * n;
    long done = write(f->fd, ptr, total);
    if (done < 0) {
        __atomic_store_n(&f->err, 1, __ATOMIC_RELAXED);
        return 0;
    }
    return (size_t)done / size;
}

char *fgets(char *s, int n, FILE *f) {
    if (!f || !s || n <= 0) return NULL;
    int i = 0;
    while (i + 1 < n) {
        int ch = fgetc(f);
        if (ch == EOF) {
            if (i == 0) return NULL;
            break;
        }
        s[i++] = (char)ch;
        if (ch == '\n') break;
    }
    s[i] = '\0';
    return s;
}

int fputc(int c, FILE *f) {
    unsigned char value = (unsigned char)c;
    if (!file_access(f,1)) return EOF;
    if (write(f->fd, &value, 1) != 1) {
        __atomic_store_n(&f->err, 1, __ATOMIC_RELAXED);
        return EOF;
    }
    return value;
}

int fputs(const char *s, FILE *f) {
    if (!s || !file_access(f,1)) return EOF;
    size_t len = strlen(s);
    return fwrite(s, 1, len, f) == len ? 0 : EOF;
}

int vfprintf(FILE *f, const char *fmt, va_list ap) {
    if (!file_access(f,1)) return -1;
    char buf[1024];
    va_list copy;
    va_copy(copy, ap);
    int n = vsnprintf(buf, sizeof(buf), fmt, copy);
    va_end(copy);
    if (n < 0) return n;
    char *out = buf;
    if (n >= (int)sizeof(buf)) {
        out = malloc((size_t)n + 1);
        if (!out) return -1;
        vsnprintf(out, (size_t)n + 1, fmt, ap);
    }
    int done = 0;
    while (done < n) {
        long w = write(f->fd, out + done, (size_t)(n - done));
        if (w <= 0) {
            __atomic_store_n(&f->err, 1, __ATOMIC_RELAXED);
            break;
        }
        done += (int)w;
    }
    if (out != buf) free(out);
    return done == n ? n : -1;
}

int fprintf(FILE *f, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int r = vfprintf(f, fmt, ap);
    va_end(ap);
    return r;
}

int fseek(FILE *f, long off, int whence) {
    if (!f) return -1;
    if (whence == SEEK_CUR && ((unsigned)f->mode & FILE_PUSH_VALID)) {
        if (off == (-__LONG_MAX__ - 1)) { errno = EINVAL; return -1; }
        --off;
    }
    if (lseek(f->fd, off, whence) < 0) return -1;
    f->mode = (int)((unsigned)f->mode & ~FILE_PUSH_MASK);
    __atomic_store_n(&f->eof, 0, __ATOMIC_RELAXED);
    return 0;
}

long ftell(FILE *f) {
    if (!f) return -1;
    long pos = lseek(f->fd, 0, SEEK_CUR);
    return pos > 0 && ((unsigned)f->mode & FILE_PUSH_VALID) ? pos - 1 : pos;
}

int feof(FILE *f) {
    return f ? __atomic_load_n(&f->eof, __ATOMIC_RELAXED) : 0;
}

int ferror(FILE *f) {
    return f ? __atomic_load_n(&f->err, __ATOMIC_RELAXED) : 0;
}

int remove(const char *path) {
    return unlink(path);
}

void setbuf(FILE *f, char *buf) {
    (void)f;
    (void)buf;
}

int setvbuf(FILE *f, char *buf, int mode, size_t size) {
    (void)f;
    (void)buf;
    (void)mode;
    (void)size;
    return 0;
}

double atof(const char *s) {
    return strtod(s, NULL);
}

void *bsearch(const void *key, const void *base, size_t n, size_t size,
              int (*cmp)(const void *, const void *)) {
    if (!key || !base || !cmp) return NULL;
    size_t lo = 0;
    size_t hi = n;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        const void *item = (const uint8_t *)base + mid * size;
        int r = cmp(key, item);
        if (r == 0) return (void *)item;
        if (r < 0) hi = mid;
        else lo = mid + 1;
    }
    return NULL;
}

long labs(long v) {
    return v < 0 ? -v : v;
}

div_t div(int num, int den) {
    div_t r;
    r.quot = den ? num / den : 0;
    r.rem = den ? num % den : num;
    return r;
}

ldiv_t ldiv(long num, long den) {
    ldiv_t r;
    r.quot = den ? num / den : 0;
    r.rem = den ? num % den : num;
    return r;
}

static unsigned int rand_state = 0x12345678u;

int rand(void) {
    unsigned int old = __atomic_load_n(&rand_state, __ATOMIC_RELAXED), next;
    do {
        next = old;
        next ^= next << 13;
        next ^= next >> 17;
        next ^= next << 5;
    } while (!__atomic_compare_exchange_n(&rand_state, &old, next, 1, __ATOMIC_RELAXED, __ATOMIC_RELAXED));
    return (int)(next & 0x7FFFFFFFu);
}

void srand(unsigned int seed) {
    __atomic_store_n(&rand_state, seed ? seed : 0x12345678u, __ATOMIC_RELAXED);
}

char **environ;

char *getenv(const char *name) {
    if (!name || !*name || strchr(name, '=')) return NULL;
    size_t n = strlen(name);
    if (environ)
        for (char **e = environ; *e; ++e)
            if (strncmp(*e, name, n) == 0 && (*e)[n] == '=') return *e + n + 1;
    return NULL;
}

size_t strnlen(const char *s, size_t n) {
    size_t i = 0;
    while (i < n && s[i]) i++;
    return i;
}

char *strtok(char *s, const char *delim) {
    struct rmi_thread_state *state = rmi_thread_state_current();
    return strtok_r(s, delim, &state->strtok_next);
}

char *strtok_r(char *s, const char *delim, char **save) {
    if (!s) s = *save;
    if (!s) return NULL;
    while (*s && strchr(delim, *s)) s++;
    if (!*s) {
        *save = s;
        return NULL;
    }
    char *start = s;
    while (*s && !strchr(delim, *s)) s++;
    if (*s) *s++ = '\0';
    *save = s;
    return start;
}

size_t strspn(const char *s, const char *accept) {
    size_t n = 0;
    while (s[n] && strchr(accept, s[n])) n++;
    return n;
}

size_t strcspn(const char *s, const char *reject) {
    size_t n = 0;
    while (s[n] && !strchr(reject, s[n])) n++;
    return n;
}

char *strpbrk(const char *s, const char *accept) {
    while (*s) {
        if (strchr(accept, *s)) return (char *)s;
        s++;
    }
    return NULL;
}

void *memchr(const void *s, int c, size_t n) {
    const unsigned char *p = (const unsigned char *)s;
    for (size_t i = 0; i < n; i++)
        if (p[i] == (unsigned char)c) return (void *)(p + i);
    return NULL;
}

void *memrchr(const void *s, int c, size_t n) {
    const unsigned char *p = (const unsigned char *)s;
    for (size_t i = n; i > 0; i--)
        if (p[i - 1] == (unsigned char)c) return (void *)(p + i - 1);
    return NULL;
}

int strcasecmp(const char *a, const char *b) {
    while (*a && *b) {
        int ca = tolower((unsigned char)*a++);
        int cb = tolower((unsigned char)*b++);
        if (ca != cb) return ca - cb;
    }
    return (int)(unsigned char)*a - (int)(unsigned char)*b;
}

int strncasecmp(const char *a, const char *b, size_t n) {
    for (size_t i = 0; i < n; i++) {
        int ca = tolower((unsigned char)a[i]);
        int cb = tolower((unsigned char)b[i]);
        if (ca != cb) return ca - cb;
        if (!a[i]) return 0;
    }
    return 0;
}

char *strerror(int err) {
    switch (err) {
        case 0: return "success";
        case EPERM: return "operation not permitted";
        case ENOENT: return "no such file or directory";
        case EIO: return "input/output error";
        case EBADF: return "bad file descriptor";
        case EAGAIN: return "resource temporarily unavailable";
        case ENOMEM: return "out of memory";
        case EACCES: return "permission denied";
        case EBUSY: return "resource busy";
        case EEXIST: return "file exists";
        case ENOTDIR: return "not a directory";
        case EISDIR: return "is a directory";
        case EINVAL: return "invalid argument";
        case ENOSPC: return "no space left";
        case EPIPE: return "broken pipe";
        case ERANGE: return "result out of range";
        case ENOSYS: return "function not implemented";
        case ENOTEMPTY: return "directory not empty";
        case ESRCH: return "no such process";
        case EINTR: return "interrupted system call";
        case ENXIO: return "no such device or address";
        case E2BIG: return "argument list too long";
        case ENOEXEC: return "exec format error";
        case ECHILD: return "no child processes";
        case EFAULT: return "bad address";
        case EXDEV: return "cross-device link";
        case ENODEV: return "no such device";
        case ENFILE: return "too many open files in system";
        case EMFILE: return "too many open files";
        case ENOTTY: return "inappropriate ioctl for device";
        case ETXTBSY: return "text file busy";
        case EFBIG: return "file too large";
        case ESPIPE: return "illegal seek";
        case EROFS: return "read-only file system";
        case EMLINK: return "too many links";
        case EDOM: return "numerical argument out of domain";
        case EDEADLK: return "resource deadlock avoided";
        case ENAMETOOLONG: return "file name too long";
        case ENOBUFS: return "no buffer space available";
        case EISCONN: return "already connected";
        case ENOTCONN: return "not connected";
        case EOPNOTSUPP: return "operation not supported";
        case ETIMEDOUT: return "connection timed out";
        case EALREADY: return "operation already in progress";
        case EINPROGRESS: return "operation now in progress";
        case ECANCELED: return "operation canceled";
        default: return "unknown error";
    }
}

/* POSIX and GNU strerror_r have different return ABIs. The POSIX
 * declaration binds to __xpg_strerror_r, while GNU callers use the
 * symbol strerror_r and must honor its returned pointer. */
int __xpg_strerror_r(int err, char *buf, size_t cap) {
    if (!buf && cap) return EINVAL;
    const char *msg = strerror(err);
    int unknown = strcmp(msg, "unknown error") == 0;
    int n = unknown ? snprintf(buf, cap, "Unknown error %d", err)
                    : snprintf(buf, cap, "%s", msg);
    if (n < 0 || (size_t)n >= cap) return ERANGE;
    return unknown ? EINVAL : 0;
}

char *rmi_gnu_strerror_r(int err, char *buf, size_t cap) __asm__("strerror_r");
char *rmi_gnu_strerror_r(int err, char *buf, size_t cap) {
    char *msg = strerror(err);
    if (strcmp(msg, "unknown error") != 0 || !buf || !cap) return msg;
    (void)snprintf(buf, cap, "Unknown error %d", err);
    return buf;
}

static time_t realtime_seconds(void) {
    return (time_t)(realtime_ns() / 1000000000ULL);
}

time_t time(time_t *out) {
    time_t t = realtime_seconds();
    if (out) *out = t;
    return t;
}

clock_t clock(void) {
    return (clock_t)(realtime_ns() / 1000ULL);
}

double difftime(time_t end, time_t start) {
    return (double)(end - start);
}

static void civil_from_days(int64_t z, int *y, unsigned *m, unsigned *d) {
    z += 719468;
    int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    unsigned doe = (unsigned)(z - era * 146097);
    unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    int64_t yy = (int64_t)yoe + era * 400;
    unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    unsigned mp = (5 * doy + 2) / 153;
    unsigned dd = doy - (153 * mp + 2) / 5 + 1;
    unsigned mm = mp < 10 ? mp + 3 : mp - 9;
    *y = (int)(yy + (mm <= 2));
    *m = mm;
    *d = dd;
}

static int days_from_civil(int y, unsigned m, unsigned d) {
    y -= m <= 2;
    int64_t era = (y >= 0 ? y : y - 399) / 400;
    unsigned yoe = (unsigned)(y - era * 400);
    unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return (int)(era * 146097 + (int64_t)doe - 719468);
}

struct tm *gmtime_r(const time_t *t, struct tm *out) {
    if (!t || !out) return NULL;
    int64_t days = *t / 86400;
    int64_t secs = *t % 86400;
    if (secs < 0) {
        secs += 86400;
        days--;
    }
    int y;
    unsigned m, d;
    civil_from_days(days, &y, &m, &d);
    out->tm_year = y - 1900;
    out->tm_mon = (int)m - 1;
    out->tm_mday = (int)d;
    out->tm_hour = (int)(secs / 3600);
    out->tm_min = (int)((secs % 3600) / 60);
    out->tm_sec = (int)(secs % 60);
    out->tm_wday = (int)((days % 7 + 11) % 7);
    out->tm_yday = (int)(days - days_from_civil(y, 1, 1));
    out->tm_isdst = 0;
    return out;
}

struct tm *gmtime(const time_t *t) {
    return gmtime_r(t, &rmi_thread_state_current()->tm_buf);
}

struct tm *localtime_r(const time_t *t, struct tm *out) {
    return gmtime_r(t, out);
}

struct tm *localtime(const time_t *t) {
    return gmtime_r(t, &rmi_thread_state_current()->tm_buf);
}

time_t mktime(struct tm *tm) {
    if (!tm) return -1;
    time_t t = (time_t)days_from_civil(tm->tm_year + 1900, (unsigned)tm->tm_mon + 1, (unsigned)tm->tm_mday) * 86400 +
               tm->tm_hour * 3600 + tm->tm_min * 60 + tm->tm_sec;
    struct tm norm;
    if (gmtime_r(&t, &norm)) {
        tm->tm_wday = norm.tm_wday;
        tm->tm_yday = norm.tm_yday;
    }
    return t;
}

static const char *wkday[] = { "Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday" };
static const char *month_name[] = { "January", "February", "March", "April", "May", "June", "July", "August",
                                    "September", "October", "November", "December" };

size_t strftime(char *buf, size_t cap, const char *fmt, const struct tm *tm) {
    if (!buf || !cap || !fmt || !tm) return 0;
    size_t o = 0;
    for (const char *p = fmt; *p; p++) {
        if (*p != '%') {
            if (o + 1 < cap) buf[o] = *p;
            o++;
            continue;
        }
        p++;
        int w = 0;
        char tmp[64];
        switch (*p) {
            case 'Y': w = snprintf(tmp, sizeof(tmp), "%04d", tm->tm_year + 1900); break;
            case 'y': w = snprintf(tmp, sizeof(tmp), "%02d", (tm->tm_year + 1900) % 100); break;
            case 'm': w = snprintf(tmp, sizeof(tmp), "%02d", tm->tm_mon + 1); break;
            case 'd': w = snprintf(tmp, sizeof(tmp), "%02d", tm->tm_mday); break;
            case 'H': w = snprintf(tmp, sizeof(tmp), "%02d", tm->tm_hour); break;
            case 'M': w = snprintf(tmp, sizeof(tmp), "%02d", tm->tm_min); break;
            case 'S': w = snprintf(tmp, sizeof(tmp), "%02d", tm->tm_sec); break;
            case 'j': w = snprintf(tmp, sizeof(tmp), "%03d", tm->tm_yday + 1); break;
            case 'a': w = snprintf(tmp, sizeof(tmp), "%.3s", wkday[tm->tm_wday]); break;
            case 'A': w = snprintf(tmp, sizeof(tmp), "%s", wkday[tm->tm_wday]); break;
            case 'b': w = snprintf(tmp, sizeof(tmp), "%.3s", month_name[tm->tm_mon]); break;
            case 'B': w = snprintf(tmp, sizeof(tmp), "%s", month_name[tm->tm_mon]); break;
            case 'p': w = snprintf(tmp, sizeof(tmp), "%s", tm->tm_hour < 12 ? "AM" : "PM"); break;
            case 'Z': w = snprintf(tmp, sizeof(tmp), "UTC"); break;
            case '%': tmp[0] = '%'; tmp[1] = '\0'; w = 1; break;
            default: tmp[0] = '%'; tmp[1] = *p; tmp[2] = '\0'; w = 2; break;
        }
        for (int i = 0; i < w; i++) {
            if (o + 1 < cap) buf[o] = tmp[i];
            o++;
        }
    }
    buf[o < cap ? o : cap - 1] = '\0';
    return o;
}

int access(const char *path, int mode) {
    if (!path) return -1;
    rmi_space_t sp = space_named(&sp_fs, "fs");
    if (!sp) return -1;
    rmi_value_t a[1], out[1];
    memset(a, 0, sizeof(a));
    memset(out, 0, sizeof(out));
    a[0].type = RMI_STR;
    a[0].u.s = path;
    int nret = 0;
    if (rmi_call(sp, "stat", a, 1, out, 1, &nret) != RMI_OK) return -1;
    if (nret <= 0 || out[0].type != RMI_STR) return -1;
    unsigned long st_mode = 0;
    const char *p = strstr(out[0].u.s, "mode=");
    if (p) st_mode = strtoul(p + 5, NULL, 8);
    rmi_value_free(&out[0]);
    if (mode == F_OK) return 0;
    if ((mode & R_OK) && !(st_mode & 0444)) return -1;
    if ((mode & W_OK) && !(st_mode & 0222)) return -1;
    if ((mode & X_OK) && !(st_mode & 0111)) return -1;
    return 0;
}

int isatty(int fd) {
    return fd >= 0 && fd <= 2 ? 1 : 0;
}

int ftruncate(int fd, long len) {
    rmi_space_t sp = space_named(&sp_fs, "fs");
    if (!sp) return -1;
    rmi_value_t a[2], out[1];
    memset(a, 0, sizeof(a));
    memset(out, 0, sizeof(out));
    a[0].type = RMI_INT;
    a[0].u.i = fd;
    a[1].type = RMI_INT;
    a[1].u.i = len;
    int nret = 0;
    int r = rmi_call(sp, "ftruncate", a, 2, out, 1, &nret);
    if (nret > 0) rmi_value_free(&out[0]);
    return r == RMI_OK ? 0 : -1;
}
