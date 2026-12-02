// SPDX-License-Identifier: MIT
// Copyright (c) 2026 korbolajnennikolaj

// modrmi.c — the MicroPython root library of RMI.
//
//   import rmi
//   vol = rmi.import(rmi.FILE, "/rmi/audio_server/audio_volume_controller.rmi")
//   vol.call("set_volume", 70)            # ring-3 C servant, started on first use
//   rmi.export("set_volume", lambda level: ..., "level:int -> int")
//
// MicroPython is the singleton runtime of LuOS: one interpreter serves
// every Python script servant. The objects the kernel holds (exported
// functions, event subscribers) live in one list that is registered as
// a GC root; the runtime ops below hand them to the RMI core, which
// calls them back by index (callback id = position in the list + 1).
//
// The header src/components/RMI/rmi.h is shared with the kernel, so the
// C side of the API is identical here; only the object layer is new.

#include <string.h>

#include "py/lexer.h"
#include "py/parse.h"
#include "py/compile.h"
#include "py/nlr.h"
#include "py/runtime.h"
#include "py/objstr.h"
#include "py/objtuple.h"
#include "py/mphal.h"

#include "../../../src/components/RMI/rmi.h"
#include "../../../src/components/RMI/rmi_internal.h"
#include "mp_luos.h"

MP_REGISTER_ROOT_POINTER(mp_obj_t rmi_mp_callbacks);

static mp_obj_t cb_list(void) {
    if (MP_STATE_PORT(rmi_mp_callbacks) == MP_OBJ_NULL) {
        MP_STATE_PORT(rmi_mp_callbacks) = mp_obj_new_list(0, NULL);
    }
    return MP_STATE_PORT(rmi_mp_callbacks);
}

static mp_obj_t cb_item(int cb) {
    mp_obj_list_t *l = (mp_obj_list_t *)MP_OBJ_TO_PTR(cb_list());
    if (cb <= 0 || cb > (int)l->len) return mp_const_none;
    return l->items[cb - 1];
}

static int cb_add(mp_obj_t fn) {
    mp_obj_t list = cb_list();
    mp_obj_list_append(list, fn);
    return (int)((mp_obj_list_t *)MP_OBJ_TO_PTR(list))->len;
}

/* ---------------------------------------------------------------- */
/* Values                                                           */
/* ---------------------------------------------------------------- */

static mp_obj_t to_mp(const rmi_value_t *v) {
    switch (v->type) {
    case RMI_NIL: return mp_const_none;
    case RMI_BOOL: return v->u.i ? mp_const_true : mp_const_false;
    case RMI_INT: return mp_obj_new_int(v->u.i);
    case RMI_FLOAT:
#if MICROPY_PY_BUILTINS_FLOAT
        return mp_obj_new_float((mp_float_t)v->u.f);
#else
        return mp_obj_new_int((mp_int_t)v->u.f);
#endif
    case RMI_STR: return mp_obj_new_str(v->u.s, strlen(v->u.s));
    case RMI_BYTES: return mp_obj_new_bytes(v->u.b.data, v->u.b.len);
    default: return mp_const_none;
    }
}

static int from_mp(mp_obj_t o, rmi_value_t *v) {
    rmi_value_clear(v);
    if (o == mp_const_none) {
        v->type = RMI_NIL;
        return RMI_OK;
    }
    if (mp_obj_is_bool(o)) {
        v->type = RMI_BOOL;
        v->u.i = o == mp_const_true;
        return RMI_OK;
    }
    if (mp_obj_is_int(o)) {
        v->type = RMI_INT;
        v->u.i = mp_obj_get_int(o);
        return RMI_OK;
    }
#if MICROPY_PY_BUILTINS_FLOAT
    if (mp_obj_is_float(o)) {
        v->type = RMI_FLOAT;
        v->u.f = (double)mp_obj_get_float(o);
        return RMI_OK;
    }
#endif
    if (mp_obj_is_str_or_bytes(o)) {
        size_t len;
        const char *data = mp_obj_str_get_data(o, &len);
        if (mp_obj_is_type(o, &mp_type_bytes)) {
            v->type = RMI_BYTES;
            return rmi_value_set_bytes(v, data, (uint32_t)len);
        }
        v->type = RMI_STR;
        return rmi_value_set_str(v, data);
    }
    return RMI_ERR_INVAL;
}

/* ---------------------------------------------------------------- */
/* Runtime ops (the singleton MicroPython host)                     */
/* ---------------------------------------------------------------- */

static int mp_rt_call(struct rmi_host *h, int cb, const rmi_value_t *args, int nargs, rmi_value_t *ret, int cap,
                      int *nret) {
    (void)h;
    mp_obj_t fn = cb_item(cb);
    mp_obj_t a[RMI_MAX_ARGS];
    int n = nargs > RMI_MAX_ARGS ? RMI_MAX_ARGS : nargs;
    for (int i = 0; i < n; i++) a[i] = to_mp(&args[i]);

    nlr_buf_t nlr;
    if (nlr_push(&nlr) != 0) {
        mp_obj_print_exception(&mp_plat_print, MP_OBJ_FROM_PTR(nlr.ret_val));
        return RMI_ERR_CALLBACK;
    }
    mp_obj_t r = mp_call_function_n_kw(fn, (size_t)n, 0, a);
    nlr_pop();

    int cnt = 0;
    if (r != mp_const_none) {
        if (mp_obj_is_type(r, &mp_type_tuple)) {
            mp_obj_tuple_t *t = MP_OBJ_TO_PTR(r);
            for (size_t i = 0; i < t->len && cnt < cap; i++) {
                if (from_mp(t->items[i], &ret[cnt]) == RMI_OK) cnt++;
            }
        } else if (cap > 0 && from_mp(r, &ret[0]) == RMI_OK) {
            cnt = 1;
        }
    }
    if (nret) *nret = cnt;
    return cnt;
}

static int mp_rt_event(struct rmi_host *h, int cb, const rmi_value_t *args, int nargs) {
    rmi_value_t ret[RMI_MAX_RET];
    int n = 0;
    return mp_rt_call(h, cb, args, nargs, ret, 0, &n) < 0 ? RMI_ERR_CALLBACK : RMI_OK;
}

/* Runs the top level of a script servant in its own globals dict. The
 * functions it defines carry that dict, so no per-script state has to
 * be kept by the host. */
static int mp_rt_load(struct rmi_host *h, const char *path, const char *src, size_t len) {
    (void)h;
    mp_obj_dict_t *g = mp_obj_new_dict(0);
    mp_obj_dict_store(MP_OBJ_FROM_PTR(g), MP_OBJ_NEW_QSTR(MP_QSTR___name__), mp_obj_new_str(path, strlen(path)));

    nlr_buf_t nlr;
    if (nlr_push(&nlr) == 0) {
        mp_lexer_t *lex = mp_lexer_new_from_str_len(qstr_from_strn(path, strlen(path)), src, len, 0);
        mp_parse_compile_execute(lex, MP_PARSE_FILE_INPUT, g, g);
        nlr_pop();
        return RMI_OK;
    }
    mp_obj_print_exception(&mp_plat_print, MP_OBJ_FROM_PTR(nlr.ret_val));
    return RMI_ERR_CALLBACK;
}

static void mp_rt_release(struct rmi_host *h, int cb) {
    (void)h;
    mp_obj_list_t *l = (mp_obj_list_t *)MP_OBJ_TO_PTR(cb_list());
    if (cb > 0 && cb <= (int)l->len) l->items[cb - 1] = mp_const_none;
}

static const struct rmi_runtime_ops mp_rmi_ops = {
    "micropython",
    RMI_LANG_PYTHON,
    1, /* singleton: one interpreter for every Python servant */
    mp_rt_call,
    mp_rt_event,
    mp_rt_load,
    NULL, /* no unload: the interpreter is shared */
    mp_rt_release,
    NULL,
};

static void ensure_ops(void) {
    static int done;
    if (!done) {
        rmi_runtime_register(&mp_rmi_ops);
        done = 1;
    }
}

/* Registered as soon as MicroPython is up (mp_luos_init), not only when a
 * script says `import rmi`: a Lua script may call a Python servant before
 * any Python code has run, and the loader finds the runtime by language. */
void mp_rmi_runtime_register(void) {
    ensure_ops();
}

/* A .py file run from the shell (`run`, `python-file`) is an RMI script as
 * well: it executes inside the MicroPython runtime, so rmi.export/subscribe/
 * publish find a running host exactly as they do inside a servant. */
int mp_rmi_exec_script(const char *src) {
    ensure_ops();
    struct rmi_host *h = rmi_host_create("micropython");
    if (h) rmi_host_enter(h);
    int r = mp_luos_exec_str(src);
    if (h) rmi_host_leave(h);
    return r;
}

/* ---------------------------------------------------------------- */
/* Module functions                                                 */
/* ---------------------------------------------------------------- */

static void fail(int r) {
    mp_raise_msg_varg(&mp_type_RuntimeError, MP_ERROR_TEXT("%s (rmi error %d)"), rmi_strerror(r), r);
}

static rmi_space_t sp_arg(mp_obj_t o) {
    return (rmi_space_t)mp_obj_get_int_truncated(o);
}

static int kind_arg(mp_obj_t o) {
    if (!mp_obj_is_str(o)) return (int)mp_obj_get_int(o);
    const char *s = mp_obj_str_get_str(o);
    if (strcmp(s, "named") == 0) return RMI_NAMED;
    if (strcmp(s, "global") == 0) return RMI_GLOBAL;
    if (strcmp(s, "file") == 0) return RMI_FILE;
    mp_raise_ValueError(MP_ERROR_TEXT("kind must be 'named', 'global' or 'file'"));
}

static mp_obj_t rmi_py_import(size_t n_args, const mp_obj_t *args) {
    (void)n_args;
    ensure_ops();
    rmi_space_t sp = rmi_import((rmi_space_kind_t)kind_arg(args[0]), mp_obj_str_get_str(args[1]));
    if (!sp) fail(rmi_errno());
    return mp_obj_new_int_from_uint((mp_uint_t)sp);
}

static mp_obj_t rmi_py_list(size_t n_args, const mp_obj_t *args) {
    int kind = n_args > 0 ? kind_arg(args[0]) : 0;
    rmi_space_t hs[RMI_MAX_SPACES];
    int n = rmi_list((rmi_space_kind_t)kind, hs, RMI_MAX_SPACES);
    if (n < 0) fail(n);
    mp_obj_t out[RMI_MAX_SPACES];
    if (n > RMI_MAX_SPACES) n = RMI_MAX_SPACES;
    for (int i = 0; i < n; i++) out[i] = mp_obj_new_int_from_uint((mp_uint_t)hs[i]);
    return mp_obj_new_list((size_t)n, out);
}

static mp_obj_t rmi_py_self(void) {
    struct rmi_host *h = rmi_host_current();
    if (!h || !h->self_space) return mp_const_none;
    return mp_obj_new_int_from_uint((mp_uint_t)h->self_space);
}

static mp_obj_t rmi_py_get(size_t n_args, const mp_obj_t *args) {
    (void)n_args;
    rmi_value_t v;
    int r = rmi_get(sp_arg(args[0]), mp_obj_str_get_str(args[1]), &v);
    if (r != RMI_OK) fail(r);
    mp_obj_t out = to_mp(&v);
    rmi_value_free(&v);
    return out;
}

static mp_obj_t rmi_py_set(size_t n_args, const mp_obj_t *args) {
    (void)n_args;
    rmi_value_t v;
    int r = from_mp(args[2], &v);
    if (r == RMI_OK) r = rmi_set(sp_arg(args[0]), mp_obj_str_get_str(args[1]), &v);
    rmi_value_free(&v);
    if (r != RMI_OK) fail(r);
    return mp_const_none;
}

/* rmi.var(space, name, type, init, access) */
static mp_obj_t rmi_py_var(size_t n_args, const mp_obj_t *args) {
    /* the type comes as a name ("int") or as a module constant (rmi.INT) */
    int type = mp_obj_is_str(args[2]) ? rmi_value_type_from_name(mp_obj_str_get_str(args[2]))
                                      : (int)mp_obj_get_int(args[2]);
    rmi_value_t v;
    int r = from_mp(args[3], &v);
    if (r != RMI_OK) {
        rmi_value_free(&v);
        fail(r);
    }
    int access = n_args > 4 ? (int)mp_obj_get_int(args[4]) : RMI_ACCESS_PUBLIC_RW;
    r = rmi_var(sp_arg(args[0]), mp_obj_str_get_str(args[1]), (rmi_type_t)type, &v, access);
    rmi_value_free(&v);
    if (r != RMI_OK) fail(r);
    return mp_const_true;
}

static mp_obj_t rmi_py_call(size_t n_args, const mp_obj_t *args) {
    ensure_ops();
    rmi_space_t sp = sp_arg(args[0]);
    const char *fn = mp_obj_str_get_str(args[1]);
    rmi_value_t a[RMI_MAX_ARGS], ret[RMI_MAX_RET];
    int count = (int)n_args - 2, nr = 0;
    if (count > RMI_MAX_ARGS) count = RMI_MAX_ARGS;
    memset(ret, 0, sizeof(ret));
    for (int i = 0; i < count; i++) {
        int r = from_mp(args[2 + i], &a[i]);
        if (r != RMI_OK) fail(r);
    }
    int r = rmi_call(sp, fn, a, count, ret, RMI_MAX_RET, &nr);
    for (int i = 0; i < count; i++) rmi_value_free(&a[i]);
    if (r != RMI_OK) {
        for (int i = 0; i < nr; i++) rmi_value_free(&ret[i]);
        fail(r);
    }
    mp_obj_t out[RMI_MAX_RET];
    for (int i = 0; i < nr; i++) out[i] = to_mp(&ret[i]);
    for (int i = 0; i < nr; i++) rmi_value_free(&ret[i]);
    if (nr == 0) return mp_const_none;
    if (nr == 1) return out[0];
    return mp_obj_new_tuple((size_t)nr, out);
}

static void script_host(void) {
    ensure_ops();
    if (!rmi_host_current()) mp_raise_TypeError(MP_ERROR_TEXT("rmi.export/subscribe need a running rmi script"));
}

/* rmi.export("name", fn[, sig]) or rmi.export(space, "name", fn[, sig]) */
static mp_obj_t rmi_py_export(size_t n_args, const mp_obj_t *args) {
    script_host();
    struct rmi_host *h = rmi_host_current();
    rmi_space_t sp;
    size_t name_at;
    if (mp_obj_is_str(args[0])) {
        sp = h->self_space;
        name_at = 0;
    } else {
        sp = sp_arg(args[0]);
        name_at = 1;
    }
    if (!sp) mp_raise_TypeError(MP_ERROR_TEXT("no space to export into"));
    const char *sig = n_args > name_at + 2 ? mp_obj_str_get_str(args[name_at + 2]) : NULL;
    int cb = cb_add(args[name_at + 1]);
    int r = rmi_export_script(sp, mp_obj_str_get_str(args[name_at]), h, cb, sig);
    if (r != RMI_OK) {
        mp_rt_release(h, cb);
        fail(r);
    }
    return mp_const_true;
}

/* rmi.subscribe(space, "event", fn) -> subscription id */
static mp_obj_t rmi_py_subscribe(size_t n_args, const mp_obj_t *args) {
    (void)n_args;
    script_host();
    struct rmi_host *h = rmi_host_current();
    int cb = cb_add(args[2]);
    int id = rmi_subscribe_script(sp_arg(args[0]), mp_obj_str_get_str(args[1]), h, cb);
    if (id < 0) {
        mp_rt_release(h, cb);
        fail(id);
    }
    return mp_obj_new_int_from_uint((mp_uint_t)id);
}

static mp_obj_t rmi_py_unsubscribe(size_t n_args, const mp_obj_t *args) {
    (void)n_args;
    int r = rmi_unsubscribe(sp_arg(args[0]), mp_obj_str_get_str(args[1]), (int)mp_obj_get_int(args[2]));
    if (r != RMI_OK) fail(r);
    return mp_const_true;
}

static mp_obj_t rmi_py_publish(size_t n_args, const mp_obj_t *args) {
    rmi_value_t a[RMI_MAX_ARGS];
    int count = (int)n_args - 2;
    if (count > RMI_MAX_ARGS) count = RMI_MAX_ARGS;
    for (int i = 0; i < count; i++) {
        int r = from_mp(args[2 + i], &a[i]);
        if (r != RMI_OK) fail(r);
    }
    int r = rmi_publish(sp_arg(args[0]), mp_obj_str_get_str(args[1]), a, count);
    for (int i = 0; i < count; i++) rmi_value_free(&a[i]);
    if (r != RMI_OK) fail(r);
    return mp_const_true;
}

static mp_obj_t rmi_py_poll(size_t n_args, const mp_obj_t *args) {
    int n = rmi_poll(n_args > 0 ? (uint32_t)mp_obj_get_int(args[0]) : 0);
    if (n < 0) fail(n);
    return mp_obj_new_int(n);
}

static mp_obj_t rmi_py_version(void) {
    return mp_obj_new_str(rmi_version(), strlen(rmi_version()));
}

static MP_DEFINE_CONST_FUN_OBJ_VAR_BETWEEN(rmi_import_obj, 2, 2, rmi_py_import);
static MP_DEFINE_CONST_FUN_OBJ_VAR_BETWEEN(rmi_list_obj, 0, 1, rmi_py_list);
static MP_DEFINE_CONST_FUN_OBJ_0(rmi_self_obj, rmi_py_self);
static MP_DEFINE_CONST_FUN_OBJ_VAR_BETWEEN(rmi_get_obj, 2, 2, rmi_py_get);
static MP_DEFINE_CONST_FUN_OBJ_VAR_BETWEEN(rmi_set_obj, 3, 3, rmi_py_set);
static MP_DEFINE_CONST_FUN_OBJ_VAR_BETWEEN(rmi_var_obj, 4, 5, rmi_py_var);
static MP_DEFINE_CONST_FUN_OBJ_VAR(rmi_call_obj, 2, rmi_py_call);
static MP_DEFINE_CONST_FUN_OBJ_VAR_BETWEEN(rmi_export_obj, 2, 4, rmi_py_export);
static MP_DEFINE_CONST_FUN_OBJ_VAR_BETWEEN(rmi_subscribe_obj, 3, 3, rmi_py_subscribe);
static MP_DEFINE_CONST_FUN_OBJ_VAR_BETWEEN(rmi_unsubscribe_obj, 3, 3, rmi_py_unsubscribe);
static MP_DEFINE_CONST_FUN_OBJ_VAR(rmi_publish_obj, 2, rmi_py_publish);
static MP_DEFINE_CONST_FUN_OBJ_VAR_BETWEEN(rmi_poll_obj, 0, 1, rmi_py_poll);
static MP_DEFINE_CONST_FUN_OBJ_0(rmi_version_obj, rmi_py_version);

static const mp_rom_map_elem_t rmi_module_globals_table[] = {
    {MP_ROM_QSTR(MP_QSTR___name__), MP_ROM_QSTR(MP_QSTR_rmi)},
    /* `import` is a keyword of the language, so `rmi.import(...)` is a
     * syntax error: import_space() is the name to use in scripts; the short
     * one stays reachable through getattr(rmi, "import") */
    {MP_ROM_QSTR(MP_QSTR_import_space), MP_ROM_PTR(&rmi_import_obj)},
    {MP_ROM_QSTR(MP_QSTR_import), MP_ROM_PTR(&rmi_import_obj)},
    {MP_ROM_QSTR(MP_QSTR_list), MP_ROM_PTR(&rmi_list_obj)},
    {MP_ROM_QSTR(MP_QSTR_self), MP_ROM_PTR(&rmi_self_obj)},
    {MP_ROM_QSTR(MP_QSTR_get), MP_ROM_PTR(&rmi_get_obj)},
    {MP_ROM_QSTR(MP_QSTR_set), MP_ROM_PTR(&rmi_set_obj)},
    {MP_ROM_QSTR(MP_QSTR_var), MP_ROM_PTR(&rmi_var_obj)},
    {MP_ROM_QSTR(MP_QSTR_call), MP_ROM_PTR(&rmi_call_obj)},
    {MP_ROM_QSTR(MP_QSTR_export), MP_ROM_PTR(&rmi_export_obj)},
    {MP_ROM_QSTR(MP_QSTR_subscribe), MP_ROM_PTR(&rmi_subscribe_obj)},
    {MP_ROM_QSTR(MP_QSTR_unsubscribe), MP_ROM_PTR(&rmi_unsubscribe_obj)},
    {MP_ROM_QSTR(MP_QSTR_publish), MP_ROM_PTR(&rmi_publish_obj)},
    {MP_ROM_QSTR(MP_QSTR_poll), MP_ROM_PTR(&rmi_poll_obj)},
    {MP_ROM_QSTR(MP_QSTR_version), MP_ROM_PTR(&rmi_version_obj)},
    {MP_ROM_QSTR(MP_QSTR_NAMED), MP_ROM_INT(RMI_NAMED)},
    {MP_ROM_QSTR(MP_QSTR_GLOBAL), MP_ROM_INT(RMI_GLOBAL)},
    {MP_ROM_QSTR(MP_QSTR_FILE), MP_ROM_INT(RMI_FILE)},
    {MP_ROM_QSTR(MP_QSTR_NIL), MP_ROM_INT(RMI_NIL)},
    {MP_ROM_QSTR(MP_QSTR_BOOL), MP_ROM_INT(RMI_BOOL)},
    {MP_ROM_QSTR(MP_QSTR_INT), MP_ROM_INT(RMI_INT)},
    {MP_ROM_QSTR(MP_QSTR_FLOAT), MP_ROM_INT(RMI_FLOAT)},
    {MP_ROM_QSTR(MP_QSTR_STR), MP_ROM_INT(RMI_STR)},
    {MP_ROM_QSTR(MP_QSTR_BYTES), MP_ROM_INT(RMI_BYTES)},
    {MP_ROM_QSTR(MP_QSTR_PRIVATE), MP_ROM_INT(RMI_ACCESS_PRIVATE)},
    {MP_ROM_QSTR(MP_QSTR_PUBLIC_READ), MP_ROM_INT(RMI_ACCESS_PUBLIC_READ)},
    {MP_ROM_QSTR(MP_QSTR_PUBLIC_WRITE), MP_ROM_INT(RMI_ACCESS_PUBLIC_WRITE)},
    {MP_ROM_QSTR(MP_QSTR_PUBLIC_RW), MP_ROM_INT(RMI_ACCESS_PUBLIC_RW)},
};
static MP_DEFINE_CONST_DICT(rmi_module_globals, rmi_module_globals_table);

const mp_obj_module_t rmi_user_module = {
    .base = { &mp_type_module },
    .globals = (mp_obj_dict_t *)&rmi_module_globals,
};

MP_REGISTER_MODULE(MP_QSTR_rmi, rmi_user_module);
