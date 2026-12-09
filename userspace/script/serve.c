// SPDX-License-Identifier: MIT
// Copyright (c) 2026 korbolajnennikolaj

// serve.c — the request loop of the ring-3 script runtime.
//
// Every request is a RECV / REPLY pair on the doorbell of a space the
// process serves.  Two kinds of function live behind those names: the
// service functions of the kernel shell (begin, end, dostring, loadfile,
// eval, version) and the functions a script exported with rmi.export().

#include "script.h"

#include "rmi_sys.h"

#include <stdio.h>
#include <string.h>

#define MAX_EXPORTS 64
#define MAX_SPACES 16

struct export {
    rmi_space_t sp;
    char name[RMI_NAME_MAX];
    int ref;
};

static struct export exports[MAX_EXPORTS];
static rmi_space_t spaces[MAX_SPACES];
static int nspaces;

static uint8_t io_buf[RMI_MSG_BUF_MAX];
static uint8_t reply_buf[RMI_MSG_BUF_MAX];

int script_service_lang = RMI_LANG_NONE;
int script_active_lang = RMI_LANG_NONE;

int script_export_add(rmi_space_t sp, const char *name, int ref) {
    if (!sp || !name || !name[0]) return RMI_ERR_INVAL;
    for (int i = 0; i < MAX_EXPORTS; i++) {
        if (exports[i].sp == sp && strcmp(exports[i].name, name) == 0) {
            exports[i].ref = ref;
            return RMI_OK;
        }
    }
    for (int i = 0; i < MAX_EXPORTS; i++) {
        if (!exports[i].sp) {
            exports[i].sp = sp;
            snprintf(exports[i].name, sizeof(exports[i].name), "%s", name);
            exports[i].ref = ref;
            return RMI_OK;
        }
    }
    return RMI_ERR_NOSPACE;
}

void script_export_remove(rmi_space_t sp, const char *name) {
    for (int i = 0; i < MAX_EXPORTS; i++) {
        if (exports[i].sp == sp && strcmp(exports[i].name, name) == 0) {
            exports[i].sp = 0;
            exports[i].ref = 0;
            exports[i].name[0] = '\0';
            return;
        }
    }
}

void script_export_clear_all(void) {
    memset(exports, 0, sizeof(exports));
}

void script_export_clear_space(rmi_space_t sp) {
    for (int i = 0; i < MAX_EXPORTS; i++) {
        if (exports[i].sp == sp) {
            exports[i].sp = 0;
            exports[i].ref = 0;
            exports[i].name[0] = '\0';
        }
    }
}

int script_export_find(rmi_space_t sp, const char *name) {
    for (int i = 0; i < MAX_EXPORTS; i++)
        if (exports[i].sp == sp && strcmp(exports[i].name, name) == 0) return exports[i].ref;
    return -1;
}

void script_track_space(rmi_space_t sp) {
    if (!sp) return;
    for (int i = 0; i < nspaces; i++)
        if (spaces[i] == sp) return;
    if (nspaces < MAX_SPACES) spaces[nspaces++] = sp;
}

int script_space_count(void) { return nspaces; }
rmi_space_t script_space_at(int i) { return (i >= 0 && i < nspaces) ? spaces[i] : 0; }

/* ---------------------------------------------------------------- */
/* Doorbell helpers                                                 */
/* ---------------------------------------------------------------- */

int script_recv(rmi_space_t sp, uint32_t timeout_ms, struct rmi_msg *m, uint8_t *buf, uint32_t cap) {
    memset(m, 0, sizeof(*m));
    m->op = RMI_OP_RECV;
    m->ver = RMI_MSG_VERSION;
    m->space = sp;
    m->timeout_ms = timeout_ms;
    m->buf = (uint64_t)(uintptr_t)buf;
    m->buf_cap = cap;
    m->buf_len = 0;
    return rmi_doorbell(m);
}

int script_reply(rmi_space_t sp, uint32_t seq, int status, const void *data, uint32_t len) {
    struct rmi_msg m;
    memset(&m, 0, sizeof(m));
    m.op = RMI_OP_REPLY;
    m.ver = RMI_MSG_VERSION;
    m.space = sp;
    m.aux[0] = (uint64_t)(int64_t)status;
    m.aux[1] = seq;
    if (status == RMI_OK && data && len) {
        if (len > sizeof(reply_buf)) len = sizeof(reply_buf);
        if (data != reply_buf) memcpy(reply_buf, data, len);
        m.buf = (uint64_t)(uintptr_t)reply_buf;
        m.buf_len = len;
        m.buf_cap = sizeof(reply_buf);
    }
    return rmi_doorbell(&m);
}

static int answer(rmi_space_t sp, uint32_t seq, int status, const rmi_value_t *rets, int nret) {
    if (status != RMI_OK) return script_reply(sp, seq, status, NULL, 0);
    int size = rmi_wire_size(rets, nret);
    if (size < 0) return script_reply(sp, seq, size, NULL, 0);
    uint32_t len = (uint32_t)rmi_wire_encode(reply_buf, sizeof(reply_buf), rets, nret);
    return script_reply(sp, seq, RMI_OK, reply_buf, len);
}

/* ---------------------------------------------------------------- */
/* Service functions of the shell                                   */
/* ---------------------------------------------------------------- */

static const char *arg_str(const rmi_value_t *a, int n, int i) {
    if (!a || i >= n || i < 0 || a[i].type != RMI_STR || !a[i].u.s) return NULL;
    return a[i].u.s;
}

static int svc_begin(const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)a; (void)n;
    int r = script_active_lang == RMI_LANG_LUA ? script_lua_begin() : script_py_begin();
    if (cap > 0) { ret[0].type = RMI_INT; ret[0].u.i = r; }
    return r == 0 ? 1 : r;
}

static int svc_end(const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)a; (void)n;
    if (script_active_lang == RMI_LANG_LUA) script_lua_end();
    else script_py_end();
    if (cap > 0) { ret[0].type = RMI_INT; ret[0].u.i = 0; }
    return 1;
}

static int svc_dostring(const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    const char *code = arg_str(a, n, 0);
    if (!code) return RMI_ERR_INVAL;
    int r = script_active_lang == RMI_LANG_LUA ? script_lua_dostring(code) : script_py_dostring(code);
    if (cap > 0) { ret[0].type = RMI_INT; ret[0].u.i = r; }
    return 1;
}

static int svc_loadfile(const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    const char *path = arg_str(a, n, 0);
    if (!path) return RMI_ERR_INVAL;
    char err[256];
    err[0] = '\0';
    int r = script_active_lang == RMI_LANG_LUA ? script_lua_loadfile(path, err, sizeof(err))
                                                : script_py_loadfile(path, err, sizeof(err));
    if (cap < 2) return RMI_ERR_TOOBIG;
    ret[0].type = RMI_INT;
    ret[0].u.i = r;
    rmi_value_set_str(&ret[1], err);
    return 2;
}

static int svc_eval(const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    const char *line = arg_str(a, n, 0);
    if (!line) return RMI_ERR_INVAL;
    int r = script_active_lang == RMI_LANG_LUA ? script_lua_eval(line) : script_py_eval(line);
    if (cap > 0) { ret[0].type = RMI_INT; ret[0].u.i = r; }
    return 1;
}

static int svc_version(const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)a; (void)n;
    const char *v = script_active_lang == RMI_LANG_LUA ? script_lua_version() : script_py_version();
    if (cap < 1) return RMI_ERR_TOOBIG;
    rmi_value_set_str(&ret[0], v ? v : "");
    return 1;
}

static const struct {
    const char *name;
    const char *sig;
    int (*fn)(const rmi_value_t *, int, rmi_value_t *, int);
} services[] = {
    {"begin", "() -> int", svc_begin},
    {"end", "() -> int", svc_end},
    {"dostring", "(code:str) -> int", svc_dostring},
    {"loadfile", "(path:str) -> (int, str)", svc_loadfile},
    {"eval", "(line:str) -> int", svc_eval},
    {"version", "() -> str", svc_version},
    {NULL, NULL, NULL},
};

int script_service_export(rmi_space_t sp) {
    for (int i = 0; services[i].name; i++) {
        struct rmi_msg m;
        memset(&m, 0, sizeof(m));
        m.op = RMI_OP_EXPORT;
        m.ver = RMI_MSG_VERSION;
        m.space = sp;
        snprintf(m.name, sizeof(m.name), "%s", services[i].name);
        m.buf = (uint64_t)(uintptr_t)services[i].sig;
        m.buf_len = (uint32_t)strlen(services[i].sig) + 1;
        m.buf_cap = m.buf_len;
        m.aux[0] = 1;
        int r = rmi_doorbell(&m);
        if (r != RMI_OK) return r;
    }
    return RMI_OK;
}

/* ---------------------------------------------------------------- */
/* Dispatch                                                         */
/* ---------------------------------------------------------------- */

static int dispatch(rmi_space_t sp, const struct rmi_msg *m, const rmi_value_t *args, int nargs) {
    const char *name = m->name;

    /* A reload of the script (the kernel asks again when a load failed or
     * the space is re-imported). */
    if (strcmp(name, "@load") == 0) {
        int st = script_active_lang == RMI_LANG_NONE ? RMI_OK : script_servant_load(script_impl_path);
        return answer(sp, (uint32_t)m->aux[0], st, NULL, 0);
    }

    if (script_service_lang != RMI_LANG_NONE && sp == script_self_space) {
        for (int i = 0; services[i].name; i++) {
            if (strcmp(services[i].name, name) != 0) continue;
            rmi_value_t rets[RMI_MAX_RET];
            memset(rets, 0, sizeof(rets));
            int r = services[i].fn(args, nargs, rets, RMI_MAX_RET);
            if (r < 0) return answer(sp, (uint32_t)m->aux[0], r, NULL, 0);
            return answer(sp, (uint32_t)m->aux[0], RMI_OK, rets, r);
        }
    }

    int ref = script_export_find(sp, name);
    if (ref < 0) return answer(sp, (uint32_t)m->aux[0], RMI_ERR_NOIMPL, NULL, 0);

    rmi_value_t rets[RMI_MAX_RET];
    memset(rets, 0, sizeof(rets));
    int nret = 0;
    int r = script_active_lang == RMI_LANG_LUA ? script_lua_call(ref, args, nargs, rets, RMI_MAX_RET, &nret)
                                                : script_py_call(ref, args, nargs, rets, RMI_MAX_RET, &nret);
    if (r < 0) return answer(sp, (uint32_t)m->aux[0], r, NULL, 0);
    return answer(sp, (uint32_t)m->aux[0], RMI_OK, rets, nret);
}

int script_serve_space(rmi_space_t sp, uint32_t timeout_ms) {
    struct rmi_msg m;
    int r = script_recv(sp, timeout_ms, &m, io_buf, sizeof(io_buf));
    if (r == RMI_ERR_TIMEOUT) return 0;
    if (r != RMI_OK) return r < 0 ? r : -1;

    rmi_value_t args[RMI_MAX_ARGS];
    memset(args, 0, sizeof(args));
    int nargs = 0;
    if (rmi_wire_decode(io_buf, m.buf_len, args, RMI_MAX_ARGS, &nargs) != RMI_OK) nargs = 0;
    int dr = dispatch(sp, &m, args, nargs);
    for (int i = 0; i < nargs; i++) rmi_value_free(&args[i]);
    return dr == RMI_OK ? 1 : dr;
}

void script_pump(void) {
    if (script_active_lang == RMI_LANG_LUA) script_lua_pump();
    else if (script_active_lang == RMI_LANG_PYTHON) script_py_pump();
}

int script_servant_load(const char *path) {
    if (script_active_lang == RMI_LANG_LUA) return script_lua_load_script(path);
    if (script_active_lang == RMI_LANG_PYTHON) return script_py_load_script(path);
    return RMI_ERR_INVAL;
}

void script_serve_loop(rmi_space_t sp) {
    script_track_space(sp);
    for (;;) {
        int served = 0;
        int n = script_space_count();
        for (int i = 0; i < n; i++) {
            rmi_space_t s = script_space_at(i);
            if (!s) continue;
            /* The first space is the one the kernel calls us on; the others
             * only receive the calls to functions we exported into them. */
            int r = script_serve_space(s, i == 0 ? 20 : 0);
            if (r > 0) served = 1;
            else if (r < 0 && r != RMI_ERR_TIMEOUT) return;
        }
        script_pump();
        if (!served) rmi_sleep_ms(5);
    }
}
