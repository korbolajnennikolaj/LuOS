// SPDX-License-Identifier: MIT
// Copyright (c) 2026 korbolajnennikolaj

#include "rmi.h"
#include "rmi_proto.h"
#include "components/Memory/heap.h"

#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int hex_val(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static const char *trim(const char *s) {
    while (*s == ' ' || *s == '\t') s++;
    return s;
}

static bool number_ends(const char *s, const char *end) {
    (void)s;
    while (*end == ' ' || *end == '\t') end++;
    return *end == '\0';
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

void rmi_value_clear(rmi_value_t *v) {
    if (v) memset(v, 0, sizeof(*v));
}

int rmi_value_dup(const rmi_value_t *src, rmi_value_t *dst) {
    if (!src || !dst) return RMI_ERR_INVAL;
    rmi_value_t tmp = *src;
    if (src->type == RMI_STR && src->u.s) {
        size_t n = src->u.b.len ? src->u.b.len : strnlen(src->u.s, RMI_MAX_BYTES);
        char *p = kmalloc(n + 1);
        if (!p) return RMI_ERR_NOMEM;
        memcpy(p, src->u.s, n);
        p[n] = '\0';
        tmp.u.s = p;
        tmp.u.b.len = (uint32_t)n;
    } else if (src->type == RMI_BYTES && src->u.b.len) {
        uint8_t *p = kmalloc(src->u.b.len);
        if (!p) return RMI_ERR_NOMEM;
        memcpy(p, src->u.b.data, src->u.b.len);
        tmp.u.b.data = p;
    } else if (src->type == RMI_BYTES) {
        tmp.u.b.data = NULL;
    }
    *dst = tmp;
    return RMI_OK;
}

void rmi_value_free(rmi_value_t *v) {
    if (!v) return;
    if (v->type == RMI_STR && v->u.s) kfree((void *)v->u.s);
    if (v->type == RMI_BYTES && v->u.b.data) kfree((void *)v->u.b.data);
    memset(v, 0, sizeof(*v));
}

int rmi_value_set_str(rmi_value_t *v, const char *s) {
    if (!v) return RMI_ERR_INVAL;
    rmi_value_free(v);
    size_t n = s ? strnlen(s, RMI_MAX_BYTES + 1) : 0;
    if (n > RMI_MAX_BYTES) return RMI_ERR_TOOBIG;
    char *p = kmalloc(n + 1);
    if (!p) return RMI_ERR_NOMEM;
    if (n) memcpy(p, s, n);
    p[n] = '\0';
    v->type = RMI_STR;
    v->u.s = p;
    v->u.b.len = (uint32_t)n;
    return RMI_OK;
}

int rmi_value_set_bytes(rmi_value_t *v, const void *data, uint32_t len) {
    if (!v) return RMI_ERR_INVAL;
    rmi_value_free(v);
    uint8_t *p = len ? kmalloc(len) : NULL;
    if (len && !p) return RMI_ERR_NOMEM;
    if (len) memcpy(p, data, len);
    v->type = RMI_BYTES;
    v->u.b.data = p;
    v->u.b.len = len;
    return RMI_OK;
}

int rmi_value_type_from_name(const char *name) {
    if (!name) return RMI_NIL;
    static const char *const names[] = { "nil", "bool", "int", "float", "str", "bytes" };
    for (int i = 0; i < 6; i++)
        if (strcmp(names[i], name) == 0) return i;
    if (strcmp(name, "int64") == 0 || strcmp(name, "i64") == 0 || strcmp(name, "long") == 0) return RMI_INT;
    if (strcmp(name, "string") == 0) return RMI_STR;
    if (strcmp(name, "double") == 0 || strcmp(name, "f64") == 0) return RMI_FLOAT;
    if (strcmp(name, "boolean") == 0) return RMI_BOOL;
    if (strcmp(name, "buffer") == 0 || strcmp(name, "bytearray") == 0) return RMI_BYTES;
    return -1;
}

const char *rmi_type_name(int type) {
    switch (type) {
        case RMI_NIL: return "nil";
        case RMI_BOOL: return "bool";
        case RMI_INT: return "int";
        case RMI_FLOAT: return "float";
        case RMI_STR: return "str";
        case RMI_BYTES: return "bytes";
        default: return "?";
    }
}

int rmi_value_parse(const char *text, rmi_type_t type, rmi_value_t *out) {
    if (!out) return RMI_ERR_INVAL;
    memset(out, 0, sizeof(*out));
    out->type = (uint8_t)type;
    if (type == RMI_NIL) return RMI_OK;
    const char *s = text ? trim(text) : "";
    if (type == RMI_BOOL) {
        if (!*s || strcmp(s, "false") == 0 || strcmp(s, "0") == 0 || strcmp(s, "off") == 0 || strcmp(s, "no") == 0) {
            out->u.i = 0;
            return RMI_OK;
        }
        if (strcmp(s, "true") == 0 || strcmp(s, "1") == 0 || strcmp(s, "on") == 0 || strcmp(s, "yes") == 0) {
            out->u.i = 1;
            return RMI_OK;
        }
        return RMI_ERR_INVAL;
    }
    if (type == RMI_INT) {
        char *end;
        errno = 0;
        long long v = strtoll(s, &end, 0);
        if (end == s || !number_ends(s, end)) return RMI_ERR_INVAL;
        if (errno == ERANGE) return RMI_ERR_TOOBIG;
        out->u.i = (int64_t)v;
        return RMI_OK;
    }
    if (type == RMI_FLOAT) {
        char *end;
        errno = 0;
        double v = strtod(s, &end);
        if (end == s || !number_ends(s, end)) return RMI_ERR_INVAL;
        if (errno == ERANGE) return RMI_ERR_TOOBIG;
        out->u.f = v;
        return RMI_OK;
    }
    if (type == RMI_BYTES && strncmp(s, "hex:", 4) == 0) {
        size_t hn = strlen(s + 4);
        if (hn % 2) return RMI_ERR_INVAL;
        uint32_t len = (uint32_t)(hn / 2);
        uint8_t *data = len ? kmalloc(len) : NULL;
        if (len && !data) return RMI_ERR_NOMEM;
        for (uint32_t i = 0; i < len; i++) {
            int hi = hex_val(s[4 + 2 * i]), lo = hex_val(s[5 + 2 * i]);
            if (hi < 0 || lo < 0) {
                kfree(data);
                return RMI_ERR_INVAL;
            }
            data[i] = (uint8_t)((hi << 4) | lo);
        }
        out->u.b.data = data;
        out->u.b.len = len;
        return RMI_OK;
    }
    size_t n = strlen(s);
    const char *body = s;
    int quoted = 0;
    if (n >= 2 && s[0] == '"' && s[n - 1] == '"') {
        body = s + 1;
        n -= 2;
        quoted = 1;
    }
    size_t cap = n + 1 + (type == RMI_STR ? 1 : 0);
    char *buf = kmalloc(cap);
    if (!buf) return RMI_ERR_NOMEM;
    int len;
    if (quoted) {
        len = unescape(body, n, buf, cap - 1);
        if (len < 0) {
            kfree(buf);
            return RMI_ERR_INVAL;
        }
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
        if (len) {
            out->u.b.data = (const uint8_t *)buf;
        } else {
            kfree(buf);
            out->u.b.data = NULL;
        }
    }
    return RMI_OK;
}

int rmi_value_parse_text(const char *s, size_t n, rmi_type_t type, rmi_value_t *out) {
    if (!out || (!s && n) || (type != RMI_STR && type != RMI_BYTES)) return RMI_ERR_INVAL;
    memset(out, 0, sizeof(*out));
    out->type = (uint8_t)type;
    char *buf = kmalloc(n + 1);
    if (!buf) return RMI_ERR_NOMEM;
    if (n) memcpy(buf, s, n);
    buf[n] = '\0';
    if (type == RMI_STR) {
        out->u.s = buf;
        out->u.b.len = (uint32_t)n;
    } else {
        out->u.b.len = (uint32_t)n;
        if (n) out->u.b.data = (const uint8_t *)buf;
        else kfree(buf);
    }
    return RMI_OK;
}

static int format_value(const rmi_value_t *v, char *buf, size_t cap) {
    if (!buf || cap == 0) return RMI_ERR_INVAL;
    buf[0] = '\0';
    if (!v) return snprintf(buf, cap, "nil");
    switch (v->type) {
        case RMI_NIL: return snprintf(buf, cap, "nil");
        case RMI_BOOL: return snprintf(buf, cap, v->u.i ? "true" : "false");
        case RMI_INT: return snprintf(buf, cap, "%lld", (long long)v->u.i);
        case RMI_FLOAT: return snprintf(buf, cap, "%g", v->u.f);
        case RMI_STR: {
            size_t o = 0;
            if (o + 1 < cap) buf[o++] = '"';
            for (const char *p = v->u.s; p && *p && o + 4 < cap; p++) {
                unsigned char c = (unsigned char)*p;
                if (c == '\n') { buf[o++] = '\\'; buf[o++] = 'n'; }
                else if (c == '\t') { buf[o++] = '\\'; buf[o++] = 't'; }
                else if (c == '\\') { buf[o++] = '\\'; buf[o++] = '\\'; }
                else if (c == '"') { buf[o++] = '\\'; buf[o++] = '"'; }
                else if (c < 32 || c == 127) { o += (size_t)snprintf(buf + o, cap - o, "\\x%02x", c); }
                else buf[o++] = (char)c;
            }
            if (o + 1 < cap) buf[o++] = '"';
            buf[o] = '\0';
            return (int)o;
        }
        case RMI_BYTES: {
            size_t o = (size_t)snprintf(buf, cap, "bytes(%u, ", v->u.b.len);
            uint32_t show = v->u.b.len < 32 ? v->u.b.len : 32;
            for (uint32_t i = 0; i < show && o + 3 < cap; i++) o += (size_t)snprintf(buf + o, cap - o, "%02x", v->u.b.data[i]);
            if (show < v->u.b.len && o + 4 < cap) { strcpy(buf + o, "..."); o += 3; }
            if (o + 2 < cap) { buf[o++] = ')'; buf[o] = '\0'; }
            return (int)o;
        }
        default: return snprintf(buf, cap, "?");
    }
}

int rmi_value_format(const rmi_value_t *v, char *buf, size_t cap) {
    int n = format_value(v, buf, cap);
    return n < 0 ? n : RMI_OK;
}

const char *rmi_strerror(int err) {
    switch (err) {
        case RMI_OK: return "ok";
        case RMI_ERR_INVAL: return "invalid argument";
        case RMI_ERR_NOMEM: return "out of memory";
        case RMI_ERR_NOENT: return "no such space or symbol";
        case RMI_ERR_EXIST: return "already exists";
        case RMI_ERR_ACCESS: return "access denied";
        case RMI_ERR_NOIMPL: return "no implementation bound";
        case RMI_ERR_BUSY: return "runtime busy";
        case RMI_ERR_IO: return "i/o error";
        case RMI_ERR_TOOBIG: return "too large";
        case RMI_ERR_TIMEOUT: return "timed out";
        case RMI_ERR_CALLBACK: return "callback failed";
        case RMI_ERR_NOTLOADED: return "servant could not be loaded";
        case RMI_ERR_PROTO: return "protocol error";
        case RMI_ERR_NOSPACE: return "registry full";
        case RMI_ERR_PERM: return "not permitted";
        case RMI_ERR_INTR: return "interrupted";
        case RMI_ERR_NOSYS: return "not supported here";
        case RMI_ERR_AGAIN: return "stream would block";
        case RMI_ERR_CLOSED: return "stream peer closed";
        case RMI_ERR_LOOP: return "@import cycle (or nested too deep)";
        default: return "unknown error";
    }
}

const char *rmi_version(void) {
    return RMI_VERSION_STRING;
}

static int value_size(const rmi_value_t *v) {
    switch (v->type) {
        case RMI_NIL: return 1;
        case RMI_BOOL: return 2;
        case RMI_INT: return 9;
        case RMI_FLOAT: return 9;
        case RMI_STR: {
            uint32_t n = v->u.b.len ? v->u.b.len : (uint32_t)strnlen(v->u.s, RMI_MAX_BYTES);
            return 5 + (int)n;
        }
        case RMI_BYTES: return 5 + (int)v->u.b.len;
        default: return RMI_ERR_PROTO;
    }
}

int rmi_wire_size(const rmi_value_t *v, int n) {
    int total = (int)RMI_WIRE_LIST_HDR;
    for (int i = 0; i < n; i++) {
        int s = value_size(&v[i]);
        if (s < 0) return s;
        total += s;
    }
    return total;
}

static uint8_t *put_value(uint8_t *p, const rmi_value_t *v) {
    *p++ = v->type;
    switch (v->type) {
        case RMI_BOOL: *p++ = (uint8_t)(v->u.i ? 1 : 0); break;
        case RMI_INT: memcpy(p, &v->u.i, 8); p += 8; break;
        case RMI_FLOAT: memcpy(p, &v->u.f, 8); p += 8; break;
        case RMI_STR: {
            uint32_t n = v->u.b.len ? v->u.b.len : (uint32_t)strnlen(v->u.s, RMI_MAX_BYTES);
            memcpy(p, &n, 4);
            p += 4;
            memcpy(p, v->u.s, n);
            p += n;
            break;
        }
        case RMI_BYTES: {
            memcpy(p, &v->u.b.len, 4);
            p += 4;
            if (v->u.b.len) {
                memcpy(p, v->u.b.data, v->u.b.len);
                p += v->u.b.len;
            }
            break;
        }
        default: break;
    }
    return p;
}

int rmi_wire_encode(uint8_t *buf, uint32_t cap, const rmi_value_t *v, int n) {
    if (!v && n > 0) return RMI_ERR_INVAL;
    if (n < 0 || n > RMI_MAX_ARGS * 2) return RMI_ERR_INVAL;
    int need = rmi_wire_size(v, n);
    if (need < 0) return need;
    if ((uint32_t)need > cap) return RMI_ERR_TOOBIG;
    uint16_t count = (uint16_t)n;
    memcpy(buf, &count, 2);
    uint8_t *p = buf + 2;
    for (int i = 0; i < n; i++) p = put_value(p, &v[i]);
    return (int)(p - buf);
}

static const uint8_t *get_value(const uint8_t *p, const uint8_t *end, rmi_value_t *out, int *err) {
    if (p + 1 > end) { *err = RMI_ERR_PROTO; return NULL; }
    memset(out, 0, sizeof(*out));
    out->type = *p++;
    switch (out->type) {
        case RMI_NIL: return p;
        case RMI_BOOL:
            if (p + 1 > end) break;
            out->u.i = *p++;
            return p;
        case RMI_INT:
            if (p + 8 > end) break;
            memcpy(&out->u.i, p, 8);
            return p + 8;
        case RMI_FLOAT:
            if (p + 8 > end) break;
            memcpy(&out->u.f, p, 8);
            return p + 8;
        case RMI_STR:
        case RMI_BYTES: {
            if (p + 4 > end) break;
            uint32_t n;
            memcpy(&n, p, 4);
            p += 4;
            if (n > RMI_MAX_BYTES || p + n > end) break;
            if (n || out->type == RMI_STR) {
                uint8_t *copy = kmalloc((size_t)n + (out->type == RMI_STR ? 1u : 0u));
                if (!copy) {
                    *err = RMI_ERR_NOMEM;
                    return NULL;
                }
                memcpy(copy, p, n);
                if (out->type == RMI_STR) copy[n] = '\0';
                if (out->type == RMI_STR) {
                    out->u.s = (const char *)copy;
                    out->u.b.len = n;
                } else {
                    out->u.b.data = copy;
                    out->u.b.len = n;
                }
            } else {
                out->u.b.data = NULL;
                out->u.b.len = 0;
            }
            return p + n;
        }
        default: break;
    }
    *err = RMI_ERR_PROTO;
    return NULL;
}

int rmi_wire_decode(const uint8_t *buf, uint32_t len, rmi_value_t *v, int max, int *n) {
    if (!buf || !v) return RMI_ERR_INVAL;
    if (len < 2) return RMI_ERR_PROTO;
    uint16_t count;
    memcpy(&count, buf, 2);
    if (count > max) return RMI_ERR_TOOBIG;
    const uint8_t *p = buf + 2, *end = buf + len;
    int err = RMI_OK;
    memset(v, 0, sizeof(*v) * (size_t)(count ? count : 1));
    for (int i = 0; i < count; i++) {
        p = get_value(p, end, &v[i], &err);
        if (!p) {
            for (int j = 0; j <= i; j++) rmi_value_free(&v[j]);
            return err;
        }
    }
    if (n) *n = count;
    return RMI_OK;
}
