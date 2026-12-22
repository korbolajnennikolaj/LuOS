// SPDX-License-Identifier: MIT
// Copyright (c) 2026 korbolajnennikolaj

// luos_rmi.c — the Lua root library `rmi`, ring-3 edition.
//
// Lua is one of the languages that "speak RMI" natively: the global
// table `rmi` is the same root library every language gets (import,
// call, export, subscribe...).  The interpreter itself runs in ring 3
// (userspace/script): every call below is one doorbell into the kernel,
// and a callback the script exports is served by the RECV loop of this
// process (serve.c).
//
// Values cross as nil / boolean / integer / float / string / bytes
// (`rmi.bytes`, with the data kept alive by a uservalue). Strings are
// text; binary data must be wrapped in rmi.bytes(). A shared buffer
// variable is a `rmi.buffer` object with read()/write(): the buffer is
// mapped into this process with rmi_map() and read/written through the
// returned file descriptor.
//
// Events and async completions are queued by the kernel and delivered by
// the serve loop between two requests, or by rmi.poll() from a script.
//
// On top of the generic calls every kernel space has a typed module
// with the functions and variables of that space, named like the Rust
// and C libraries: rmi.process.spawn(path, args), rmi.fs.read_file(path),
// rmi.time.sleep(ms), rmi.keyboard.pressed(sc), rmi.gpu.devices() ...
// (see include/rmi_script_wraps.h). Variables are zero-argument
// functions (rmi.mouse.x()); a function without a result returns true.

#include "lauxlib.h"
#include "lua.h"
#include "lualib.h"

#include "lua/luos_rmi.h"
#include "rmi_script_wraps.h"
#include "script.h"
#include "rmi_sys.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define SPACE_MT "rmi.space"
#define BYTES_MT "rmi.bytes"
#define BUFFER_MT "rmi.buffer"

typedef struct {
    rmi_space_t h;
} space_ud_t;

typedef struct {
    const uint8_t *data;
    uint32_t len;
} bytes_ud_t;

typedef struct {
    rmi_space_t h;
    char name[RMI_NAME_MAX];
    uint32_t size;
    int fd;
} buffer_ud_t;

/* ---------------------------------------------------------------- */
/* Interpreter glue                                                 */
/* ---------------------------------------------------------------- */

static const char *lang_name(int lang) {
    switch (lang) {
    case RMI_LANG_C: return "c";
    case RMI_LANG_RUST: return "rust";
    case RMI_LANG_LUA: return "lua";
    case RMI_LANG_PYTHON: return "micropython";
    case RMI_LANG_CPP: return "cpp";
    default: return "none";
    }
}

/* Deliver the events and completions the kernel queued for this process. */
static void pump(lua_State *L) {
    (void)L;
    script_pump();
}

/* ---------------------------------------------------------------- */
/* Values                                                           */
/* ---------------------------------------------------------------- */

static void push_value(lua_State *L, const rmi_value_t *v) {
    if (!v) {
        lua_pushnil(L);
        return;
    }
    switch (v->type) {
    case RMI_BOOL:
        lua_pushboolean(L, v->u.i != 0);
        break;
    case RMI_INT:
        lua_pushinteger(L, (lua_Integer)v->u.i);
        break;
    case RMI_FLOAT:
        lua_pushnumber(L, (lua_Number)v->u.f);
        break;
    case RMI_STR:
        lua_pushstring(L, v->u.s ? v->u.s : "");
        break;
    case RMI_BYTES: {
        bytes_ud_t *ud = (bytes_ud_t *)lua_newuserdatauv(L, sizeof(*ud), 1);
        const char *data = v->u.b.data ? (const char *)v->u.b.data : "";
        lua_pushlstring(L, data, v->u.b.len);
        const char *kept = lua_tolstring(L, -1, NULL);
        lua_setiuservalue(L, -2, 1);
        ud->data = (const uint8_t *)kept;
        ud->len = v->u.b.len;
        luaL_setmetatable(L, BYTES_MT);
        break;
    }
    default:
        lua_pushnil(L);
    }
}

/* Borrows string / bytes data from the stack: the caller must keep the
 * stack untouched while the value is in use. */
static int to_value(lua_State *L, int idx, rmi_value_t *v) {
    memset(v, 0, sizeof(*v));
    switch (lua_type(L, idx)) {
    case LUA_TNIL:
    case LUA_TNONE:
        v->type = RMI_NIL;
        return RMI_OK;
    case LUA_TBOOLEAN:
        v->type = RMI_BOOL;
        v->u.i = lua_toboolean(L, idx) ? 1 : 0;
        return RMI_OK;
    case LUA_TNUMBER:
        if (lua_isinteger(L, idx)) {
            v->type = RMI_INT;
            v->u.i = (int64_t)lua_tointeger(L, idx);
        } else {
            v->type = RMI_FLOAT;
            v->u.f = (double)lua_tonumber(L, idx);
        }
        return RMI_OK;
    case LUA_TSTRING: {
        size_t n = 0;
        const char *s = lua_tolstring(L, idx, &n);
        if (n > RMI_MAX_BYTES) return RMI_ERR_TOOBIG;
        v->type = RMI_STR;
        v->u.s = s ? s : "";
        return RMI_OK;
    }
    case LUA_TUSERDATA: {
        bytes_ud_t *ud = (bytes_ud_t *)luaL_testudata(L, idx, BYTES_MT);
        if (!ud) return RMI_ERR_INVAL;
        v->type = RMI_BYTES;
        v->u.b.data = ud->data;
        v->u.b.len = ud->len;
        return RMI_OK;
    }
    default:
        return RMI_ERR_INVAL;
    }
}

/* Return values of a callback must be owned by RMI. */
static int to_owned_value(lua_State *L, int idx, rmi_value_t *v) {
    int r = to_value(L, idx, v);
    if (r != RMI_OK) return r;
    if (v->type == RMI_STR) {
        /* the pointer is borrowed from Lua: rmi_value_set_str() releases what
         * the value holds, so the copy starts from an empty value */
        const char *s = v->u.s;
        memset(v, 0, sizeof(*v));
        return rmi_value_set_str(v, s);
    }
    if (v->type == RMI_BYTES) {
        const uint8_t *data = v->u.b.data;
        uint32_t len = v->u.b.len;
        memset(v, 0, sizeof(*v));
        return rmi_value_set_bytes(v, data, len);
    }
    return RMI_OK;
}

static int fail(lua_State *L, int err) {
    lua_pushnil(L);
    lua_pushfstring(L, "%s (%d)", rmi_strerror(err), err);
    return 2;
}

/* ---------------------------------------------------------------- */
/* Spaces                                                           */
/* ---------------------------------------------------------------- */

static void push_space(lua_State *L, rmi_space_t h) {
    space_ud_t *ud = (space_ud_t *)lua_newuserdatauv(L, sizeof(*ud), 0);
    ud->h = h;
    luaL_setmetatable(L, SPACE_MT);
}

static rmi_space_t check_space(lua_State *L, int idx) {
    space_ud_t *ud = (space_ud_t *)luaL_checkudata(L, idx, SPACE_MT);
    return ud->h;
}

static const char *kind_name(int kind) {
    switch (kind) {
    case RMI_NAMED:
        return "named";
    case RMI_GLOBAL:
        return "global";
    case RMI_FILE:
        return "file";
    default:
        return "?";
    }
}

static int kind_arg(lua_State *L, int idx) {
    if (lua_isinteger(L, idx)) {
        int k = (int)lua_tointeger(L, idx);
        if (k == RMI_NAMED || k == RMI_GLOBAL || k == RMI_FILE) return k;
        return luaL_argerror(L, idx, "expected rmi.NAMED, rmi.GLOBAL or rmi.FILE");
    }
    const char *s = luaL_checkstring(L, idx);
    for (int k = RMI_NAMED; k <= RMI_FILE; k++)
        if (strcmp(s, kind_name(k)) == 0) return k;
    return luaL_argerror(L, idx, "expected 'named', 'global' or 'file'");
}

static int type_arg(lua_State *L, int idx) {
    static const char *names[] = {"nil", "bool", "int", "float", "str", "bytes"};
    if (lua_isinteger(L, idx)) {
        int t = (int)lua_tointeger(L, idx);
        if (t >= RMI_NIL && t <= RMI_BYTES) return t;
        return luaL_argerror(L, idx, "unknown rmi type");
    }
    const char *s = luaL_checkstring(L, idx);
    for (int t = RMI_NIL; t <= RMI_BYTES; t++)
        if (strcmp(s, names[t]) == 0) return t;
    return luaL_argerror(L, idx, "expected nil, bool, int, float, str or bytes");
}

/* -1 = "the space's default" */
static int access_arg(lua_State *L, int idx) {
    if (lua_isnoneornil(L, idx)) return -1;
    if (lua_isinteger(L, idx)) return (int)lua_tointeger(L, idx);
    const char *s = luaL_checkstring(L, idx);
    if (strcmp(s, "private") == 0) return RMI_ACCESS_PRIVATE;
    if (strcmp(s, "public_read") == 0) return RMI_ACCESS_PUBLIC_READ;
    if (strcmp(s, "public_write") == 0) return RMI_ACCESS_PUBLIC_WRITE;
    if (strcmp(s, "public_rw") == 0 || strcmp(s, "public") == 0) return RMI_ACCESS_PUBLIC_RW;
    return luaL_argerror(L, idx, "expected private, public_read, public_write or public_rw");
}

static void push_access_name(lua_State *L, int bits) {
    switch (bits) {
    case RMI_ACCESS_PRIVATE:
        lua_pushstring(L, "private");
        break;
    case RMI_ACCESS_PUBLIC_READ:
        lua_pushstring(L, "public_read");
        break;
    case RMI_ACCESS_PUBLIC_WRITE:
        lua_pushstring(L, "public_write");
        break;
    case RMI_ACCESS_PUBLIC_RW:
        lua_pushstring(L, "public_rw");
        break;
    default:
        lua_pushfstring(L, "%d", (int)bits);
    }
}

static int space_default_access(rmi_space_t h) {
    struct rmi_space_info info;
    if (rmi_info(h, &info) != RMI_OK) return RMI_ACCESS_PRIVATE;
    return info.default_access;
}

static const char *sym_kind_name(int kind) {
    switch (kind) {
    case RMI_SYM_FUNC:
        return "func";
    case RMI_SYM_VAR:
        return "var";
    case RMI_SYM_EVENT:
        return "event";
    default:
        return "?";
    }
}

static const char *host_name(int host) {
    switch (host) {
    case RMI_HOST_KERNEL:
        return "kernel";
    case RMI_HOST_SCRIPT:
        return "script";
    case RMI_HOST_BINARY:
        return "binary";
    default:
        return "none";
    }
}

static void push_sym(lua_State *L, const struct rmi_sym_info *s) {
    lua_createtable(L, 0, 11);
    lua_pushstring(L, s->name);
    lua_setfield(L, -2, "name");
    lua_pushstring(L, s->sig);
    lua_setfield(L, -2, "sig");
    lua_pushstring(L, sym_kind_name(s->kind));
    lua_setfield(L, -2, "kind");
    lua_pushinteger(L, s->kind);
    lua_setfield(L, -2, "kind_id");
    lua_pushstring(L, rmi_type_name(s->type));
    lua_setfield(L, -2, "type");
    push_access_name(L, s->access);
    lua_setfield(L, -2, "access");
    lua_pushinteger(L, s->access);
    lua_setfield(L, -2, "access_bits");
    lua_pushstring(L, host_name(s->host));
    lua_setfield(L, -2, "host");
    lua_pushinteger(L, s->flags);
    lua_setfield(L, -2, "flags");
    lua_pushinteger(L, s->subscribers);
    lua_setfield(L, -2, "subscribers");
}

/* Size of a shared buffer variable: the buffer is mapped into this
 * process and the size of the mapping is the size of the buffer. */
static int shared_size(rmi_space_t h, const char *name, uint32_t *size, int *fd_out) {
    struct rmi_sym_info s;
    int r = rmi_lookup(h, name, &s);
    if (r != RMI_OK) return r;
    if (!(s.flags & RMI_SYM_SHARED)) return RMI_ERR_INVAL;
    int fd = rmi_map(h, name);
    if (fd < 0) return fd;
    long end = lseek(fd, 0, SEEK_END);
    if (end < 0) {
        close(fd);
        return RMI_ERR_IO;
    }
    *size = (uint32_t)end;
    if (fd_out) *fd_out = fd;
    else close(fd);
    return RMI_OK;
}

/* Reads or writes a shared buffer in place through the mapped file. */
static int shm_rw(int fd, void *buf, uint32_t n, uint64_t off, int wr) {
    if (lseek(fd, (long)off, SEEK_SET) < 0) return RMI_ERR_IO;
    long r = wr ? write(fd, buf, n) : read(fd, buf, n);
    return r < 0 ? RMI_ERR_IO : (int)r;
}

static void free_values(rmi_value_t *v, int n) {
    for (int i = 0; i < n; i++) rmi_value_free(&v[i]);
}

/* ---------------------------------------------------------------- */
/* Library: spaces                                                  */
/* ---------------------------------------------------------------- */

static int l_version(lua_State *L) {
    lua_pushstring(L, rmi_version());
    return 1;
}

static int l_import(lua_State *L) {
    pump(L);
    int kind = kind_arg(L, 1);
    const char *name = luaL_checkstring(L, 2);
    rmi_space_t h = rmi_import((rmi_space_kind_t)kind, name);
    if (!h) return fail(L, rmi_errno());
    push_space(L, h);
    return 1;
}

static int l_list(lua_State *L) {
    pump(L);
    int kind = lua_isnoneornil(L, 1) ? 0 : kind_arg(L, 1);
    rmi_space_t hs[RMI_MAX_SPACES];
    int n = rmi_list((rmi_space_kind_t)kind, hs, RMI_MAX_SPACES);
    if (n < 0) return fail(L, n);
    lua_createtable(L, n, 0);
    for (int i = 0; i < n; i++) {
        push_space(L, hs[i]);
        lua_rawseti(L, -2, i + 1);
    }
    return 1;
}

static int l_self(lua_State *L) {
    if (!script_self_space) lua_pushnil(L);
    else push_space(L, script_self_space);
    return 1;
}

static int l_errno(lua_State *L) {
    lua_pushinteger(L, rmi_errno());
    return 1;
}

static int l_strerror(lua_State *L) {
    lua_pushstring(L, rmi_strerror((int)luaL_checkinteger(L, 1)));
    return 1;
}

static int l_type_name(lua_State *L) {
    lua_pushstring(L, rmi_type_name((int)luaL_checkinteger(L, 1)));
    return 1;
}

static int l_access_name(lua_State *L) {
    push_access_name(L, (int)luaL_checkinteger(L, 1));
    return 1;
}

static int l_kind_name(lua_State *L) {
    lua_pushstring(L, kind_name((int)luaL_checkinteger(L, 1)));
    return 1;
}

static int l_info(lua_State *L) {
    rmi_space_t h = check_space(L, 1);
    struct rmi_space_info info;
    int r = rmi_info(h, &info);
    if (r != RMI_OK) return fail(L, r);
    lua_createtable(L, 0, 10);
    lua_pushstring(L, info.name);
    lua_setfield(L, -2, "name");
    lua_pushstring(L, info.path);
    lua_setfield(L, -2, "path");
    lua_pushstring(L, info.impl);
    lua_setfield(L, -2, "impl");
    lua_pushstring(L, kind_name(info.kind));
    lua_setfield(L, -2, "kind");
    lua_pushinteger(L, info.kind);
    lua_setfield(L, -2, "kind_id");
    lua_pushstring(L, lang_name(info.lang));
    lua_setfield(L, -2, "lang");
    push_access_name(L, info.default_access);
    lua_setfield(L, -2, "access");
    lua_pushinteger(L, info.nsyms);
    lua_setfield(L, -2, "symbols");
    lua_pushboolean(L, info.loaded);
    lua_setfield(L, -2, "loaded");
    lua_pushinteger(L, (lua_Integer)info.owner);
    lua_setfield(L, -2, "owner");
    return 1;
}

static int l_symbols(lua_State *L) {
    rmi_space_t h = check_space(L, 1);
    int total = rmi_symbols(h, NULL, 0);
    if (total < 0) return fail(L, total);
    struct rmi_sym_info *syms = (struct rmi_sym_info *)malloc((size_t)(total ? total : 1) * sizeof(*syms));
    if (!syms) return fail(L, RMI_ERR_NOMEM);
    int n = rmi_symbols(h, syms, total);
    if (n < 0) {
        free(syms);
        return fail(L, n);
    }
    lua_createtable(L, n, 0);
    for (int i = 0; i < n; i++) {
        push_sym(L, &syms[i]);
        lua_rawseti(L, -2, i + 1);
    }
    free(syms);
    return 1;
}

static int l_lookup(lua_State *L) {
    rmi_space_t h = check_space(L, 1);
    const char *name = luaL_checkstring(L, 2);
    struct rmi_sym_info s;
    int r = rmi_lookup(h, name, &s);
    if (r == RMI_ERR_NOENT) {
        lua_pushnil(L);
        return 1;
    }
    if (r != RMI_OK) return fail(L, r);
    push_sym(L, &s);
    return 1;
}

static int l_describe(lua_State *L) {
    rmi_space_t h = check_space(L, 1);
    size_t cap = 4096;
    for (;;) {
        char *buf = (char *)malloc(cap);
        if (!buf) return fail(L, RMI_ERR_NOMEM);
        int n = rmi_describe(h, buf, cap);
        if (n == RMI_ERR_TOOBIG && cap < (64u * 1024u)) {
            free(buf);
            cap *= 2;
            continue;
        }
        if (n < 0) {
            free(buf);
            return fail(L, n);
        }
        lua_pushlstring(L, buf, (size_t)n);
        free(buf);
        return 1;
    }
}

static int l_load(lua_State *L) {
    rmi_space_t h = check_space(L, 1);
    int r = rmi_load(h);
    if (r != RMI_OK) return fail(L, r);
    lua_pushboolean(L, 1);
    return 1;
}

static int l_unload(lua_State *L) {
    rmi_space_t h = check_space(L, 1);
    int r = rmi_unload(h);
    if (r != RMI_OK) return fail(L, r);
    lua_pushboolean(L, 1);
    return 1;
}

/* ---------------------------------------------------------------- */
/* Library: variables                                               */
/* ---------------------------------------------------------------- */

static int l_get(lua_State *L) {
    pump(L);
    rmi_space_t h = check_space(L, 1);
    const char *name = luaL_checkstring(L, 2);
    rmi_value_t v;
    int r = rmi_get(h, name, &v);
    if (r != RMI_OK) return fail(L, r);
    push_value(L, &v);
    rmi_value_free(&v);
    return 1;
}

static int l_set(lua_State *L) {
    rmi_space_t h = check_space(L, 1);
    const char *name = luaL_checkstring(L, 2);
    rmi_value_t v;
    int r = to_value(L, 3, &v);
    if (r != RMI_OK) return fail(L, r);
    r = rmi_set(h, name, &v);
    if (r == RMI_ERR_INVAL && v.type == RMI_STR) {
        /* a shared buffer accepts a plain string as bytes */
        v.type = RMI_BYTES;
        v.u.b.data = (const uint8_t *)v.u.s;
        v.u.b.len = (uint32_t)strlen(v.u.s);
        r = rmi_set(h, name, &v);
    }
    if (r != RMI_OK) return fail(L, r);
    lua_pushboolean(L, 1);
    return 1;
}

static int l_var(lua_State *L) {
    rmi_space_t h = check_space(L, 1);
    const char *name = luaL_checkstring(L, 2);
    int type = type_arg(L, 3);
    int has_init = !lua_isnoneornil(L, 4);
    rmi_value_t init;
    if (has_init) {
        int r = to_value(L, 4, &init);
        if (r != RMI_OK) return fail(L, r);
    } else {
        memset(&init, 0, sizeof(init));
    }
    int access = access_arg(L, 5);
    if (access < 0) access = space_default_access(h);
    int r = rmi_var(h, name, (rmi_type_t)type, has_init ? &init : NULL, access);
    if (r != RMI_OK) return fail(L, r);
    lua_pushboolean(L, 1);
    return 1;
}

static int buffer_size(lua_State *L) {
    buffer_ud_t *ud = (buffer_ud_t *)luaL_checkudata(L, 1, BUFFER_MT);
    lua_pushinteger(L, ud->size);
    return 1;
}

static int buffer_read(lua_State *L) {
    buffer_ud_t *ud = (buffer_ud_t *)luaL_checkudata(L, 1, BUFFER_MT);
    lua_Integer off = luaL_optinteger(L, 2, 0);
    lua_Integer n = luaL_optinteger(L, 3, (lua_Integer)ud->size - off);
    if (off < 0 || n < 0 || off > (lua_Integer)ud->size || off + n > (lua_Integer)ud->size)
        return luaL_argerror(L, 2, "range outside the buffer");
    char *tmp = (char *)malloc((size_t)(n ? n : 1));
    if (!tmp) return fail(L, RMI_ERR_NOMEM);
    /* shm_rw() reports the number of bytes moved, negative on error */
    lua_Integer done = 0;
    while (done < n) {
        int r = shm_rw(ud->fd, tmp + done, (uint32_t)(n - done), (uint64_t)(off + done), 0);
        if (r < 0) {
            free(tmp);
            return fail(L, r);
        }
        if (r == 0) break;
        done += r;
    }
    lua_pushlstring(L, tmp, (size_t)done);
    free(tmp);
    return 1;
}

static int buffer_write(lua_State *L) {
    buffer_ud_t *ud = (buffer_ud_t *)luaL_checkudata(L, 1, BUFFER_MT);
    size_t n = 0;
    const char *s = luaL_checklstring(L, 2, &n);
    lua_Integer off = luaL_optinteger(L, 3, 0);
    if (off < 0 || off + (lua_Integer)n > (lua_Integer)ud->size) return luaL_argerror(L, 3, "range outside the buffer");
    int r = shm_rw(ud->fd, (void *)s, (uint32_t)n, (uint64_t)off, 1);
    if (r < 0) return fail(L, r);
    lua_pushinteger(L, (lua_Integer)r);
    return 1;
}

static int buffer_set(lua_State *L) {
    buffer_ud_t *ud = (buffer_ud_t *)luaL_checkudata(L, 1, BUFFER_MT);
    rmi_value_t v;
    int r = to_value(L, 2, &v);
    if (r != RMI_OK) return fail(L, r);
    if (v.type == RMI_STR) {
        v.type = RMI_BYTES;
        v.u.b.data = (const uint8_t *)v.u.s;
        v.u.b.len = (uint32_t)strlen(v.u.s);
    }
    if (v.type != RMI_BYTES) return fail(L, RMI_ERR_INVAL);
    r = rmi_set(ud->h, ud->name, &v);
    if (r != RMI_OK) return fail(L, r);
    lua_pushboolean(L, 1);
    return 1;
}

static int buffer_get(lua_State *L) {
    buffer_ud_t *ud = (buffer_ud_t *)luaL_checkudata(L, 1, BUFFER_MT);
    rmi_value_t v;
    int r = rmi_get(ud->h, ud->name, &v);
    if (r != RMI_OK) return fail(L, r);
    push_value(L, &v);
    rmi_value_free(&v);
    return 1;
}

static int buffer_tostring(lua_State *L) {
    buffer_ud_t *ud = (buffer_ud_t *)luaL_checkudata(L, 1, BUFFER_MT);
    lua_pushfstring(L, "rmi.buffer(%s, %d bytes)", ud->name, (int)ud->size);
    return 1;
}

static int buffer_gc(lua_State *L) {
    buffer_ud_t *ud = (buffer_ud_t *)luaL_testudata(L, 1, BUFFER_MT);
    if (ud && ud->fd >= 0) {
        close(ud->fd);
        ud->fd = -1;
    }
    return 0;
}

static int l_buffer(lua_State *L) {
    rmi_space_t h = check_space(L, 1);
    const char *name = luaL_checkstring(L, 2);
    if (!lua_isnoneornil(L, 3)) {
        lua_Integer size = luaL_checkinteger(L, 3);
        if (size <= 0) return luaL_argerror(L, 3, "buffer size must be positive");
        int r = rmi_buffer(h, name, (uint32_t)size);
        if (r != RMI_OK && r != RMI_ERR_EXIST) return fail(L, r);
    }
    buffer_ud_t *ud = (buffer_ud_t *)lua_newuserdatauv(L, sizeof(*ud), 0);
    memset(ud, 0, sizeof(*ud));
    ud->h = h;
    ud->fd = -1;
    strncpy(ud->name, name, sizeof(ud->name) - 1);
    int r = shared_size(h, name, &ud->size, &ud->fd);
    if (r != RMI_OK) {
        lua_pop(L, 1);
        return fail(L, r);
    }
    luaL_setmetatable(L, BUFFER_MT);
    return 1;
}

static int l_access(lua_State *L) {
    rmi_space_t h = check_space(L, 1);
    const char *name = luaL_checkstring(L, 2);
    if (lua_isnoneornil(L, 3)) {
        int bits = rmi_access_get(h, name);
        if (bits < 0) return fail(L, bits);
        lua_pushinteger(L, bits);
        push_access_name(L, bits);
        return 2;
    }
    int r = rmi_access_set(h, name, access_arg(L, 3));
    if (r != RMI_OK) return fail(L, r);
    lua_pushboolean(L, 1);
    return 1;
}

/* ---------------------------------------------------------------- */
/* Library: functions                                               */
/* ---------------------------------------------------------------- */

static int l_call(lua_State *L) {
    pump(L);
    rmi_space_t h = check_space(L, 1);
    const char *fn = luaL_checkstring(L, 2);
    int nargs = lua_gettop(L) - 2;
    if (nargs > RMI_MAX_ARGS) return fail(L, RMI_ERR_TOOBIG);
    rmi_value_t args[RMI_MAX_ARGS];
    rmi_value_t ret[RMI_MAX_RET];
    int nret = 0;
    memset(args, 0, sizeof(args));
    memset(ret, 0, sizeof(ret));
    for (int i = 0; i < nargs; i++) {
        int r = to_value(L, 3 + i, &args[i]);
        if (r != RMI_OK) return fail(L, r);
    }
    /* A function this interpreter exported into the space is called
     * directly: the kernel would otherwise queue the call for this very
     * process, which is busy running the caller. */
    int ref = script_export_find(h, fn);
    int r = ref >= 0 ? script_lua_call(ref, args, nargs, ret, RMI_MAX_RET, &nret)
                     : rmi_call(h, fn, args, nargs, ret, RMI_MAX_RET, &nret);
    if (r < 0) {
        free_values(ret, nret);
        return fail(L, r);
    }
    for (int i = 0; i < nret; i++) push_value(L, &ret[i]);
    free_values(ret, nret);
    return nret;
}

static int l_export(lua_State *L) {
    rmi_space_t h;
    const char *fn;
    int fidx, sidx;
    if (lua_isuserdata(L, 1)) {
        h = check_space(L, 1);
        fn = luaL_checkstring(L, 2);
        fidx = 3;
        sidx = 4;
    } else {
        /* rmi.export("fn", impl): the space this script serves */
        if (!script_self_space) return fail(L, RMI_ERR_PERM);
        h = script_self_space;
        fn = luaL_checkstring(L, 1);
        fidx = 2;
        sidx = 3;
    }
    luaL_checktype(L, fidx, LUA_TFUNCTION);
    const char *sig = luaL_optstring(L, sidx, NULL);
    lua_pushvalue(L, fidx);
    int ref = luaL_ref(L, LUA_REGISTRYINDEX);
    int old = script_export_find(h, fn);
    if (old > 0) luaL_unref(L, LUA_REGISTRYINDEX, old);
    int r = script_export_add(h, fn, ref);
    if (r == RMI_OK) {
        struct rmi_msg m;
        memset(&m, 0, sizeof(m));
        m.op = RMI_OP_EXPORT;
        m.ver = RMI_MSG_VERSION;
        m.space = h;
        snprintf(m.name, sizeof(m.name), "%s", fn);
        m.buf = (uint64_t)(uintptr_t)(sig ? sig : "");
        m.buf_len = (uint32_t)strlen(sig ? sig : "") + 1;
        m.buf_cap = m.buf_len;
        m.aux[0] = 1;
        r = rmi_doorbell(&m);
    }
    if (r != RMI_OK) {
        script_export_remove(h, fn);
        luaL_unref(L, LUA_REGISTRYINDEX, ref);
        return fail(L, r);
    }
    script_track_space(h);
    lua_pushboolean(L, 1);
    return 1;
}

/* Pending async completions: the kernel owns the future, this process
 * owns the Lua callback.  script_pump() waits on them with no timeout. */
#define MAX_FUTURES 64
struct lua_future {
    int64_t id;
    int ref;
};
static struct lua_future futures[MAX_FUTURES];
static uint8_t rmi_io_buf[RMI_MSG_BUF_MAX];

static int future_add(int64_t id, int ref) {
    for (int i = 0; i < MAX_FUTURES; i++) {
        if (!futures[i].ref && futures[i].id == 0) {
            futures[i].id = id;
            futures[i].ref = ref;
            return RMI_OK;
        }
    }
    return RMI_ERR_NOSPACE;
}

static void deliver_future(int64_t id, int status, const rmi_value_t *rets, int nret);
static int future_wait(int64_t id, uint32_t timeout, rmi_value_t *ret, int cap, int *nret);

/* Delivers the completions that are ready and the events that were
 * published while the interpreter was busy. */
void luos_rmi_pump(void) {
    rmi_poll(0);
    for (int i = 0; i < MAX_FUTURES; i++) {
        if (!futures[i].ref) continue;
        rmi_value_t ret[RMI_MAX_RET];
        int nret = 0;
        memset(ret, 0, sizeof(ret));
        int r = future_wait(futures[i].id, 0, ret, RMI_MAX_RET, &nret);
        if (r == RMI_ERR_TIMEOUT) continue;
        int64_t id = futures[i].id;
        if (r != RMI_OK) nret = 0;
        deliver_future(id, r, ret, nret);
        free_values(ret, nret);
    }
}

static int future_take(int64_t id) {
    for (int i = 0; i < MAX_FUTURES; i++) {
        if (futures[i].id == id) {
            int ref = futures[i].ref;
            futures[i].id = 0;
            futures[i].ref = 0;
            return ref;
        }
    }
    return 0;
}

/* Waits on a future and returns its values (the ring-3 library drops them). */
static int future_wait(int64_t id, uint32_t timeout, rmi_value_t *ret, int cap, int *nret) {
    struct rmi_msg m;
    memset(&m, 0, sizeof(m));
    m.op = RMI_OP_FUTURE_WAIT;
    m.ver = RMI_MSG_VERSION;
    m.aux[0] = (uint64_t)id;
    m.timeout_ms = timeout;
    m.buf = (uint64_t)(uintptr_t)rmi_io_buf;
    m.buf_cap = sizeof(rmi_io_buf);
    int r = rmi_doorbell(&m);
    if (r != RMI_OK) return r;
    return rmi_wire_decode(rmi_io_buf, m.buf_len, ret, cap, nret);
}

static int l_call_async(lua_State *L) {
    rmi_space_t h = check_space(L, 1);
    const char *fn = luaL_checkstring(L, 2);
    luaL_checktype(L, 3, LUA_TTABLE);
    int n = (int)lua_rawlen(L, 3);
    if (n > RMI_MAX_ARGS) return fail(L, RMI_ERR_TOOBIG);
    rmi_value_t args[RMI_MAX_ARGS];
    int count = 0;
    int r = RMI_OK;
    memset(args, 0, sizeof(args));
    for (int i = 0; i < n && r == RMI_OK; i++) {
        lua_rawgeti(L, 3, i + 1);
        r = to_owned_value(L, -1, &args[i]);
        lua_pop(L, 1);
        if (r == RMI_OK) count++;
    }
    if (r != RMI_OK) {
        free_values(args, count);
        return fail(L, r);
    }
    int ref = 0;
    if (!lua_isnoneornil(L, 4)) {
        luaL_checktype(L, 4, LUA_TFUNCTION);
        lua_pushvalue(L, 4);
        ref = luaL_ref(L, LUA_REGISTRYINDEX);
    }
    int64_t id = rmi_call_async(h, fn, args, count, NULL, NULL);
    free_values(args, count);
    if (id <= 0) {
        if (ref > 0) luaL_unref(L, LUA_REGISTRYINDEX, ref);
        return fail(L, (int)id);
    }
    if (ref > 0 && future_add(id, ref) != RMI_OK) {
        rmi_future_cancel(id);
        luaL_unref(L, LUA_REGISTRYINDEX, ref);
        return fail(L, RMI_ERR_NOSPACE);
    }
    lua_pushinteger(L, (lua_Integer)id);
    return 1;
}

/* Runs the completion callback of a future with (status, values...). */
static void deliver_future(int64_t id, int status, const rmi_value_t *rets, int nret) {
    int ref = future_take(id);
    lua_State *L = script_lua_state();
    if (!ref || !L) return;
    lua_rawgeti(L, LUA_REGISTRYINDEX, ref);
    lua_pushinteger(L, status);
    for (int i = 0; i < nret; i++) push_value(L, &rets[i]);
    if (lua_pcall(L, 1 + nret, 0, 0) != LUA_OK) {
        const char *msg = lua_tostring(L, -1);
        printf("Lua error in completion handler: %s\n", msg ? msg : "?");
        lua_pop(L, 1);
    }
    luaL_unref(L, LUA_REGISTRYINDEX, ref);
}

static int l_wait(lua_State *L) {
    int64_t id = (int64_t)luaL_checkinteger(L, 1);
    uint32_t timeout = (uint32_t)luaL_optinteger(L, 2, (lua_Integer)RMI_WAIT_FOREVER);
    rmi_value_t ret[RMI_MAX_RET];
    int nret = 0;
    memset(ret, 0, sizeof(ret));
    int r = future_wait(id, timeout, ret, RMI_MAX_RET, &nret);
    lua_pushinteger(L, r);
    for (int i = 0; i < nret; i++) push_value(L, &ret[i]);
    /* the completion callback of this future has happened on return */
    if (r != RMI_ERR_TIMEOUT) deliver_future(id, r, ret, nret);
    free_values(ret, nret);
    pump(L);
    return 1 + nret;
}

static int l_poll(lua_State *L) {
    uint32_t timeout = (uint32_t)luaL_optinteger(L, 1, 0);
    lua_pushinteger(L, rmi_poll(timeout));
    return 1;
}

/* ---------------------------------------------------------------- */
/* Library: events                                                  */
/* ---------------------------------------------------------------- */

#define MAX_SUBS 32
struct lua_sub {
    int used;
    int id;
    int ref;
    rmi_space_t sp;
    char event[RMI_NAME_MAX];
};
static struct lua_sub subs[MAX_SUBS];

static void on_event(void *ctx, const rmi_value_t *args, int nargs) {
    struct lua_sub *s = (struct lua_sub *)ctx;
    lua_State *L = script_lua_state();
    if (!s || !s->used || !L) return;
    lua_rawgeti(L, LUA_REGISTRYINDEX, s->ref);
    for (int i = 0; i < nargs; i++) push_value(L, &args[i]);
    if (lua_pcall(L, nargs, 0, 0) != LUA_OK) {
        const char *msg = lua_tostring(L, -1);
        printf("Lua error in event handler: %s\n", msg ? msg : "?");
        lua_pop(L, 1);
    }
}

static int l_subscribe(lua_State *L) {
    rmi_space_t h = check_space(L, 1);
    const char *event = luaL_checkstring(L, 2);
    luaL_checktype(L, 3, LUA_TFUNCTION);
    struct lua_sub *s = NULL;
    for (int i = 0; i < MAX_SUBS && !s; i++)
        if (!subs[i].used) s = &subs[i];
    if (!s) return fail(L, RMI_ERR_NOSPACE);
    lua_pushvalue(L, 3);
    int ref = luaL_ref(L, LUA_REGISTRYINDEX);
    s->used = 1;
    s->id = 0;
    s->ref = ref;
    s->sp = h;
    snprintf(s->event, sizeof(s->event), "%s", event);
    int id = rmi_subscribe(h, event, on_event, s);
    if (id < 0) {
        luaL_unref(L, LUA_REGISTRYINDEX, ref);
        s->used = 0;
        return fail(L, id);
    }
    s->id = id;
    lua_pushinteger(L, id);
    return 1;
}

static int l_unsubscribe(lua_State *L) {
    rmi_space_t h = check_space(L, 1);
    const char *event = luaL_optstring(L, 2, NULL);
    int id = (int)luaL_optinteger(L, 3, 0);
    int r = rmi_unsubscribe(h, event, id);
    if (r != RMI_OK) return fail(L, r);
    for (int i = 0; i < MAX_SUBS; i++) {
        if (!subs[i].used) continue;
        if (subs[i].sp != h) continue;
        if (id > 0 && subs[i].id != id) continue;
        if (event && *event && strcmp(subs[i].event, event) != 0) continue;
        luaL_unref(L, LUA_REGISTRYINDEX, subs[i].ref);
        subs[i].used = 0;
        subs[i].id = 0;
    }
    lua_pushboolean(L, 1);
    return 1;
}

static int l_publish(lua_State *L) {
    rmi_space_t h = check_space(L, 1);
    const char *event = luaL_checkstring(L, 2);
    int nargs = lua_gettop(L) - 2;
    if (nargs > RMI_MAX_ARGS) return fail(L, RMI_ERR_TOOBIG);
    rmi_value_t args[RMI_MAX_ARGS];
    memset(args, 0, sizeof(args));
    for (int i = 0; i < nargs; i++) {
        int r = to_value(L, 3 + i, &args[i]);
        if (r != RMI_OK) return fail(L, r);
    }
    int r = rmi_publish(h, event, args, nargs);
    if (r != RMI_OK) return fail(L, r);
    /* a subscriber of this process gets the event at once, exactly as the
     * in-kernel interpreter delivered it on the publisher's thread */
    pump(L);
    lua_pushinteger(L, nargs);
    return 1;
}

/* ---------------------------------------------------------------- */
/* Library: self-description                                        */
/* ---------------------------------------------------------------- */

static int l_parse(lua_State *L) {
    const char *name = luaL_optstring(L, 1, NULL);
    const char *text = luaL_checkstring(L, 2);
    const char *base = luaL_optstring(L, 3, NULL);
    rmi_space_t h = rmi_parse(name, text, base);
    if (!h) return fail(L, rmi_errno());
    push_space(L, h);
    return 1;
}

static int l_check(lua_State *L) {
    const char *text = luaL_checkstring(L, 1);
    const char *problem = rmi_check(text);
    if (problem) {
        lua_pushstring(L, problem);
        return 1;
    }
    lua_pushboolean(L, 1);
    return 1;
}

/* ---------------------------------------------------------------- */
/* bytes objects                                                    */
/* ---------------------------------------------------------------- */

static int bytes_len(lua_State *L) {
    bytes_ud_t *ud = (bytes_ud_t *)luaL_checkudata(L, 1, BYTES_MT);
    lua_pushinteger(L, ud->len);
    return 1;
}

static int bytes_str(lua_State *L) {
    bytes_ud_t *ud = (bytes_ud_t *)luaL_checkudata(L, 1, BYTES_MT);
    lua_pushlstring(L, (const char *)ud->data, ud->len);
    return 1;
}

static int bytes_get(lua_State *L) {
    bytes_ud_t *ud = (bytes_ud_t *)luaL_checkudata(L, 1, BYTES_MT);
    lua_Integer i = luaL_checkinteger(L, 2);
    if (i < 1 || i > (lua_Integer)ud->len) lua_pushnil(L);
    else lua_pushinteger(L, ud->data[i - 1]);
    return 1;
}

static int bytes_hex(lua_State *L) {
    bytes_ud_t *ud = (bytes_ud_t *)luaL_checkudata(L, 1, BYTES_MT);
    luaL_Buffer b;
    luaL_buffinit(L, &b);
    char pair[3];
    for (uint32_t i = 0; i < ud->len; i++) {
        snprintf(pair, sizeof(pair), "%02x", ud->data[i]);
        luaL_addlstring(&b, pair, 2);
    }
    luaL_pushresult(&b);
    return 1;
}

static int bytes_tostring(lua_State *L) {
    bytes_ud_t *ud = (bytes_ud_t *)luaL_checkudata(L, 1, BYTES_MT);
    lua_pushfstring(L, "rmi.bytes(%d)", (int)ud->len);
    return 1;
}

static int l_bytes(lua_State *L) {
    int t = lua_type(L, 1);
    if (t != LUA_TSTRING && t != LUA_TTABLE && t != LUA_TUSERDATA) return luaL_argerror(L, 1, "expected a string or a table of byte values");
    bytes_ud_t *ud = (bytes_ud_t *)lua_newuserdatauv(L, sizeof(*ud), 1);
    memset(ud, 0, sizeof(*ud));
    luaL_setmetatable(L, BYTES_MT);
    size_t n = 0;
    const char *p = NULL;
    if (t == LUA_TSTRING) {
        lua_pushvalue(L, 1);
        p = lua_tolstring(L, -1, &n);
    } else if (t == LUA_TUSERDATA) {
        bytes_ud_t *src = (bytes_ud_t *)luaL_checkudata(L, 1, BYTES_MT);
        lua_pushlstring(L, (const char *)src->data, src->len);
        p = lua_tolstring(L, -1, &n);
    } else {
        luaL_Buffer b;
        luaL_buffinit(L, &b);
        lua_Unsigned len = lua_rawlen(L, 1);
        for (lua_Unsigned i = 1; i <= len; i++) {
            lua_rawgeti(L, 1, i);
            lua_Integer v = luaL_checkinteger(L, -1);
            lua_pop(L, 1);
            luaL_addchar(&b, (char)(v & 0xff));
        }
        luaL_pushresult(&b);
        p = lua_tolstring(L, -1, &n);
    }
    lua_setiuservalue(L, -2, 1);
    ud->data = (const uint8_t *)p;
    ud->len = (uint32_t)n;
    return 1;
}

/* ---------------------------------------------------------------- */
/* Typed space modules: rmi.fs, rmi.process, rmi.time, ...           */
/* ---------------------------------------------------------------- */

/* The modules and their functions are described in include/rmi_script_wraps.h;
 * every entry becomes a method that imports the kernel space and calls (or,
 * for a variable, reads) the symbol. Arguments and results are forwarded as
 * they are, errors are nil + message like everywhere in this library. A
 * function without a result returns true. */

/* Calls symbol `sym` of kernel space `space` with the `nargs` values on top
 * of the stack (they stay where they are) and pushes the results, or
 * nil + message on an RMI error. Returns the number of pushed values. */
static int space_call(lua_State *L, const char *space, const char *sym, int nargs) {
    pump(L);
    if (nargs > RMI_MAX_ARGS) return fail(L, RMI_ERR_TOOBIG);
    rmi_space_t h = rmi_import(RMI_NAMED, space);
    if (!h) return fail(L, rmi_errno());
    int base = lua_gettop(L) - nargs;
    rmi_value_t args[RMI_MAX_ARGS];
    rmi_value_t ret[RMI_MAX_RET];
    int nret = 0;
    memset(args, 0, sizeof(args));
    memset(ret, 0, sizeof(ret));
    for (int i = 0; i < nargs; i++) {
        int r = to_value(L, base + 1 + i, &args[i]);
        if (r != RMI_OK) return fail(L, r);
    }
    int r = rmi_call(h, sym, args, nargs, ret, RMI_MAX_RET, &nret);
    if (r != RMI_OK) {
        free_values(ret, nret);
        return fail(L, r);
    }
    for (int i = 0; i < nret; i++) push_value(L, &ret[i]);
    free_values(ret, nret);
    return nret;
}

/* space_call() ends with these two values when the call failed */
static int call_failed(lua_State *L, int n) {
    return n == 2 && lua_isnil(L, -2);
}

static int l_wrap(lua_State *L) {
    const struct rmi_script_module *m = (const struct rmi_script_module *)lua_touserdata(L, lua_upvalueindex(1));
    const struct rmi_script_wrap *w = (const struct rmi_script_wrap *)lua_touserdata(L, lua_upvalueindex(2));
    const char *sym = w->sym ? w->sym : w->name;
    if (w->var) {
        pump(L);
        rmi_space_t h = rmi_import(RMI_NAMED, m->space);
        if (!h) return fail(L, rmi_errno());
        rmi_value_t v;
        int r = rmi_get(h, sym, &v);
        if (r != RMI_OK) return fail(L, r);
        push_value(L, &v);
        rmi_value_free(&v);
        return 1;
    }
    int n = space_call(L, m->space, sym, lua_gettop(L));
    if (n == 0) {
        lua_pushboolean(L, 1);
        return 1;
    }
    return n;
}

/* Borrowed data of a string or an rmi.bytes value (NULL if it is neither) */
static const char *raw_bytes(lua_State *L, int idx, size_t *len) {
    bytes_ud_t *ud = (bytes_ud_t *)luaL_testudata(L, idx, BYTES_MT);
    if (ud) {
        *len = ud->len;
        return (const char *)ud->data;
    }
    return lua_tolstring(L, idx, len);
}

/* Replaces the string on top of the stack by an rmi.bytes value with the
 * same data: the kernel takes binary arguments as bytes, not as text. */
static void string_to_bytes(lua_State *L) {
    lua_pushcfunction(L, l_bytes);
    lua_rotate(L, -2, 1);
    lua_call(L, 1, 1);
}

/* Opens the file at stack index 1 with `flags`; the descriptor is left on the
 * top of the stack. Returns the number of pushed values. */
#define FS_CHUNK 60000

static int rmi_fs_open(lua_State *L, int flags) {
    lua_pushvalue(L, 1);
    lua_pushinteger(L, flags);
    lua_pushinteger(L, 0644);
    return space_call(L, "fs", "open", 3);
}

/* true when the descriptor on top of the stack is usable */
static int fd_ok(lua_State *L, int n) {
    return n == 1 && lua_isinteger(L, -1) && lua_tointeger(L, -1) >= 0;
}

static void rmi_fs_close(lua_State *L, int fd) {
    lua_pushinteger(L, fd);
    lua_pop(L, space_call(L, "fs", "close", 1));
}

/* rmi.fs.read_file(path) -> string */
static int l_fs_read_file(lua_State *L) {
    luaL_checkstring(L, 1);
    int n = rmi_fs_open(L, 0 /* O_RDONLY */);
    if (!fd_ok(L, n)) {
        if (!call_failed(L, n)) {
            lua_pushnil(L);
            lua_pushliteral(L, "cannot open file");
        }
        return 2;
    }
    lua_Integer fd = lua_tointeger(L, -1);
    lua_settop(L, 1);
    luaL_Buffer result;
    luaL_buffinit(L, &result);
    for (;;) {
        lua_pushinteger(L, fd);
        lua_pushinteger(L, FS_CHUNK);
        n = space_call(L, "fs", "read", 2);
        if (call_failed(L, n)) {
            rmi_fs_close(L, (int)fd);
            return 2;
        }
        lua_remove(L, -n - 1);
        lua_remove(L, -n - 1);
        size_t len = 0;
        const char *p = n > 0 ? raw_bytes(L, -1, &len) : NULL;
        if (!p || len == 0) {
            lua_pop(L, n);
            break;
        }
        lua_pushlstring(L, p, len); /* own copy: the result goes away */
        lua_rotate(L, -(n + 1), 1);
        lua_pop(L, n);
        luaL_addvalue(&result);
    }
    rmi_fs_close(L, (int)fd);
    luaL_pushresult(&result);
    return 1;
}

/* rmi.fs.write_file(path, data) -> bytes written */
static int l_fs_write_file(lua_State *L) {
    luaL_checkstring(L, 1);
    luaL_checkany(L, 2);
    size_t len = 0;
    const char *data = raw_bytes(L, 2, &len);
    if (!data) return luaL_argerror(L, 2, "expected a string or rmi.bytes");
    int n = rmi_fs_open(L, 1 | 0100 | 01000 /* O_WRONLY | O_CREAT | O_TRUNC */);
    if (!fd_ok(L, n)) {
        if (!call_failed(L, n)) {
            lua_pushnil(L);
            lua_pushliteral(L, "cannot open file");
        }
        return 2;
    }
    lua_Integer fd = lua_tointeger(L, -1);
    lua_settop(L, 2);
    size_t off = 0;
    while (off < len) {
        size_t chunk = len - off > FS_CHUNK ? FS_CHUNK : len - off;
        lua_pushinteger(L, fd);
        lua_pushlstring(L, data + off, chunk);
        string_to_bytes(L);
        n = space_call(L, "fs", "write", 2);
        if (call_failed(L, n)) {
            rmi_fs_close(L, (int)fd);
            return 2;
        }
        lua_Integer wrote = n > 0 ? lua_tointeger(L, -1) : 0;
        lua_pop(L, n + 2);
        if (wrote <= 0) break;
        off += (size_t)wrote;
    }
    rmi_fs_close(L, (int)fd);
    lua_pushinteger(L, (lua_Integer)off);
    return 1;
}

/* rmi.fs.listdir(path) -> table of names */
static int l_fs_listdir(lua_State *L) {
    luaL_checkstring(L, 1);
    int n = space_call(L, "fs", "list", 1);
    if (call_failed(L, n)) return 2;
    size_t len = 0;
    const char *p = n > 0 ? lua_tolstring(L, -1, &len) : NULL;
    lua_createtable(L, 0, 8);
    int count = 0;
    if (p) {
        size_t start = 0;
        for (size_t i = 0; i <= len; i++) {
            if (i < len && p[i] != '\n') continue;
            if (i > start) {
                lua_pushlstring(L, p + start, i - start);
                lua_rawseti(L, -2, ++count);
            }
            start = i + 1;
        }
    }
    return 1;
}

/* rmi.process.spawn(path[, args]) -> pid. `args` is a table of strings
 * (packed into the NUL-separated byte string the space expects) or a
 * string / rmi.bytes value that is passed unchanged. */
static int spawn_result(lua_State *L, const char *path, int n) {
    if (call_failed(L, n)) return 2;
    lua_Integer pid = n > 0 ? lua_tointeger(L, -n) : -1;
    if (pid < 0) {
        lua_pushnil(L);
        lua_pushfstring(L, "cannot start %s (pid %d)", path, (int)pid);
        return 2;
    }
    if (n == 0) {
        lua_pushnil(L);
        lua_pushfstring(L, "cannot start %s: no pid returned", path);
        return 2;
    }
    return n;
}

static void process_pack(lua_State *L, int index, lua_Integer max) {
    if (lua_isnoneornil(L, index)) {
        lua_pushliteral(L, "");
        string_to_bytes(L);
    } else if (lua_istable(L, index)) {
        luaL_Buffer b;
        luaL_buffinit(L, &b);
        lua_Integer count = luaL_len(L, index);
        if (count < 0 || count > max) luaL_argerror(L, index, "too many process arguments");
        size_t total = 0;
        for (lua_Integer i = 1; i <= count; i++) {
            lua_rawgeti(L, index, i);
            size_t len = 0;
            const char *s = luaL_checklstring(L, -1, &len);
            if (memchr(s, 0, len) || len >= 16384 - total)
                luaL_argerror(L, index, "invalid process argument");
            total += len + 1;
            luaL_addlstring(&b, s, len);
            luaL_addchar(&b, '\0');
            lua_pop(L, 1);
        }
        luaL_pushresult(&b);
        string_to_bytes(L);
    } else if (!lua_isuserdata(L, index)) {
        if (!lua_isstring(L, index)) luaL_argerror(L, index, "expected a string table or rmi.bytes");
        lua_pushvalue(L, index);
        string_to_bytes(L);
    } else {
        lua_pushvalue(L, index);
    }
}

/* rmi.process.spawn(path[, args[, env[, cwd]]]) -> pid.
 * Tables contain individual strings; env contains KEY=VALUE entries. */
static int l_process_spawn(lua_State *L) {
    const char *path = luaL_checkstring(L, 1);
    int argc = lua_gettop(L);
    int legacy = argc == 2 && !lua_isnoneornil(L, 2) && !lua_istable(L, 2);
    lua_settop(L, 4);
    lua_pushvalue(L, 1);
    process_pack(L, 2, 62);
    if (legacy) return spawn_result(L, path, space_call(L, "process", "spawn", 2));
    process_pack(L, 3, 64);
    lua_pushstring(L, luaL_optstring(L, 4, ""));
    return spawn_result(L, path, space_call(L, "process", "spawn_options", 4));
}

/* Functions of the typed modules that do more than one call */
struct rmi_extra {
    const char *space;
    const char *name;
    lua_CFunction fn;
};

static const struct rmi_extra rmi_extras[] = {
    {"fs", "read_file", l_fs_read_file},
    {"fs", "write_file", l_fs_write_file},
    {"fs", "listdir", l_fs_listdir},
    {"process", "spawn", l_process_spawn},
    {NULL, NULL, NULL},
};

static void open_modules(lua_State *L) {
    for (const struct rmi_script_module *m = rmi_script_modules; m->space; m++) {
        lua_createtable(L, 0, 8);
        for (const struct rmi_script_wrap *w = m->wraps; w->name; w++) {
            lua_pushlightuserdata(L, (void *)m);
            lua_pushlightuserdata(L, (void *)w);
            lua_pushcclosure(L, l_wrap, 2);
            lua_setfield(L, -2, w->name);
        }
        for (const struct rmi_extra *e = rmi_extras; e->space; e++) {
            if (strcmp(e->space, m->space) != 0) continue;
            lua_pushcfunction(L, e->fn);
            lua_setfield(L, -2, e->name);
        }
        for (const struct rmi_script_const *c = rmi_script_consts; c->space; c++) {
            if (strcmp(c->space, m->space) != 0) continue;
            lua_pushinteger(L, (lua_Integer)c->value);
            lua_setfield(L, -2, c->name);
        }
        /* rmi is below on the stack: the table becomes rmi.<space> */
        lua_setfield(L, -2, m->space);
    }
}

/* ---------------------------------------------------------------- */
/* Registration                                                     */
/* ---------------------------------------------------------------- */

static int space_tostring(lua_State *L) {
    space_ud_t *ud = (space_ud_t *)luaL_checkudata(L, 1, SPACE_MT);
    struct rmi_space_info info;
    if (rmi_info(ud->h, &info) == RMI_OK) lua_pushfstring(L, "rmi.space(%s, %s)", info.name, kind_name(info.kind));
    else lua_pushstring(L, "rmi.space(unloaded)");
    return 1;
}

static const luaL_Reg space_methods[] = {
    {"info", l_info},         {"symbols", l_symbols},   {"lookup", l_lookup},     {"describe", l_describe},
    {"load", l_load},         {"unload", l_unload},     {"get", l_get},           {"set", l_set},
    {"var", l_var},           {"buffer", l_buffer},     {"access", l_access},     {"call", l_call},
    {"export", l_export},     {"subscribe", l_subscribe}, {"unsubscribe", l_unsubscribe}, {"publish", l_publish},
    {NULL, NULL}};

static const luaL_Reg bytes_methods[] = {
    {"len", bytes_len}, {"str", bytes_str}, {"get", bytes_get}, {"hex", bytes_hex}, {NULL, NULL}};

static const luaL_Reg buffer_methods[] = {
    {"size", buffer_size}, {"read", buffer_read}, {"write", buffer_write}, {"set", buffer_set}, {"get", buffer_get}, {"__gc", buffer_gc}, {NULL, NULL}};

static const luaL_Reg rmi_lib[] = {
    {"version", l_version},   {"import", l_import},   {"list", l_list},          {"self", l_self},
    {"errno", l_errno},       {"strerror", l_strerror}, {"type_name", l_type_name}, {"access_name", l_access_name},
    {"kind_name", l_kind_name}, {"info", l_info},     {"symbols", l_symbols},    {"lookup", l_lookup},
    {"describe", l_describe}, {"load", l_load},       {"unload", l_unload},      {"get", l_get},
    {"set", l_set},           {"var", l_var},         {"buffer", l_buffer},      {"access", l_access},
    {"call", l_call},         {"export", l_export},   {"subscribe", l_subscribe}, {"unsubscribe", l_unsubscribe},
    {"publish", l_publish},   {"call_async", l_call_async}, {"wait", l_wait},     {"poll", l_poll},
    {"parse", l_parse},       {"check", l_check},     {"bytes", l_bytes},        {NULL, NULL}};

static void open_metatable(lua_State *L, const char *name, const luaL_Reg *methods, lua_CFunction tostring) {
    if (luaL_newmetatable(L, name)) {
        lua_pushvalue(L, -1);
        lua_setfield(L, -2, "__index");
        luaL_setfuncs(L, methods, 0);
        if (tostring) {
            lua_pushcfunction(L, tostring);
            lua_setfield(L, -2, "__tostring");
        }
        if (strcmp(name, BYTES_MT) == 0) {
            lua_pushcfunction(L, bytes_len);
            lua_setfield(L, -2, "__len");
        }
    }
    lua_pop(L, 1);
}

static void open_lib(lua_State *L) {
    open_metatable(L, SPACE_MT, space_methods, space_tostring);
    open_metatable(L, BYTES_MT, bytes_methods, bytes_tostring);
    open_metatable(L, BUFFER_MT, buffer_methods, buffer_tostring);
    luaL_newlib(L, rmi_lib);
    static const struct {
        const char *name;
        int value;
    } consts[] = {
        {"NAMED", RMI_NAMED},       {"GLOBAL", RMI_GLOBAL},       {"FILE", RMI_FILE},
        {"NIL", RMI_NIL},           {"BOOL", RMI_BOOL},           {"INT", RMI_INT},
        {"FLOAT", RMI_FLOAT},       {"STR", RMI_STR},             {"BYTES", RMI_BYTES},
        {"FUNC", RMI_SYM_FUNC},     {"VAR", RMI_SYM_VAR},         {"EVENT", RMI_SYM_EVENT},
        {"PRIVATE", RMI_ACCESS_PRIVATE}, {"PUBLIC_READ", RMI_ACCESS_PUBLIC_READ},
        {"PUBLIC_WRITE", RMI_ACCESS_PUBLIC_WRITE}, {"PUBLIC_RW", RMI_ACCESS_PUBLIC_RW},
        {"OWNER_READ", RMI_OWNER_READ}, {"OWNER_WRITE", RMI_OWNER_WRITE},
        {"PUBLIC_READ_BIT", RMI_PUBLIC_READ}, {"PUBLIC_WRITE_BIT", RMI_PUBLIC_WRITE},
        {"LANG_C", RMI_LANG_C},     {"LANG_RUST", RMI_LANG_RUST}, {"LANG_LUA", RMI_LANG_LUA},
        {"LANG_PYTHON", RMI_LANG_PYTHON}, {"LANG_CPP", RMI_LANG_CPP},
        {"MAX_ARGS", RMI_MAX_ARGS}, {"WAIT_FOREVER", (int)RMI_WAIT_FOREVER},
    };
    for (size_t i = 0; i < sizeof(consts) / sizeof(consts[0]); i++) {
        lua_pushinteger(L, consts[i].value);
        lua_setfield(L, -2, consts[i].name);
    }
    open_modules(L);
    luaL_getsubtable(L, LUA_REGISTRYINDEX, LUA_LOADED_TABLE);
    lua_pushvalue(L, -2);
    lua_setfield(L, -2, "rmi");
    lua_pop(L, 1);
    lua_setglobal(L, "rmi");
}

void luos_register_rmi_lib(lua_State *L) {
    if (!L) return;
    open_lib(L);
}

void luos_rmi_exec_enter(lua_State *L) {
    (void)L;
}

void luos_rmi_exec_leave(lua_State *L) {
    (void)L;
}

void luos_rmi_release_state(lua_State *L) {
    (void)L;
}

/* Forgets the callbacks of a state that is about to be closed.  The kernel
 * keeps its subscriptions, but the records here no longer point into the
 * closed interpreter, so a late event is ignored. */
void luos_rmi_reset(void) {
    for (int i = 0; i < MAX_SUBS; i++) {
        if (subs[i].used && subs[i].id > 0) rmi_unsubscribe(subs[i].sp, subs[i].event, subs[i].id);
    }
    for (int i = 0; i < MAX_FUTURES; i++) {
        if (futures[i].ref && futures[i].id > 0) rmi_future_cancel(futures[i].id);
    }
    memset(subs, 0, sizeof(subs));
    memset(futures, 0, sizeof(futures));
}

/* Calls a Lua function the script exported (serve.c hands the arguments
 * of the request in and takes the results back). */
int script_lua_call(int ref, const rmi_value_t *args, int nargs, rmi_value_t *ret, int cap, int *nret) {
    if (nret) *nret = 0;
    lua_State *L = script_lua_state();
    if (!L || ref <= 0) return RMI_ERR_NOIMPL;
    int base = lua_gettop(L);
    if (!lua_checkstack(L, nargs + 8)) return RMI_ERR_NOMEM;
    lua_rawgeti(L, LUA_REGISTRYINDEX, ref);
    if (!lua_isfunction(L, -1)) {
        lua_settop(L, base);
        return RMI_ERR_NOIMPL;
    }
    for (int i = 0; i < nargs; i++) push_value(L, &args[i]);
    if (lua_pcall(L, nargs, LUA_MULTRET, 0) != LUA_OK) {
        const char *msg = lua_tostring(L, -1);
        printf("Lua error in callback: %s\n", msg ? msg : "?");
        lua_settop(L, base);
        return RMI_ERR_CALLBACK;
    }
    int n = lua_gettop(L) - base;
    if (cap > n) cap = n;
    int count = 0;
    for (int i = 0; i < cap; i++) {
        int r = to_owned_value(L, base + 1 + i, &ret[i]);
        if (r != RMI_OK) {
            free_values(ret, count);
            lua_settop(L, base);
            return r;
        }
        count++;
    }
    lua_settop(L, base);
    if (nret) *nret = count;
    return count;
}
