// SPDX-License-Identifier: MIT
// Copyright (c) 2026 korbolajnennikolaj

// rmi_user.c — the RMI root library for ring-3 programs (C, C++ and
// anything else that links the C ABI). Same rmi.h as the kernel, another
// transport: every operation is one "doorbell" syscall (rmi_proto.h)
// which the kernel turns into a call on the space with this process'
// pid as principal. Binary servants are started by the kernel the first
// time something in their space is triggered: the program gets the space
// name as argv[1], calls rmi_attach(argv[1]) and serves calls.
//
// There is no heap here: strings and bytes coming back from the kernel
// are copied into a bump arena. Call rmi_arena_reset() when the values
// of the previous exchange are no longer needed (rmi_serve() does it
// before every call it hands out).

#include "rmi_thread_state.h"

#include <stddef.h>

#ifdef RMI_HAVE_LIBC
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#endif

#ifndef RMI_HAVE_LIBC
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
static size_t cstrlen(const char *s) {
    size_t n = 0;
    while (s[n]) n++;
    return n;
}
static int strcmp_(const char *a, const char *b) {
    while (*a && *a == *b) {
        a++;
        b++;
    }
    return (int)(unsigned char)*a - (int)(unsigned char)*b;
}
static void strncpy_(char *dst, const char *src, size_t cap) {
    size_t i = 0;
    for (; src && src[i] && i + 1 < cap; i++) dst[i] = src[i];
    dst[i] = '\0';
}
#else
#include <string.h>
#define cstrlen strlen
#define strcmp_ strcmp
/* strncpy() with a NULL source is undefined behaviour, and the doorbell
 * helpers below pass NULL whenever an operation has no name or path.
 * Keep the same "copy at most cap-1 bytes and terminate" semantics as
 * the freestanding build instead of calling libc strncpy(). */
static void strncpy_(char *dst, const char *src, size_t cap) {
    size_t i = 0;
    if (src)
        for (; src[i] && i + 1 < cap; i++) dst[i] = src[i];
    if (cap) dst[i] = '\0';
}
#endif

/* ---------------------------------------------------------------- */
/* Arena and errors                                                 */
/* ---------------------------------------------------------------- */

static struct rmi_thread_state initial_state;

struct rmi_thread_state *rmi_thread_state_current(void) {
    struct rmi_msg m;
    rmi_msg_init(&m, RMI_OP_THREAD_TLS);
    long base = rmi_syscall3(RMI_DOORBELL_NR_LONG, (long)&m, 0, 0);
    return base > 0 ? (struct rmi_thread_state *)(uintptr_t)base : &initial_state;
}

int rmi_initial_thread_state(const struct rmi_thread_state *state) {
    return state == &initial_state || state->is_initial;
}

void *rmi_cxx_eh_globals(void) {
    return rmi_thread_state_current()->cxx_eh_globals;
}

void rmi_arena_reset(void) {
    struct rmi_thread_state *state = rmi_thread_state_current();
    state->arena_pos = 0;
}

static void *arena_alloc(unsigned int n) {
    struct rmi_thread_state *state = rmi_thread_state_current();
    if (n == 0) n = 1;
    unsigned int a = (n + 15u) & ~15u;
    if (a < n || a > RMI_ARENA_SIZE - state->arena_pos) return NULL;
    void *p = state->arena + state->arena_pos;
    state->arena_pos += a;
    return p;
}

int rmi_errno(void) {
    struct rmi_thread_state *state = rmi_thread_state_current();
    return state->rmi_error;
}

static int ret_code(int e) {
    struct rmi_thread_state *state = rmi_thread_state_current();
    if (e < 0) state->rmi_error = e;
    return e;
}

/* ---------------------------------------------------------------- */
/* Values                                                           */
/* ---------------------------------------------------------------- */

void rmi_value_clear(rmi_value_t *v) {
    memset(v, 0, sizeof(*v));
}

void rmi_value_free(rmi_value_t *v) {
    (void)v; /* arena memory goes away with rmi_arena_reset() */
}

int rmi_value_set_str(rmi_value_t *v, const char *s) {
    size_t n = s ? cstrlen(s) + 1 : 1;
    if (n > RMI_ARENA_SIZE) return RMI_ERR_NOMEM;
    char *p = (char *)arena_alloc((unsigned int)n);
    if (!p) return RMI_ERR_NOMEM;
    if (s) memcpy(p, s, n);
    else p[0] = '\0';
    v->type = RMI_STR;
    v->u.s = p;
    v->u.b.len = s ? (uint32_t)(n - 1) : 0;
    return RMI_OK;
}

int rmi_value_set_bytes(rmi_value_t *v, const void *data, unsigned int len) {
    unsigned char *p = (unsigned char *)arena_alloc(len ? len : 1);
    if (!p) return RMI_ERR_NOMEM;
    if (len) memcpy(p, data, len);
    v->type = RMI_BYTES;
    v->u.b.data = p;
    v->u.b.len = len;
    return RMI_OK;
}

int rmi_value_dup(const rmi_value_t *src, rmi_value_t *dst) {
    if (!src) {
        rmi_value_clear(dst);
        return RMI_OK;
    }
    *dst = *src;
    if (src->type == RMI_STR) {
        if (!src->u.s) return rmi_value_set_str(dst, NULL);
        if (src->u.b.len) {
            if (src->u.b.len >= RMI_ARENA_SIZE) return RMI_ERR_NOMEM;
            char *p = (char *)arena_alloc(src->u.b.len + 1);
            if (!p) return RMI_ERR_NOMEM;
            memcpy(p, src->u.s, src->u.b.len);
            p[src->u.b.len] = '\0';
            dst->u.s = p;
            dst->u.b.len = src->u.b.len;
            return RMI_OK;
        }
        return rmi_value_set_str(dst, src->u.s);
    }
    if (src->type == RMI_BYTES) return rmi_value_set_bytes(dst, src->u.b.data, src->u.b.len);
    return RMI_OK;
}

int rmi_value_type_from_name(const char *name) {
    static const char *names[] = {"nil", "bool", "int", "float", "str", "bytes"};
    if (!name) return -1;
    for (int t = 0; t <= RMI_BYTES; t++)
        if (strcmp_(names[t], name) == 0) return t;
    return -1;
}

const char *rmi_type_name(int type) {
    static const char *names[] = {"nil", "bool", "int", "float", "str", "bytes"};
    return (type >= 0 && type <= RMI_BYTES) ? names[type] : "?";
}

const char *rmi_strerror(int err) {
    switch (err) {
    case RMI_OK: return "ok";
    case RMI_ERR_INVAL: return "invalid argument";
    case RMI_ERR_NOMEM: return "out of memory";
    case RMI_ERR_NOENT: return "no such object";
    case RMI_ERR_EXIST: return "already exists";
    case RMI_ERR_ACCESS: return "access denied by the variable role";
    case RMI_ERR_NOIMPL: return "not implemented";
    case RMI_ERR_BUSY: return "busy";
    case RMI_ERR_IO: return "i/o error";
    case RMI_ERR_TOOBIG: return "too big";
    case RMI_ERR_TIMEOUT: return "timeout";
    case RMI_ERR_CALLBACK: return "callback failed";
    case RMI_ERR_NOTLOADED: return "servant not loaded";
    case RMI_ERR_PROTO: return "protocol error";
    case RMI_ERR_NOSPACE: return "no space left";
    case RMI_ERR_PERM: return "permission denied";
    case RMI_ERR_INTR: return "interrupted";
    case RMI_ERR_NOSYS: return "not supported here";
    case RMI_ERR_AGAIN: return "stream would block";
    case RMI_ERR_BADFD: return "bad file descriptor";
    case RMI_ERR_CLOSED: return "stream peer closed";
    case RMI_ERR_LOOP: return "@import cycle (or nested too deep)";
    default: return "unknown error";
    }
}

const char *rmi_version(void) {
    return RMI_VERSION_STRING;
}

static const char *trim(const char *s) {
    while (*s == ' ' || *s == '\t') s++;
    return s;
}

static int number_ends(const char *end) {
    while (*end == ' ' || *end == '\t') end++;
    return *end == '\0';
}

static int hex_val(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static int unescape(const char *s, size_t n, char *out, size_t cap) {
    size_t o = 0;
    for (size_t i = 0; i < n; i++) {
        char c = s[i];
        if (c != '\\') {
            if (o >= cap) return -1;
            out[o++] = c;
            continue;
        }
        if (++i >= n) return -1;
        char e = s[i];
        char decoded;
        switch (e) {
            case 'n': decoded = '\n'; break;
            case 't': decoded = '\t'; break;
            case 'r': decoded = '\r'; break;
            case '0': decoded = '\0'; break;
            case '\\': decoded = '\\'; break;
            case '"': decoded = '"'; break;
            case '\'': decoded = '\''; break;
            case 'x': {
                if (i + 2 >= n) return -1;
                int hi = hex_val(s[i + 1]), lo = hex_val(s[i + 2]);
                if (hi < 0 || lo < 0) return -1;
                decoded = (char)((hi << 4) | lo);
                i += 2;
                break;
            }
            default: return -1;
        }
        if (o >= cap) return -1;
        out[o++] = decoded;
    }
    return (int)o;
}

int rmi_value_parse(const char *text, rmi_type_t type, rmi_value_t *out) {
    if (!text || !out) return RMI_ERR_INVAL;
    rmi_value_clear(out);
    out->type = (uint8_t)type;
    if (type == RMI_NIL) return RMI_OK;
    const char *s = trim(text);
    if (type == RMI_BOOL) {
        if (!*s || strcmp_(s, "false") == 0 || strcmp_(s, "0") == 0 || strcmp_(s, "off") == 0 || strcmp_(s, "no") == 0) {
            out->u.i = 0;
            return RMI_OK;
        }
        if (strcmp_(s, "true") == 0 || strcmp_(s, "1") == 0 || strcmp_(s, "on") == 0 || strcmp_(s, "yes") == 0) {
            out->u.i = 1;
            return RMI_OK;
        }
        return RMI_ERR_INVAL;
    }
    if (type == RMI_INT) {
        char *end;
        errno = 0;
        long v = strtol(s, &end, 0);
        if (end == s || !number_ends(end)) return RMI_ERR_INVAL;
        if (errno == ERANGE) return RMI_ERR_TOOBIG;
        out->u.i = (int64_t)v;
        return RMI_OK;
    }
    if (type == RMI_FLOAT) {
        char *end;
        errno = 0;
        double v = strtod(s, &end);
        if (end == s || !number_ends(end)) return RMI_ERR_INVAL;
        if (errno == ERANGE) return RMI_ERR_TOOBIG;
        out->u.f = v;
        return RMI_OK;
    }
    if (type == RMI_BYTES && strncmp(s, "hex:", 4) == 0) {
        size_t hn = cstrlen(s + 4);
        if (hn % 2) return RMI_ERR_INVAL;
        uint32_t len = (uint32_t)(hn / 2);
        unsigned char *data = (unsigned char *)arena_alloc(len ? len : 1);
        if (!data) return RMI_ERR_NOMEM;
        for (uint32_t i = 0; i < len; i++) {
            int hi = hex_val(s[4 + 2 * i]), lo = hex_val(s[5 + 2 * i]);
            if (hi < 0 || lo < 0) return RMI_ERR_INVAL;
            data[i] = (unsigned char)((hi << 4) | lo);
        }
        out->u.b.data = data;
        out->u.b.len = len;
        return RMI_OK;
    }
    size_t n = cstrlen(s);
    const char *body = s;
    int quoted = 0;
    if (n >= 2 && s[0] == '"' && s[n - 1] == '"') {
        body = s + 1;
        n -= 2;
        quoted = 1;
    }
    size_t cap = n + 2;
    char *buf = (char *)arena_alloc((unsigned int)cap);
    if (!buf) return RMI_ERR_NOMEM;
    int len;
    if (quoted) {
        len = unescape(body, n, buf, cap - 1);
        if (len < 0) return RMI_ERR_INVAL;
    } else {
        memcpy(buf, body, n);
        buf[n] = '\0';
        len = (int)n;
    }
    if (type == RMI_STR) {
        buf[len] = '\0';
        out->u.s = buf;
        out->u.b.len = (uint32_t)len;
    } else {
        out->u.b.len = (uint32_t)len;
        out->u.b.data = (const unsigned char *)buf;
    }
    return RMI_OK;
}

static char *put_str(char *p, char *end, const char *s) {
    while (*s && p < end) *p++ = *s++;
    return p;
}

static char *put_int(char *p, char *end, int64_t v) {
    char tmp[24];
    int n = 0;
    uint64_t u = v < 0 ? (uint64_t)(-v) : (uint64_t)v;
    do {
        tmp[n++] = (char)('0' + (u % 10));
        u /= 10;
    } while (u);
    if (v < 0 && p < end) *p++ = '-';
    while (n && p < end) *p++ = tmp[--n];
    return p;
}

int rmi_value_format(const rmi_value_t *v, char *buf, size_t cap) {
    if (!v || !buf || cap == 0) return RMI_ERR_INVAL;
    char *p = buf, *end = buf + cap - 1;
    switch (v->type) {
    case RMI_NIL:
        p = put_str(p, end, "nil");
        break;
    case RMI_BOOL:
        p = put_str(p, end, v->u.i ? "true" : "false");
        break;
    case RMI_INT:
        p = put_int(p, end, v->u.i);
        break;
    case RMI_FLOAT: {
        char tmp[64];
        int n = snprintf(tmp, sizeof(tmp), "%.17g", v->u.f);
        if (n < 0) n = 0;
        while (n > 0 && tmp[n - 1] == '0') n--;
        if (n > 0 && tmp[n - 1] == '.') n--;
        tmp[n] = '\0';
        p = put_str(p, end, tmp);
        break;
    }
    case RMI_STR:
        if (p < end) *p++ = '"';
        p = put_str(p, end, v->u.s ? v->u.s : "");
        if (p < end) *p++ = '"';
        break;
    case RMI_BYTES:
        p = put_str(p, end, "bytes[");
        p = put_int(p, end, (int64_t)v->u.b.len);
        p = put_str(p, end, "]");
        break;
    default:
        p = put_str(p, end, "?");
    }
    *p = '\0';
    return RMI_OK;
}

/* ---------------------------------------------------------------- */
/* Wire format (must match rmi_wire.c byte for byte)                */
/* ---------------------------------------------------------------- */

int rmi_wire_size(const rmi_value_t *v, int n) {
    unsigned int size = RMI_WIRE_LIST_HDR;
    for (int i = 0; i < n; i++) {
        size += RMI_WIRE_HDR;
        if (v[i].type == RMI_BOOL) size += 1;
        else if (v[i].type == RMI_INT || v[i].type == RMI_FLOAT) size += 8;
        else if (v[i].type == RMI_STR) {
            unsigned int len = v[i].u.b.len ? v[i].u.b.len : (unsigned int)cstrlen(v[i].u.s);
            if (len > RMI_MAX_BYTES) return RMI_ERR_TOOBIG;
            size += 4 + len;
        } else if (v[i].type == RMI_BYTES) {
            if (v[i].u.b.len > RMI_MAX_BYTES) return RMI_ERR_TOOBIG;
            size += 4 + v[i].u.b.len;
        }
    }
    return (int)size;
}

int rmi_wire_encode(uint8_t *buf, uint32_t cap, const rmi_value_t *v, int n) {
    int need = rmi_wire_size(v, n);
    if (need < 0) return need;
    if ((uint32_t)need > cap) return RMI_ERR_TOOBIG;
    unsigned int o = 0;
    uint16_t count = (uint16_t)n;
    memcpy(buf + o, &count, 2);
    o += 2;
    for (int i = 0; i < n; i++) {
        buf[o++] = v[i].type;
        if (v[i].type == RMI_BOOL) {
            buf[o++] = v[i].u.i ? 1 : 0;
        } else if (v[i].type == RMI_INT) {
            int64_t x = v[i].u.i;
            memcpy(buf + o, &x, 8);
            o += 8;
        } else if (v[i].type == RMI_FLOAT) {
            double f = v[i].u.f;
            memcpy(buf + o, &f, 8);
            o += 8;
        } else if (v[i].type == RMI_STR) {
            uint32_t len = v[i].u.b.len ? v[i].u.b.len : (uint32_t)cstrlen(v[i].u.s);
            memcpy(buf + o, &len, 4);
            o += 4;
            memcpy(buf + o, v[i].u.s, len);
            o += len;
        } else if (v[i].type == RMI_BYTES) {
            uint32_t len = v[i].u.b.len;
            memcpy(buf + o, &len, 4);
            o += 4;
            if (len) memcpy(buf + o, v[i].u.b.data, len);
            o += len;
        }
    }
    return (int)o;
}

int rmi_wire_decode(const uint8_t *buf, uint32_t len, rmi_value_t *v, int max, int *n) {
    if (!buf || !v || len < RMI_WIRE_LIST_HDR) return RMI_ERR_PROTO;
    uint16_t count;
    memcpy(&count, buf, 2);
    if (count > max) return RMI_ERR_TOOBIG;
    unsigned int o = 2;
    for (int i = 0; i < count; i++) {
        if (o + 1 > len) return RMI_ERR_PROTO;
        uint8_t t = buf[o++];
        rmi_value_clear(&v[i]);
        v[i].type = t;
        if (t == RMI_BOOL) {
            if (o + 1 > len) return RMI_ERR_PROTO;
            v[i].u.i = buf[o++];
        } else if (t == RMI_INT) {
            if (o + 8 > len) return RMI_ERR_PROTO;
            memcpy(&v[i].u.i, buf + o, 8);
            o += 8;
        } else if (t == RMI_FLOAT) {
            if (o + 8 > len) return RMI_ERR_PROTO;
            memcpy(&v[i].u.f, buf + o, 8);
            o += 8;
        } else if (t == RMI_STR || t == RMI_BYTES) {
            if (o + 4 > len) return RMI_ERR_PROTO;
            uint32_t bl;
            memcpy(&bl, buf + o, 4);
            o += 4;
            if (bl > RMI_MAX_BYTES || bl > len - o) return RMI_ERR_PROTO;
            unsigned char *p = (unsigned char *)arena_alloc(bl + 1);
            if (!p) return RMI_ERR_NOMEM;
            if (bl) memcpy(p, buf + o, bl);
            p[bl] = '\0';
            o += bl;
            if (t == RMI_STR) v[i].u.s = (char *)p;
            else {
                v[i].u.b.data = p;
                v[i].u.b.len = bl;
            }
        }
    }
    if (n) *n = count;
    return RMI_OK;
}

/* ---------------------------------------------------------------- */
/* Doorbell                                                         */
/* ---------------------------------------------------------------- */

/* One exchange. out/out_len: payload to send; the reply payload lands
 * in io_buf (io_len bytes), the reply aux[] in io_aux. */
static int door(uint32_t op, rmi_space_t sp, const char *name, const char *path, const void *out, uint32_t out_len, uint32_t timeout_ms,
                const uint64_t aux_in[4]) {
    struct rmi_thread_state *state = rmi_thread_state_current();
    struct rmi_msg m;
    memset(&m, 0, sizeof(m));
    m.op = op;
    m.space = sp;
    strncpy_(m.name, name, sizeof(m.name));
    strncpy_(m.path, path, sizeof(m.path));
    if (aux_in) memcpy(m.aux, aux_in, sizeof(m.aux));
    m.timeout_ms = timeout_ms;
    if (out && out_len && out != state->io_buf) memcpy(state->io_buf, out, out_len > sizeof(state->io_buf) ? sizeof(state->io_buf) : out_len);
    m.buf = (uint64_t)(uintptr_t)state->io_buf;
    m.buf_len = out ? out_len : 0;
    m.buf_cap = sizeof(state->io_buf);
    int r = rmi_doorbell(&m);
    if (r != RMI_OK) return ret_code(r);
    memcpy(&state->io_msg, &m, sizeof(m));
    state->io_len = m.buf_len;
    memcpy(state->io_aux, m.aux, sizeof(state->io_aux));
    return ret_code(m.status);
}

/* ---------------------------------------------------------------- */
/* Spaces                                                           */
/* ---------------------------------------------------------------- */

rmi_space_t rmi_import(rmi_space_kind_t kind, const char *name_or_path) {
    struct rmi_thread_state *state = rmi_thread_state_current();
    uint64_t aux[4] = {(uint64_t)kind, 0, 0, 0};
    if (door(RMI_OP_IMPORT, 0, kind == RMI_FILE ? NULL : name_or_path, kind == RMI_FILE ? name_or_path : NULL, NULL, 0, 0, aux) != RMI_OK)
        return 0;
    return state->io_msg.space; /* the kernel hands the handle back in the struct */
}

int rmi_unload(rmi_space_t sp) {
    return door(RMI_OP_UNLOAD, sp, NULL, NULL, NULL, 0, 0, NULL);
}

int rmi_list(rmi_space_kind_t kind, rmi_space_t *out, int max) {
    struct rmi_thread_state *state = rmi_thread_state_current();
    uint64_t aux[4] = {(uint64_t)kind, 0, 0, 0};
    int r = door(RMI_OP_LIST, 0, NULL, NULL, NULL, 0, 0, aux);
    if (r != RMI_OK) return r;
    int n = (int)(state->io_len / sizeof(uint64_t));
    if (out) {
        if (n > max) n = max;
        memcpy(out, state->io_buf, (size_t)n * sizeof(uint64_t));
    }
    return n;
}

int rmi_info(rmi_space_t sp, struct rmi_space_info *info) {
    struct rmi_thread_state *state = rmi_thread_state_current();
    int r = door(RMI_OP_INFO_SPACE, sp, NULL, NULL, NULL, 0, 0, NULL);
    if (r != RMI_OK) return r;
    if (state->io_len < sizeof(*info)) return RMI_ERR_PROTO;
    if (info) memcpy(info, state->io_buf, sizeof(*info));
    return RMI_OK;
}

int rmi_symbols(rmi_space_t sp, struct rmi_sym_info *out, int max) {
    struct rmi_thread_state *state = rmi_thread_state_current();
    int r = door(RMI_OP_SYMBOLS, sp, NULL, NULL, NULL, 0, 0, NULL);
    if (r != RMI_OK) return r;
    int n = (int)(state->io_len / sizeof(*out));
    if (out && n > 0) {
        if (n > max) n = max;
        memcpy(out, state->io_buf, (size_t)n * sizeof(*out));
    }
    return n;
}

int rmi_lookup(rmi_space_t sp, const char *name, struct rmi_sym_info *out) {
    struct rmi_thread_state *state = rmi_thread_state_current();
    if (!name || !out) return RMI_ERR_INVAL;
    struct rmi_sym_info *syms = (struct rmi_sym_info *)state->io_buf;
    int n = rmi_symbols(sp, NULL, 0);
    if (n < 0) return n;
    for (int i = 0; i < n; i++)
        if (strcmp_(syms[i].name, name) == 0) {
            *out = syms[i];
            return RMI_OK;
        }
    return RMI_ERR_NOENT;
}

int rmi_load(rmi_space_t sp) {
    return door(RMI_OP_LOAD, sp, NULL, NULL, NULL, 0, 0, NULL);
}

rmi_space_t rmi_attach(const char *name) {
    struct rmi_thread_state *state = rmi_thread_state_current();
    if (!name) return 0;
    if (door(RMI_OP_ATTACH, 0, name, NULL, NULL, 0, 0, NULL) != RMI_OK) return 0;
    return state->io_msg.space;
}

int rmi_map(rmi_space_t sp, const char *name) {
    struct rmi_thread_state *state = rmi_thread_state_current();
    int r = door(RMI_OP_MAP, sp, name, NULL, NULL, 0, 0, NULL);
    if (r != RMI_OK) return r;
    return (int)(uint32_t)state->io_aux[0];
}

void *rmi_buffer_ptr(rmi_space_t sp, const char *name, uint32_t *size_out) {
    (void)sp;
    (void)name;
    if (size_out) *size_out = 0;
    return NULL; /* kernel addresses are not for ring 3: use rmi_map() */
}

uint64_t rmi_buffer_phys(rmi_space_t sp, const char *name, uint32_t index) {
    (void)sp;
    (void)name;
    (void)index;
    return 0;
}

/* ---------------------------------------------------------------- */
/* Variables                                                        */
/* ---------------------------------------------------------------- */

int rmi_get(rmi_space_t sp, const char *name, rmi_value_t *out) {
    struct rmi_thread_state *state = rmi_thread_state_current();
    if (!name || !out) return RMI_ERR_INVAL;
    rmi_value_clear(out);
    int r = door(RMI_OP_GET, sp, name, NULL, NULL, 0, 0, NULL);
    if (r != RMI_OK) return r;
    rmi_arena_reset();
    int n = 0;
    r = rmi_wire_decode(state->io_buf, state->io_len, out, 1, &n);
    if (r != RMI_OK) return r;
    return n == 1 ? RMI_OK : RMI_ERR_PROTO;
}

int rmi_set(rmi_space_t sp, const char *name, const rmi_value_t *v) {
    if (!name || !v) return RMI_ERR_INVAL;
    uint8_t buf[RMI_MSG_BUF_MAX];
    int n = rmi_wire_encode(buf, sizeof(buf), v, 1);
    if (n < 0) return n;
    return door(RMI_OP_SET, sp, name, NULL, buf, (uint32_t)n, 0, NULL);
}

int rmi_var(rmi_space_t sp, const char *name, rmi_type_t type, const rmi_value_t *init, int access) {
    rmi_value_t zero;
    rmi_value_clear(&zero);
    zero.type = (uint8_t)type;
    uint8_t buf[RMI_MSG_BUF_MAX];
    int n = rmi_wire_encode(buf, sizeof(buf), init ? init : &zero, 1);
    if (n < 0) return n;
    uint64_t aux[4] = {(uint64_t)type, (uint64_t)(int64_t)access, 0, 0};
    return door(RMI_OP_VAR, sp, name, NULL, buf, (uint32_t)n, 0, aux);
}

int rmi_buffer(rmi_space_t sp, const char *name, uint32_t size) {
    uint64_t aux[4] = {size, 0, 0, 0};
    return door(RMI_OP_BUFFER, sp, name, NULL, NULL, 0, 0, aux);
}

int rmi_access_get(rmi_space_t sp, const char *name) {
    struct rmi_thread_state *state = rmi_thread_state_current();
    uint64_t aux[4] = {(uint64_t)(int64_t)-1, 0, 0, 0};
    int r = door(RMI_OP_ACCESS, sp, name, NULL, NULL, 0, 0, aux);
    if (r != RMI_OK) return r;
    return (int)(uint32_t)state->io_aux[1];
}

int rmi_access_set(rmi_space_t sp, const char *name, int access) {
    uint64_t aux[4] = {(uint64_t)(int64_t)access, 0, 0, 0};
    return door(RMI_OP_ACCESS, sp, name, NULL, NULL, 0, 0, aux);
}

/* ---------------------------------------------------------------- */
/* Functions                                                        */
/* ---------------------------------------------------------------- */

struct rmi_export_rec {
    rmi_space_t sp;
    char name[RMI_NAME_MAX];
    rmi_fn_t fn;
    void *ctx;
};

static struct rmi_export_rec exports[64];
static unsigned int export_lock;

int rmi_call(rmi_space_t sp, const char *fn, const rmi_value_t *args, int nargs, rmi_value_t *ret, int nret_cap, int *nret) {
    struct rmi_thread_state *state = rmi_thread_state_current();
    if (!fn || nargs < 0 || nargs > RMI_MAX_ARGS) return RMI_ERR_INVAL;
    if (nret) *nret = 0;
    int n = rmi_wire_encode(state->io_buf, sizeof(state->io_buf), args, nargs);
    if (n < 0) return n;
    uint64_t aux[4] = {(uint64_t)(nret_cap > 0 ? nret_cap : 1), 0, 0, 0};
    int r = door(RMI_OP_CALL, sp, fn, NULL, state->io_buf, (uint32_t)n, 10000u, aux);
    if (r != RMI_OK) return r;
    if (ret && nret_cap > 0) {
        int cnt = 0;
        rmi_arena_reset();
        r = rmi_wire_decode(state->io_buf, state->io_len, ret, nret_cap, &cnt);
        if (r != RMI_OK) return r;
        if (nret) *nret = cnt;
    } else if (nret) {
        *nret = (int)state->io_aux[1];
    }
    return RMI_OK;
}

int rmi_export(rmi_space_t sp, const char *fn, rmi_fn_t impl, void *ctx, const char *sig) {
    if (!fn || !impl) return RMI_ERR_INVAL;
    rmi_runtime_lock(&export_lock);
    int slot = -1;
    for (int i = 0; i < 64; i++) {
        if (exports[i].fn && exports[i].sp == sp && strcmp_(exports[i].name, fn) == 0) {
            slot = i;
            break;
        }
        if (slot < 0 && !exports[i].fn) slot = i;
    }
    if (slot < 0) {
        rmi_runtime_unlock(&export_lock);
        return RMI_ERR_NOSPACE;
    }
    struct rmi_export_rec old = exports[slot];
    exports[slot].sp = sp;
    strncpy_(exports[slot].name, fn, sizeof(exports[slot].name));
    exports[slot].fn = impl;
    exports[slot].ctx = ctx;
    uint64_t aux[4] = {1, 0, 0, 0};
    int r = door(RMI_OP_EXPORT, sp, fn, sig, sig, sig ? (uint32_t)cstrlen(sig) + 1 : 0, 0, aux);
    if (r != RMI_OK) exports[slot] = old;
    rmi_runtime_unlock(&export_lock);
    return r;
}

int64_t rmi_call_async(rmi_space_t sp, const char *fn, const rmi_value_t *args, int nargs, rmi_event_fn_t done, void *ctx) {
    struct rmi_thread_state *state = rmi_thread_state_current();
    (void)done;
    (void)ctx; /* ring-3 completions are fetched with rmi_future_wait() */
    int n = rmi_wire_encode(state->io_buf, sizeof(state->io_buf), args, nargs);
    if (n < 0) return n;
    int r = door(RMI_OP_CALL_ASYNC, sp, fn, NULL, state->io_buf, (uint32_t)n, 0, NULL);
    if (r != RMI_OK) return r;
    return (int64_t)state->io_aux[0];
}

int rmi_future_wait_ret(int64_t future, uint32_t timeout_ms, rmi_value_t *ret, int nret_cap, int *nret) {
    struct rmi_thread_state *state = rmi_thread_state_current();
    if (nret) *nret = 0;
    uint64_t aux[4] = {(uint64_t)future, 0, 0, 0};
    int r = door(RMI_OP_FUTURE_WAIT, 0, NULL, NULL, NULL, 0, timeout_ms, aux);
    if (r != RMI_OK) return r;
    if (!ret || nret_cap <= 0) return RMI_OK;
    rmi_arena_reset();
    return rmi_wire_decode(state->io_buf, state->io_len, ret, nret_cap, nret);
}

int rmi_future_wait(int64_t future, uint32_t timeout_ms) {
    rmi_value_t ret[RMI_MAX_RET];
    int nret = 0;
    int r = rmi_future_wait_ret(future, timeout_ms, ret, RMI_MAX_RET, &nret);
    for (int i = 0; i < nret; i++) rmi_value_free(&ret[i]);
    return r;
}

int rmi_future_cancel(int64_t future) {
    uint64_t aux[4] = {(uint64_t)future, 0, 0, 0};
    return door(RMI_OP_FUTURE_CANCEL, 0, NULL, NULL, NULL, 0, 0, aux);
}

int rmi_serve(rmi_space_t sp, uint32_t timeout_ms) {
    struct rmi_thread_state *state = rmi_thread_state_current();
    int r = door(RMI_OP_RECV, sp, NULL, NULL, NULL, 0, timeout_ms, NULL);
    if (r == RMI_ERR_TIMEOUT) return 0;
    if (r != RMI_OK) return r;
    /* RECV filled name (the function), aux[0] = seq, aux[1] = argc and
     * left the encoded arguments in the payload */
    uint32_t seq = (uint32_t)state->io_aux[0];
    struct rmi_export_rec e = {0};
    rmi_runtime_lock(&export_lock);
    for (int i = 0; i < 64; i++)
        if (exports[i].fn && exports[i].sp == sp && strcmp_(exports[i].name, state->io_msg.name) == 0) {
            e = exports[i];
            break;
        }
    rmi_runtime_unlock(&export_lock);
    uint64_t aux[4] = {RMI_ERR_NOIMPL, seq, 0, 0};
    if (!e.fn) return door(RMI_OP_REPLY, sp, NULL, NULL, NULL, 0, 0, aux);
    rmi_arena_reset();
    rmi_value_t args[RMI_MAX_ARGS], ret[RMI_MAX_RET];
    memset(args, 0, sizeof(args));
    memset(ret, 0, sizeof(ret));
    int n = 0;
    if (rmi_wire_decode(state->io_buf, state->io_len, args, RMI_MAX_ARGS, &n) != RMI_OK) n = 0;
    uint8_t keep_buf[RMI_MSG_BUF_MAX];
    size_t used = 0;
    for (int i = 0; i < n; i++) {
        if (args[i].type != RMI_STR && args[i].type != RMI_BYTES) continue;
        uint32_t len = args[i].type == RMI_BYTES ? args[i].u.b.len : (uint32_t)cstrlen(args[i].u.s) + 1;
        if (used + len > sizeof(keep_buf)) break;
        memcpy(keep_buf + used, args[i].u.s, len);
        args[i].u.b.data = keep_buf + used;
        used += len;
    }
    int status = e.fn(e.ctx, args, n, ret, RMI_MAX_RET);
    for (int i = 0; i < n; i++) rmi_value_free(&args[i]);
    uint8_t reply_buf[RMI_MSG_BUF_MAX];
    uint32_t len = 0;
    if (status >= 0) {
        int enc = rmi_wire_encode(reply_buf, sizeof(reply_buf), ret, status);
        if (enc < 0) status = enc;
        else len = (uint32_t)enc;
    }
    aux[0] = (uint64_t)(int64_t)(status < 0 ? status : RMI_OK);
    int rr = door(RMI_OP_REPLY, sp, NULL, NULL, status < 0 ? NULL : reply_buf, len, 0, aux);
    return rr == RMI_OK ? 1 : rr;
}

int rmi_serve_forever(rmi_space_t sp) {
    for (;;) {
        int r = rmi_serve(sp, RMI_WAIT_FOREVER);
        if (r < 0) return r;
    }
}

/* ---------------------------------------------------------------- */
/* Events                                                           */
/* ---------------------------------------------------------------- */

struct rmi_sub_rec {
    rmi_space_t sp;
    char event[RMI_NAME_MAX];
    int id;
    rmi_event_fn_t fn;
    void *ctx;
};

static struct rmi_sub_rec subs[32];
static unsigned int sub_lock;

int rmi_subscribe(rmi_space_t sp, const char *event, rmi_event_fn_t cb, void *ctx) {
    struct rmi_thread_state *state = rmi_thread_state_current();
    if (!event || !cb) return RMI_ERR_INVAL;
    rmi_runtime_lock(&sub_lock);
    int slot = -1;
    for (int i = 0; i < 32; i++)
        if (!subs[i].fn) {
            slot = i;
            break;
        }
    if (slot < 0) {
        rmi_runtime_unlock(&sub_lock);
        return RMI_ERR_NOSPACE;
    }
    int r = door(RMI_OP_SUBSCRIBE, sp, event, NULL, NULL, 0, 0, NULL);
    if (r != RMI_OK) {
        rmi_runtime_unlock(&sub_lock);
        return r;
    }
    subs[slot].sp = sp;
    strncpy_(subs[slot].event, event, sizeof(subs[slot].event));
    subs[slot].id = (int)(uint32_t)state->io_aux[0];
    subs[slot].fn = cb;
    subs[slot].ctx = ctx;
    int id = subs[slot].id;
    rmi_runtime_unlock(&sub_lock);
    return id;
}

int rmi_unsubscribe(rmi_space_t sp, const char *event, int sub_id) {
    int r = sub_id > 0 ? RMI_ERR_NOENT : RMI_OK;
    rmi_runtime_lock(&sub_lock);
    for (int i = 0; i < 32; i++) {
        if (!subs[i].fn || subs[i].sp != sp) continue;
        if (sub_id > 0 && subs[i].id != sub_id) continue;
        if (event && *event && strcmp_(subs[i].event, event) != 0) continue;
        uint64_t aux[4] = {(uint64_t)(uint32_t)subs[i].id, 0, 0, 0};
        if (door(RMI_OP_UNSUBSCRIBE, sp, event, NULL, NULL, 0, 0, aux) != RMI_OK) r = RMI_ERR_NOENT;
        else r = RMI_OK;
        if (r == RMI_OK) subs[i].fn = NULL;
        if (sub_id > 0) break;
    }
    rmi_runtime_unlock(&sub_lock);
    return r;
}

int rmi_publish(rmi_space_t sp, const char *event, const rmi_value_t *args, int nargs) {
    if (!event || nargs < 0 || nargs > RMI_MAX_ARGS) return RMI_ERR_INVAL;
    uint8_t buf[RMI_MSG_BUF_MAX];
    int n = rmi_wire_encode(buf, sizeof(buf), args, nargs);
    if (n < 0) return n;
    return door(RMI_OP_PUBLISH, sp, event, NULL, buf, (uint32_t)n, 0, NULL);
}

int rmi_poll(uint32_t timeout_ms) {
    struct rmi_thread_state *state = rmi_thread_state_current();
    int r = door(RMI_OP_POLL_EVENT, 0, NULL, NULL, NULL, 0, timeout_ms, NULL);
    if (r == RMI_ERR_TIMEOUT) return 0;
    if (r != RMI_OK) return r;
    /* POLL_EVENT filled name (the event), aux[0] = subscription id,
     * aux[1] = argc; the arguments are in the payload */
    struct rmi_sub_rec sub = {0};
    rmi_runtime_lock(&sub_lock);
    for (int i = 0; i < 32; i++) {
        if (!subs[i].fn || subs[i].id != (int)(uint32_t)state->io_aux[0]) continue;
        sub = subs[i];
        break;
    }
    rmi_runtime_unlock(&sub_lock);
    if (sub.fn) {
        rmi_arena_reset();
        rmi_value_t args[RMI_MAX_ARGS];
        int n = 0;
        r = rmi_wire_decode(state->io_buf, state->io_len, args, RMI_MAX_ARGS, &n);
        if (r != RMI_OK) return ret_code(r);
        sub.fn(sub.ctx, args, n);
    }
    return 1;
}

/* ---------------------------------------------------------------- */
/* Self-description                                                 */
/* ---------------------------------------------------------------- */

int rmi_describe(rmi_space_t sp, char *buf, size_t cap) {
    struct rmi_thread_state *state = rmi_thread_state_current();
    int r = door(RMI_OP_DESCRIBE, sp, NULL, NULL, NULL, 0, 0, NULL);
    if (r != RMI_OK) return r;
    int n = (int)state->io_len;
    if (n > 0 && state->io_buf[n - 1] == '\0') n--;
    if (n < 0 || (size_t)n + 1 > cap) return RMI_ERR_TOOBIG;
    memcpy(buf, state->io_buf, (size_t)n);
    buf[n] = '\0';
    return n;
}

rmi_space_t rmi_parse(const char *name, const char *text, const char *base_dir) {
    struct rmi_thread_state *state = rmi_thread_state_current();
    if (!text) return 0;
    uint32_t len = (uint32_t)cstrlen(text) + 1;
    if (door(RMI_OP_PARSE, 0, name, base_dir, text, len, 0, NULL) != RMI_OK) return 0;
    return state->io_msg.space;
}

const char *rmi_check(const char *text) {
    struct rmi_thread_state *state = rmi_thread_state_current();
    if (!text) return "no text";
    uint32_t len = (uint32_t)cstrlen(text) + 1;
    if (door(RMI_OP_CHECK, 0, NULL, NULL, text, len, 0, NULL) != RMI_OK) return "doorbell failed";
    return state->io_len > 1 && state->io_buf[0] ? (const char *)state->io_buf : NULL;
}
