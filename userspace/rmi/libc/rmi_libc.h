// SPDX-License-Identifier: MIT
// Copyright (c) 2026 korbolajnennikolaj

// rmi_libc.h — helpers shared by the librmi modules that wrap kernel
// spaces (rmi_process.c, rmi_scheduler.c). Internal to the library:
// every function is a static inline.

#ifndef LUOS_RMI_LIBC_H
#define LUOS_RMI_LIBC_H

#include "rmi_sys.h"

#include "rmi.h"

#include <errno.h>
#include <string.h>

/* Imports the named kernel space once and keeps its handle. Returns 0
 * when the kernel has no such space. */
static inline rmi_space_t rmi_libc_space(rmi_space_t *cache, const char *name) {
    rmi_space_t h = __atomic_load_n(cache, __ATOMIC_ACQUIRE);
    if (!h) {
        h = rmi_import(RMI_NAMED, name);
        if (h) {
            rmi_space_t empty = 0;
            if (!__atomic_compare_exchange_n(cache, &empty, h, 0,
                                             __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
                h = empty;
        }
    }
    return h;
}

/* Fails the calling function: maps an RMI error code onto errno and
 * returns -1. */
static inline int rmi_libc_fail(int rmi_err) {
    switch (rmi_err) {
        case RMI_ERR_INVAL:
        case RMI_ERR_TOOBIG: errno = EINVAL; break;
        case RMI_ERR_NOMEM: errno = ENOMEM; break;
        case RMI_ERR_NOENT: errno = ENOENT; break;
        case RMI_ERR_ACCESS: errno = EACCES; break;
        case RMI_ERR_PERM: errno = EPERM; break;
        case RMI_ERR_BUSY: errno = EBUSY; break;
        case RMI_ERR_TIMEOUT:
        case RMI_ERR_AGAIN: errno = EAGAIN; break;
        case RMI_ERR_INTR: errno = EINTR; break;
        case RMI_ERR_NOSPACE: errno = ENOSPC; break;
        case RMI_ERR_NOIMPL:
        case RMI_ERR_NOSYS: errno = ENOSYS; break;
        default: errno = EIO; break;
    }
    return -1;
}

/* Calls the function `fn` of the space `sp` and copies its text answer
 * into `buf` the way snprintf() does: at most size - 1 characters and a
 * terminator. Returns the length of the whole answer, or -1 with errno
 * set when the kernel has no such function, the call failed or the
 * answer is not a string. The answer itself lives in the RMI arena and
 * is gone after the next RMI call, hence the copy. */
static inline int rmi_libc_text(rmi_space_t sp, const char *fn, const rmi_value_t *args, int nargs, char *buf,
                                size_t size) {
    rmi_value_t ret[1];
    int nret = 0;
    int r;
    size_t len, n;

    memset(ret, 0, sizeof(ret));
    r = rmi_call(sp, fn, args, nargs, ret, 1, &nret);
    if (r != RMI_OK) return rmi_libc_fail(r);
    if (nret < 1 || ret[0].type != RMI_STR || !ret[0].u.s) {
        errno = EIO;
        return -1;
    }
    len = strlen(ret[0].u.s);
    if (size) {
        n = len < size - 1 ? len : size - 1;
        if (n) memcpy(buf, ret[0].u.s, n);
        buf[n] = '\0';
    }
    return (int)len;
}

/* ---------------------------------------------------------------- */
/* key=value lines                                                  */
/* ---------------------------------------------------------------- */

static inline int rmi_field_space(char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r';
}

/* Looks up `key` in a "key=value key=value" line of a kernel space and
 * stores the length of its value in *len. A value ends where the next
 * `key=` token starts, so it may contain spaces. Returns a pointer
 * into `line`, or NULL when the line has no such field. */
static inline const char *rmi_field_value(const char *line, const char *key, size_t *len) {
    size_t klen = strlen(key);
    const char *p = line;

    while (*p) {
        const char *start, *v, *e;
        while (rmi_field_space(*p)) p++;
        start = p;
        while (*p && !rmi_field_space(*p) && *p != '=') p++;
        if ((size_t)(p - start) == klen && memcmp(start, key, klen) == 0 && *p == '=') {
            v = p + 1;
            e = v;
            while (*e) {
                if (rmi_field_space(*e)) {
                    /* a `name=` token behind the whitespace ends the value */
                    const char *q = e, *id;
                    while (rmi_field_space(*q)) q++;
                    id = q;
                    while (*q && !rmi_field_space(*q) && *q != '=') q++;
                    if (q > id && *q == '=') break;
                    e = q;
                } else {
                    e++;
                }
            }
            while (e > v && rmi_field_space(e[-1])) e--;
            *len = (size_t)(e - v);
            return v;
        }
        /* not a key: skip the rest of the word */
        while (*p && !rmi_field_space(*p)) p++;
    }
    return NULL;
}

/* Copies the value of `key` into `dst` (at most cap - 1 characters and
 * a terminator). `dst` becomes an empty string when the field is
 * missing. */
static inline void rmi_field_copy(char *dst, size_t cap, const char *line, const char *key) {
    size_t len = 0;
    const char *v = rmi_field_value(line, key, &len);

    if (!v) len = 0;
    if (!cap) return;
    if (len >= cap) len = cap - 1;
    if (len) memcpy(dst, v, len);
    dst[len] = '\0';
}

/* The value of `key` as a decimal integer, `def` when the field is
 * missing or not a number. */
static inline long long rmi_field_int(const char *line, const char *key, long long def) {
    size_t len = 0, i = 0;
    const char *v = rmi_field_value(line, key, &len);
    unsigned long long n = 0;
    int neg = 0;

    if (!v || !len) return def;
    if (v[0] == '-') {
        neg = 1;
        i = 1;
    } else if (v[0] == '+') {
        i = 1;
    }
    if (i >= len) return def;
    for (; i < len; i++) {
        if (v[i] < '0' || v[i] > '9') return def;
        n = n * 10 + (unsigned long long)(v[i] - '0');
    }
    return neg ? -(long long)n : (long long)n;
}

#endif
