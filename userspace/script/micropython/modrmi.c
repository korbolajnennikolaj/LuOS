// modrmi.c — the MicroPython root library of RMI, ring-3 edition.
//
//   import rmi
//   vol = rmi.import_space(rmi.FILE, "/rmi/audio_server/audio_volume_controller.rmi")
//   vol.call("set_volume", 70)            # ring-3 C servant, started on first use
//   rmi.export("set_volume", lambda level: ..., "level:int -> int")
//
// The interpreter runs in ring 3 (userspace/script): every call below is
// one doorbell into the kernel.  A function the script exports is kept in
// a list that is registered as a GC root and called back by index by the
// RECV loop of the process (serve.c).  A .py file run from the shell is
// loaded into the same runtime, so rmi.export/subscribe/publish find a
// running script exactly as they do inside a servant.
//
// On top of the generic calls every kernel space has a typed module with
// the functions and variables of that space:
//
//   rmi.fs.write_file("/notes.txt", b"hello")   # helper: open, write, close
//   rmi.process.list()                           # rmi.<space>.<function>(...)
//   rmi.time.uptime_ms()                         # variables take no arguments
//   rmi.fs.O_CREAT | rmi.fs.O_WRONLY             # constants of the space
//
// The modules are described once in include/rmi_script_wraps.h, which the
// Lua library (userspace/script/lua/luos_rmi.c) is built from as well.

#include <string.h>

#include "py/lexer.h"
#include "py/parse.h"
#include "py/compile.h"
#include "py/nlr.h"
#include "py/runtime.h"
#include "py/objstr.h"
#include "py/objtuple.h"
#include "py/objlist.h"

/* the typed modules rmi.fs, rmi.process ... share their description
 * with the Lua library (userspace/script/lua/luos_rmi.c) */
#include "rmi_script_wraps.h"
#include "py/mphal.h"

#include <unistd.h>
#include "rmi.h"
#include "rmi_sys.h"
#include "script.h"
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
/* Runtime ops (the Python side of the ring-3 servant)              */
/* ---------------------------------------------------------------- */

int script_py_call(int ref, const rmi_value_t *args, int nargs, rmi_value_t *ret, int cap, int *nret) {
    /* the callback objects live on the stack of the thread that runs them */
    mp_luos_bind_thread();
    mp_obj_t fn = cb_item(ref);
    mp_obj_t a[RMI_MAX_ARGS];
    int n = nargs > RMI_MAX_ARGS ? RMI_MAX_ARGS : nargs;
    nlr_buf_t nlr;
    if (nlr_push(&nlr) != 0) {
        mp_obj_print_exception(&mp_plat_print, MP_OBJ_FROM_PTR(nlr.ret_val));
        if (nret) *nret = 0;
        return RMI_ERR_CALLBACK;
    }
    for (int i = 0; i < n; i++) a[i] = to_mp(&args[i]);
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

/* Runs the top level of a script servant in its own globals dict. The
 * functions it defines carry that dict, so no per-script state has to
 * be kept by the host. */
int script_py_load_script(const char *path) {
    /* a reload starts from a fresh interpreter, so nothing of the script
     * that was loaded before survives */
    mp_luos_deinit();
    script_export_clear_all();
    FILE *fp = fopen(path, "rb");
    if (!fp) return RMI_ERR_NOENT;
    fseek(fp, 0, SEEK_END);
    long size = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    if (size < 0 || size > (2 * 1024 * 1024)) {
        fclose(fp);
        return RMI_ERR_TOOBIG;
    }
    if (mp_luos_init() != 0) {
        fclose(fp);
        return RMI_ERR_NOMEM;
    }
    mp_luos_bind_thread();

    nlr_buf_t nlr;
    int r = RMI_OK;
    if (nlr_push(&nlr) == 0) {
        char *src = m_new(char, (size_t)size + 1);
        size_t got = fread(src, 1, (size_t)size, fp);
        fclose(fp);
        fp = NULL;
        src[got] = '\0';
        mp_obj_dict_t *g = mp_obj_new_dict(0);
        mp_obj_dict_store(MP_OBJ_FROM_PTR(g), MP_OBJ_NEW_QSTR(MP_QSTR___name__), mp_obj_new_str(path, strlen(path)));
        mp_lexer_t *lex = mp_lexer_new_from_str_len(qstr_from_strn(path, strlen(path)), src, got, 0);
        mp_parse_compile_execute(lex, MP_PARSE_FILE_INPUT, g, g);
        nlr_pop();
    } else {
        if (fp) fclose(fp);
        mp_obj_print_exception(&mp_plat_print, MP_OBJ_FROM_PTR(nlr.ret_val));
        r = RMI_ERR_CALLBACK;
    }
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
    if (!script_self_space) return mp_const_none;
    return mp_obj_new_int_from_uint((mp_uint_t)script_self_space);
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
    int access = n_args > 4 ? (int)mp_obj_get_int(args[4]) : 0;
    r = rmi_var(sp_arg(args[0]), mp_obj_str_get_str(args[1]), (rmi_type_t)type, &v, access);
    rmi_value_free(&v);
    if (r != RMI_OK) fail(r);
    return mp_const_true;
}

static mp_obj_t do_call(rmi_space_t sp, const char *fn, size_t count, const mp_obj_t *vals) {
    rmi_value_t a[RMI_MAX_ARGS], ret[RMI_MAX_RET];
    int nr = 0;
    if (count > RMI_MAX_ARGS) fail(RMI_ERR_TOOBIG);
    memset(ret, 0, sizeof(ret));
    for (size_t i = 0; i < count; i++) {
        int r = from_mp(vals[i], &a[i]);
        if (r != RMI_OK) fail(r);
    }
    /* a function this interpreter exported into the space is called
     * directly, so a script can use its own space without deadlocking */
    int ref = script_export_find(sp, fn);
    int r = ref >= 0 ? script_py_call(ref, a, (int)count, ret, RMI_MAX_RET, &nr)
                     : rmi_call(sp, fn, a, (int)count, ret, RMI_MAX_RET, &nr);
    for (size_t i = 0; i < count; i++) rmi_value_free(&a[i]);
    if (r < 0) {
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

static mp_obj_t rmi_py_call(size_t n_args, const mp_obj_t *args) {
    return do_call(sp_arg(args[0]), mp_obj_str_get_str(args[1]), n_args - 2, args + 2);
}

/* ---------------------------------------------------------------- */
/* Typed space modules: rmi.fs, rmi.process, rmi.time, ...           */
/* ---------------------------------------------------------------- */

/* The modules are described in include/rmi_script_wraps.h. rmi.<space>
 * is an object of rmi_space_type: reading an attribute looks the name up
 * and returns a function object bound to the space and the symbol.
 * Variables are zero-argument functions (rmi.mouse.x()); a function
 * without a result returns True. RMI errors raise RuntimeError like
 * every other rmi function. */

typedef struct {
    mp_obj_base_t base;
    const char *space;
} mp_obj_rmi_space_t;

typedef struct {
    mp_obj_base_t base;
    const char *space;
    const char *sym;
    uint8_t var;
} mp_obj_rmi_bound_t;

static rmi_space_t named_space(const char *name) {
    rmi_space_t sp = rmi_import(RMI_NAMED, name);
    if (!sp) fail(rmi_errno());
    return sp;
}

/* Call slot of rmi_bound_type (mp_call_fun_t): positional arguments only;
 * keyword arguments would follow them in `args` and are refused. */
static mp_obj_t rmi_bound_call(mp_obj_t self_in, size_t n_args, size_t n_kw, const mp_obj_t *args) {
    if (n_kw > 0) mp_raise_TypeError(MP_ERROR_TEXT("function doesn't take keyword arguments"));
    mp_obj_rmi_bound_t *self = MP_OBJ_TO_PTR(self_in);
    rmi_space_t sp = named_space(self->space);
    if (self->var) {
        if (n_args != 0) mp_raise_TypeError(MP_ERROR_TEXT("a variable takes no arguments"));
        rmi_value_t v;
        int r = rmi_get(sp, self->sym, &v);
        if (r != RMI_OK) fail(r);
        mp_obj_t out = to_mp(&v);
        rmi_value_free(&v);
        return out;
    }
    mp_obj_t out = do_call(sp, self->sym, n_args, args);
    return out == mp_const_none ? mp_const_true : out;
}

static MP_DEFINE_CONST_OBJ_TYPE(
    rmi_bound_type,
    MP_QSTR_rmi_function,
    MP_TYPE_FLAG_NONE,
    call, rmi_bound_call
    );

static mp_obj_t fs_open_file(rmi_space_t sp, const char *path, int flags) {
    mp_obj_t a[3] = {mp_obj_new_str(path, strlen(path)), MP_OBJ_NEW_SMALL_INT(flags), MP_OBJ_NEW_SMALL_INT(0644)};
    mp_obj_t fd = do_call(sp, "open", 3, a);
    if (!mp_obj_is_int(fd) || mp_obj_get_int(fd) < 0) mp_raise_msg_varg(&mp_type_OSError, MP_ERROR_TEXT("cannot open %s"), path);
    return fd;
}

/* fs.read caps data at 60000 bytes; a write also needs room for its
 * encoded fd, byte-string header and wire-list header inside 64 KiB. */
#define RMI_MP_FS_CHUNK 60000u

/* rmi.fs.read_file(path) -> bytes */
static mp_obj_t rmi_fs_read_file(mp_obj_t path_in) {
    const char *path = mp_obj_str_get_str(path_in);
    rmi_space_t sp = named_space("fs");
    mp_obj_t fd = fs_open_file(sp, path, 0 /* O_RDONLY */);
    mp_obj_t chunks = mp_obj_new_list(0, NULL);
    size_t total = 0;
    for (;;) {
        mp_obj_t a[2] = {fd, MP_OBJ_NEW_SMALL_INT(RMI_MP_FS_CHUNK)};
        mp_obj_t chunk = do_call(sp, "read", 2, a);
        if (!mp_obj_is_type(chunk, &mp_type_bytes)) {
            do_call(sp, "close", 1, &fd);
            mp_raise_msg(&mp_type_OSError, MP_ERROR_TEXT("read failed"));
        }
        mp_obj_list_append(chunks, chunk);
        size_t len = 0;
        (void)mp_obj_str_get_data(chunk, &len);
        if (len == 0) break;
        total += len;
    }
    do_call(sp, "close", 1, &fd);
    byte *buf = m_new(byte, total ? total : 1);
    mp_obj_list_t *l = (mp_obj_list_t *)MP_OBJ_TO_PTR(chunks);
    size_t off = 0;
    for (size_t i = 0; i < l->len; i++) {
        size_t len = 0;
        const char *d = mp_obj_str_get_data(l->items[i], &len);
        memcpy(buf + off, d, len);
        off += len;
    }
    mp_obj_t out = mp_obj_new_bytes(buf, off);
    m_free(buf);
    return out;
}

/* rmi.fs.write_file(path, data) -> bytes written */
static mp_obj_t rmi_fs_write_file(mp_obj_t path_in, mp_obj_t data_in) {
    const char *path = mp_obj_str_get_str(path_in);
    size_t len = 0;
    const char *data = mp_obj_str_get_data(data_in, &len);
    rmi_space_t sp = named_space("fs");
    mp_obj_t fd = fs_open_file(sp, path, 1 | 0100 | 01000 /* O_WRONLY | O_CREAT | O_TRUNC */);
    size_t off = 0;
    while (off < len) {
        size_t chunk = len - off > RMI_MP_FS_CHUNK ? RMI_MP_FS_CHUNK : len - off;
        mp_obj_t a[2] = {fd, mp_obj_new_bytes((const byte *)data + off, chunk)};
        mp_obj_t done = do_call(sp, "write", 2, a);
        mp_int_t wrote = mp_obj_is_int(done) ? mp_obj_get_int(done) : -1;
        if (wrote <= 0) break;
        off += (size_t)wrote;
    }
    do_call(sp, "close", 1, &fd);
    return MP_OBJ_NEW_SMALL_INT(off);
}

/* rmi.fs.listdir(path) -> list of names */
static mp_obj_t rmi_fs_listdir(mp_obj_t path_in) {
    rmi_space_t sp = named_space("fs");
    mp_obj_t text = do_call(sp, "list", 1, &path_in);
    size_t len = 0;
    const char *p = mp_obj_str_get_data(text, &len);
    mp_obj_t list = mp_obj_new_list(0, NULL);
    size_t start = 0;
    for (size_t i = 0; i <= len; i++) {
        if (i < len && p[i] != '\n') continue;
        if (i > start) mp_obj_list_append(list, mp_obj_new_str(p + start, i - start));
        start = i + 1;
    }
    return list;
}

/* Pack strings into the wire format of spawn_options. */
static mp_obj_t process_pack(mp_obj_t obj, size_t max) {
    if (obj == mp_const_none) return mp_obj_new_bytes(NULL, 0);
    if (mp_obj_is_str_or_bytes(obj)) {
        size_t len;
        const char *data = mp_obj_str_get_data(obj, &len);
        if (len > 16384) mp_raise_ValueError(MP_ERROR_TEXT("process argument blob too large"));
        return mp_obj_new_bytes((const byte *)data, len);
    }
    size_t n;
    mp_obj_t *items;
    mp_obj_get_array(obj, &n, &items);
    if (n > max) mp_raise_ValueError(MP_ERROR_TEXT("too many process arguments"));
    size_t total = 0;
    for (size_t i = 0; i < n; i++) {
        size_t len;
        const char *data = mp_obj_str_get_data(items[i], &len);
        if (memchr(data, 0, len) || len >= 16384 - total)
            mp_raise_ValueError(MP_ERROR_TEXT("invalid process argument"));
        total += len + 1;
    }
    byte *buf = m_new(byte, total ? total : 1);
    size_t off = 0;
    for (size_t i = 0; i < n; i++) {
        size_t len;
        const char *data = mp_obj_str_get_data(items[i], &len);
        memcpy(buf + off, data, len);
        off += len;
        buf[off++] = 0;
    }
    mp_obj_t packed = mp_obj_new_bytes(buf, total);
    m_free(buf);
    return packed;
}

static mp_obj_t process_env(mp_obj_t obj) {
    if (!mp_obj_is_type(obj, &mp_type_dict)) return process_pack(obj, 64);
    mp_obj_t entries = mp_obj_new_list(0, NULL);
    mp_obj_iter_buf_t iter_buf;
    mp_obj_t iter = mp_getiter(obj, &iter_buf);
    mp_obj_t key;
    while ((key = mp_iternext(iter)) != MP_OBJ_STOP_ITERATION) {
        size_t klen, vlen;
        const char *k = mp_obj_str_get_data(key, &klen);
        const char *v = mp_obj_str_get_data(mp_obj_dict_get(obj, key), &vlen);
        if (!klen || memchr(k, '=', klen) || memchr(k, 0, klen) || memchr(v, 0, vlen) ||
            klen >= 16384 || vlen >= 16384 || klen + vlen + 1 >= 16384)
            mp_raise_ValueError(MP_ERROR_TEXT("invalid environment variable"));
        char *buf = m_new(char, klen + vlen + 1);
        memcpy(buf, k, klen);
        buf[klen] = '=';
        memcpy(buf + klen + 1, v, vlen);
        mp_obj_list_append(entries, mp_obj_new_str(buf, klen + vlen + 1));
        m_free(buf);
    }
    return process_pack(entries, 64);
}

/* rmi.process.spawn(path[, args[, env[, cwd]]]) -> pid */
static mp_obj_t rmi_process_spawn(size_t n_args, const mp_obj_t *args) {
    mp_obj_t args_in = n_args > 1 ? args[1] : mp_const_none;
    mp_obj_t env_in = n_args > 2 ? args[2] : mp_const_none;
    mp_obj_t cwd = n_args > 3 && args[3] != mp_const_none ? args[3] : mp_obj_new_str("", 0);
    rmi_space_t sp = named_space("process");
    if (n_args <= 2 && mp_obj_is_str_or_bytes(args_in)) {
        mp_obj_t a[] = {args[0], process_pack(args_in, 62)};
        return do_call(sp, "spawn", 2, a);
    }
    mp_obj_t a[] = {args[0], process_pack(args_in, 62), process_env(env_in), cwd};
    return do_call(sp, "spawn_options", 4, a);
}

/* An argv list starts an ELF directly; no shell or inherited environment. */
static mp_obj_t subprocess_spawn_impl(size_t n_args, const mp_obj_t *pos, mp_map_t *kw, mp_obj_t *command) {
    enum { ARG_args, ARG_cwd, ARG_env };
    static const mp_arg_t allowed[] = {
        {MP_QSTR_args, MP_ARG_REQUIRED | MP_ARG_OBJ, {.u_obj = MP_OBJ_NULL}},
        {MP_QSTR_cwd, MP_ARG_KW_ONLY | MP_ARG_OBJ, {.u_obj = mp_const_none}},
        {MP_QSTR_env, MP_ARG_KW_ONLY | MP_ARG_OBJ, {.u_obj = mp_const_none}},
    };
    mp_arg_val_t args[MP_ARRAY_SIZE(allowed)];
    mp_arg_parse_all(n_args, pos, kw, MP_ARRAY_SIZE(allowed), allowed, args);
    size_t n;
    mp_obj_t *items;
    mp_obj_get_array(args[ARG_args].u_obj, &n, &items);
    if (!n) mp_raise_ValueError(MP_ERROR_TEXT("empty command"));
    if (command) *command = args[ARG_args].u_obj;
    mp_obj_t a[] = {
        items[0], mp_obj_new_tuple(n - 1, items + 1),
        args[ARG_env].u_obj, args[ARG_cwd].u_obj,
    };
    return rmi_process_spawn(4, a);
}

static mp_obj_t subprocess_spawn(size_t n_args, const mp_obj_t *pos, mp_map_t *kw) {
    return subprocess_spawn_impl(n_args, pos, kw, NULL);
}

static mp_obj_t subprocess_wait(mp_obj_t pid) {
    return do_call(named_space("process"), "wait", 1, &pid);
}

static mp_obj_t subprocess_poll(mp_obj_t pid) {
    mp_obj_t status = do_call(named_space("process"), "wait_try", 1, &pid);
    int val = mp_obj_get_int(status);
    if (val == -1) return mp_const_none;
    if (val == -2) mp_raise_OSError(2);
    return status;
}

static mp_obj_t subprocess_kill(mp_obj_t pid) {
    return do_call(named_space("process"), "kill", 1, &pid);
}

static mp_obj_t subprocess_returncode(mp_obj_t status) {
    int raw = mp_obj_get_int(status);
    return mp_obj_new_int((raw & 0x10000) ? -(raw & 0xffff) : raw);
}

typedef struct {
    mp_obj_base_t base;
    mp_obj_t args;
    mp_obj_t pid;
    mp_obj_t returncode;
} subprocess_child_t;

static mp_obj_t subprocess_child_wait(mp_obj_t self) {
    subprocess_child_t *p = MP_OBJ_TO_PTR(self);
    if (p->returncode == mp_const_none)
        p->returncode = subprocess_returncode(subprocess_wait(p->pid));
    return p->returncode;
}

static mp_obj_t subprocess_child_poll(mp_obj_t self) {
    subprocess_child_t *p = MP_OBJ_TO_PTR(self);
    if (p->returncode == mp_const_none) {
        mp_obj_t status = subprocess_poll(p->pid);
        if (status != mp_const_none) p->returncode = subprocess_returncode(status);
    }
    return p->returncode;
}

static mp_obj_t subprocess_child_kill(mp_obj_t self) {
    subprocess_child_t *p = MP_OBJ_TO_PTR(self);
    if (p->returncode == mp_const_none) subprocess_kill(p->pid);
    return mp_const_none;
}

static void subprocess_child_attr(mp_obj_t self, qstr attr, mp_obj_t *dest) {
    subprocess_child_t *p = MP_OBJ_TO_PTR(self);
    if (dest[0] != MP_OBJ_NULL) return;
    if (attr == MP_QSTR_pid) dest[0] = p->pid;
    else if (attr == MP_QSTR_args) dest[0] = p->args;
    else if (attr == MP_QSTR_returncode) dest[0] = p->returncode;
    else dest[1] = MP_OBJ_SENTINEL;
}

static MP_DEFINE_CONST_FUN_OBJ_1(subprocess_child_wait_obj, subprocess_child_wait);
static MP_DEFINE_CONST_FUN_OBJ_1(subprocess_child_poll_obj, subprocess_child_poll);
static MP_DEFINE_CONST_FUN_OBJ_1(subprocess_child_kill_obj, subprocess_child_kill);

static const mp_rom_map_elem_t subprocess_child_locals_table[] = {
    { MP_ROM_QSTR(MP_QSTR_wait), MP_ROM_PTR(&subprocess_child_wait_obj) },
    { MP_ROM_QSTR(MP_QSTR_poll), MP_ROM_PTR(&subprocess_child_poll_obj) },
    { MP_ROM_QSTR(MP_QSTR_kill), MP_ROM_PTR(&subprocess_child_kill_obj) },
};
static MP_DEFINE_CONST_DICT(subprocess_child_locals, subprocess_child_locals_table);

static mp_obj_t subprocess_popen_make_new(const mp_obj_type_t *type, size_t n_args, size_t n_kw, const mp_obj_t *args) {
    subprocess_child_t *p = mp_obj_malloc(subprocess_child_t, type);
    p->returncode = mp_const_none;
    mp_map_t kw;
    mp_map_init_fixed_table(&kw, n_kw, args + n_args);
    p->pid = subprocess_spawn_impl(n_args, args, &kw, &p->args);
    return MP_OBJ_FROM_PTR(p);
}

static MP_DEFINE_CONST_OBJ_TYPE(
    subprocess_popen_type, MP_QSTR_Popen, MP_TYPE_FLAG_NONE,
    make_new, subprocess_popen_make_new,
    attr, subprocess_child_attr,
    locals_dict, &subprocess_child_locals
);

static MP_DEFINE_CONST_OBJ_TYPE(
    subprocess_completed_type, MP_QSTR_CompletedProcess, MP_TYPE_FLAG_NONE,
    attr, subprocess_child_attr
);

static mp_obj_t subprocess_run(size_t n_args, const mp_obj_t *args, mp_map_t *kw) {
    subprocess_child_t *p = mp_obj_malloc(subprocess_child_t, &subprocess_completed_type);
    p->pid = subprocess_spawn_impl(n_args, args, kw, &p->args);
    p->returncode = subprocess_returncode(subprocess_wait(p->pid));
    return MP_OBJ_FROM_PTR(p);
}

static mp_obj_t subprocess_call(size_t n_args, const mp_obj_t *args, mp_map_t *kw) {
    subprocess_child_t *p = MP_OBJ_TO_PTR(subprocess_run(n_args, args, kw));
    return p->returncode;
}

static MP_DEFINE_CONST_FUN_OBJ_KW(subprocess_call_obj, 1, subprocess_call);

static MP_DEFINE_CONST_FUN_OBJ_KW(subprocess_spawn_obj, 1, subprocess_spawn);
static MP_DEFINE_CONST_FUN_OBJ_KW(subprocess_run_obj, 1, subprocess_run);
static MP_DEFINE_CONST_FUN_OBJ_1(subprocess_wait_obj, subprocess_wait);
static MP_DEFINE_CONST_FUN_OBJ_1(subprocess_poll_obj, subprocess_poll);
static MP_DEFINE_CONST_FUN_OBJ_1(subprocess_kill_obj, subprocess_kill);

static const mp_rom_map_elem_t subprocess_globals_table[] = {
    { MP_ROM_QSTR(MP_QSTR___name__), MP_ROM_QSTR(MP_QSTR_subprocess) },
    { MP_ROM_QSTR(MP_QSTR_spawn), MP_ROM_PTR(&subprocess_spawn_obj) },
    { MP_ROM_QSTR(MP_QSTR_Popen), MP_ROM_PTR(&subprocess_popen_type) },
    { MP_ROM_QSTR(MP_QSTR_CompletedProcess), MP_ROM_PTR(&subprocess_completed_type) },
    { MP_ROM_QSTR(MP_QSTR_call), MP_ROM_PTR(&subprocess_call_obj) },
    { MP_ROM_QSTR(MP_QSTR_run), MP_ROM_PTR(&subprocess_run_obj) },
    { MP_ROM_QSTR(MP_QSTR_wait), MP_ROM_PTR(&subprocess_wait_obj) },
    { MP_ROM_QSTR(MP_QSTR_poll), MP_ROM_PTR(&subprocess_poll_obj) },
    { MP_ROM_QSTR(MP_QSTR_kill), MP_ROM_PTR(&subprocess_kill_obj) },
};
static MP_DEFINE_CONST_DICT(subprocess_globals, subprocess_globals_table);
const mp_obj_module_t mp_module_subprocess = {
    .base = {&mp_type_module},
    .globals = (mp_obj_dict_t *)&subprocess_globals,
};
MP_REGISTER_MODULE(MP_QSTR_subprocess, mp_module_subprocess);

MP_DEFINE_CONST_FUN_OBJ_1(rmi_fs_read_file_obj, rmi_fs_read_file);
MP_DEFINE_CONST_FUN_OBJ_2(rmi_fs_write_file_obj, rmi_fs_write_file);
MP_DEFINE_CONST_FUN_OBJ_1(rmi_fs_listdir_obj, rmi_fs_listdir);
MP_DEFINE_CONST_FUN_OBJ_VAR_BETWEEN(rmi_process_spawn_obj, 1, 4, rmi_process_spawn);

/* Functions of the typed modules that do more than one call */
static const struct {
    const char *space;
    const char *name;
    mp_obj_t fun;
} rmi_extras[] = {
    {"fs", "read_file", MP_OBJ_FROM_PTR(&rmi_fs_read_file_obj)},
    {"fs", "write_file", MP_OBJ_FROM_PTR(&rmi_fs_write_file_obj)},
    {"fs", "listdir", MP_OBJ_FROM_PTR(&rmi_fs_listdir_obj)},
    {"process", "spawn", MP_OBJ_FROM_PTR(&rmi_process_spawn_obj)},
};

static void rmi_space_attr(mp_obj_t self_in, qstr attr, mp_obj_t *dest) {
    if (dest[0] != MP_OBJ_NULL) return; /* nothing can be stored into a space */
    mp_obj_rmi_space_t *self = MP_OBJ_TO_PTR(self_in);
    const char *name = mp_obj_str_get_str(MP_OBJ_NEW_QSTR(attr));
    for (const struct rmi_script_module *m = rmi_script_modules; m->space; m++) {
        if (strcmp(m->space, self->space) != 0) continue;
        for (const struct rmi_script_wrap *w = m->wraps; w->name; w++) {
            if (strcmp(w->name, name) != 0) continue;
            mp_obj_rmi_bound_t *o = m_new_obj(mp_obj_rmi_bound_t);
            o->base.type = &rmi_bound_type;
            o->space = m->space;
            o->sym = w->sym ? w->sym : w->name;
            o->var = w->var ? 1 : 0;
            dest[0] = MP_OBJ_FROM_PTR(o);
            return;
        }
    }
    for (size_t i = 0; i < sizeof(rmi_extras) / sizeof(rmi_extras[0]); i++) {
        if (strcmp(rmi_extras[i].space, self->space) == 0 && strcmp(rmi_extras[i].name, name) == 0) {
            dest[0] = rmi_extras[i].fun;
            return;
        }
    }
    for (const struct rmi_script_const *c = rmi_script_consts; c->space; c++) {
        if (strcmp(c->space, self->space) == 0 && strcmp(c->name, name) == 0) {
            dest[0] = mp_obj_new_int((mp_int_t)c->value);
            return;
        }
    }
}

static void rmi_space_print(const mp_print_t *print, mp_obj_t self_in, mp_print_kind_t kind) {
    (void)kind;
    mp_printf(print, "<rmi space %s>", ((mp_obj_rmi_space_t *)MP_OBJ_TO_PTR(self_in))->space);
}

static MP_DEFINE_CONST_OBJ_TYPE(
    rmi_space_type,
    MP_QSTR_rmi_space,
    MP_TYPE_FLAG_NONE,
    print, rmi_space_print,
    attr, rmi_space_attr
    );

#define RMI_SPACE_OBJ(nm) static const mp_obj_rmi_space_t rmi_space_##nm = {{&rmi_space_type}, #nm}
RMI_SPACE_OBJ(audio);
RMI_SPACE_OBJ(console);
RMI_SPACE_OBJ(display);
RMI_SPACE_OBJ(fs);
RMI_SPACE_OBJ(gpu);
RMI_SPACE_OBJ(kernel);
RMI_SPACE_OBJ(keyboard);
RMI_SPACE_OBJ(logger);
RMI_SPACE_OBJ(memory);
RMI_SPACE_OBJ(mouse);
RMI_SPACE_OBJ(pci);
RMI_SPACE_OBJ(power);
RMI_SPACE_OBJ(process);
RMI_SPACE_OBJ(scheduler);
RMI_SPACE_OBJ(service);
RMI_SPACE_OBJ(storage);
RMI_SPACE_OBJ(time);
RMI_SPACE_OBJ(usb);

/* rmi.export("name", fn[, sig]) or rmi.export(space, "name", fn[, sig]) */
static mp_obj_t rmi_py_export(size_t n_args, const mp_obj_t *args) {
    rmi_space_t sp;
    size_t name_at;
    if (mp_obj_is_str(args[0])) {
        sp = script_self_space;
        name_at = 0;
    } else {
        sp = sp_arg(args[0]);
        name_at = 1;
    }
    if (!sp) mp_raise_TypeError(MP_ERROR_TEXT("no space to export into"));
    const char *sig = n_args > name_at + 2 ? mp_obj_str_get_str(args[name_at + 2]) : NULL;
    const char *name = mp_obj_str_get_str(args[name_at]);
    int old = script_export_find(sp, name);
    int cb = old;
    if (cb > 0) {
        mp_obj_list_t *l = (mp_obj_list_t *)MP_OBJ_TO_PTR(cb_list());
        if (cb <= (int)l->len) l->items[cb - 1] = args[name_at + 1];
    } else {
        cb = cb_add(args[name_at + 1]);
    }
    int r = script_export_add(sp, name, cb);
    if (r == RMI_OK) {
        struct rmi_msg m;
        memset(&m, 0, sizeof(m));
        m.op = RMI_OP_EXPORT;
        m.ver = RMI_MSG_VERSION;
        m.space = sp;
        snprintf(m.name, sizeof(m.name), "%s", name);
        m.buf = (uint64_t)(uintptr_t)(sig ? sig : "");
        m.buf_len = (uint32_t)strlen(sig ? sig : "") + 1;
        m.buf_cap = m.buf_len;
        m.aux[0] = 1;
        r = rmi_doorbell(&m);
    }
    if (r != RMI_OK) {
        script_export_remove(sp, name);
        mp_obj_list_t *l = (mp_obj_list_t *)MP_OBJ_TO_PTR(cb_list());
        if (cb > 0 && cb <= (int)l->len) l->items[cb - 1] = mp_const_none;
        fail(r);
    }
    script_track_space(sp);
    return mp_const_true;
}

/* The subscription records of the interpreter: librmi calls on_event()
 * with the record as ctx, the record knows the callback index. */
#define MP_MAX_SUBS 32
struct py_sub {
    int used;
    int id;
    int ref;
    rmi_space_t sp;
    char event[RMI_NAME_MAX];
};
static struct py_sub py_subs[MP_MAX_SUBS];

/* Ends the subscriptions of the interpreter that is being closed: librmi
 * would otherwise keep calling on_event() for a runtime that is gone. */
void script_py_reset(void) {
    for (int i = 0; i < MP_MAX_SUBS; i++) {
        struct py_sub *s = &py_subs[i];
        if (!s->used) continue;
        if (s->id > 0) rmi_unsubscribe(s->sp, s->event, s->id);
        s->used = 0;
        s->id = 0;
        s->ref = 0;
    }
}

static void on_event(void *ctx, const rmi_value_t *args, int nargs) {
    struct py_sub *s = (struct py_sub *)ctx;
    if (!s || !s->used) return;
    script_py_call(s->ref, args, nargs, NULL, 0, NULL);
}

/* rmi.subscribe(space, "event", fn) -> subscription id */
static mp_obj_t rmi_py_subscribe(size_t n_args, const mp_obj_t *args) {
    (void)n_args;
    struct py_sub *s = NULL;
    for (int i = 0; i < MP_MAX_SUBS && !s; i++)
        if (!py_subs[i].used) s = &py_subs[i];
    if (!s) mp_raise_msg(&mp_type_RuntimeError, MP_ERROR_TEXT("too many subscriptions"));
    int cb = cb_add(args[2]);
    s->used = 1;
    s->ref = cb;
    s->id = 0;
    s->sp = sp_arg(args[0]);
    snprintf(s->event, sizeof(s->event), "%s", mp_obj_str_get_str(args[1]));
    int id = rmi_subscribe(s->sp, s->event, on_event, s);
    if (id < 0) {
        mp_obj_list_t *l = (mp_obj_list_t *)MP_OBJ_TO_PTR(cb_list());
        if (cb > 0 && cb <= (int)l->len) l->items[cb - 1] = mp_const_none;
        s->used = 0;
        fail(id);
    }
    s->id = id;
    return mp_obj_new_int_from_uint((mp_uint_t)id);
}

static mp_obj_t rmi_py_unsubscribe(size_t n_args, const mp_obj_t *args) {
    (void)n_args;
    rmi_space_t sp = sp_arg(args[0]);
    const char *event = mp_obj_str_get_str(args[1]);
    int id = (int)mp_obj_get_int(args[2]);
    int r = rmi_unsubscribe(sp, event, id);
    if (r != RMI_OK) fail(r);
    mp_obj_list_t *l = (mp_obj_list_t *)MP_OBJ_TO_PTR(cb_list());
    for (int i = 0; i < MP_MAX_SUBS; i++) {
        struct py_sub *s = &py_subs[i];
        if (!s->used || s->sp != sp) continue;
        if (id > 0 && s->id != id) continue;
        if (event[0] && strcmp(s->event, event) != 0) continue;
        if (s->ref > 0 && s->ref <= (int)l->len) l->items[s->ref - 1] = mp_const_none;
        s->used = 0;
        s->id = 0;
        s->ref = 0;
    }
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
    /* deliver the event to the subscribers of this process at once */
    rmi_poll(0);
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
    /* typed modules of the kernel spaces (see include/rmi_script_wraps.h) */
    {MP_ROM_QSTR(MP_QSTR_audio), MP_ROM_PTR(&rmi_space_audio)},
    {MP_ROM_QSTR(MP_QSTR_console), MP_ROM_PTR(&rmi_space_console)},
    {MP_ROM_QSTR(MP_QSTR_display), MP_ROM_PTR(&rmi_space_display)},
    {MP_ROM_QSTR(MP_QSTR_fs), MP_ROM_PTR(&rmi_space_fs)},
    {MP_ROM_QSTR(MP_QSTR_gpu), MP_ROM_PTR(&rmi_space_gpu)},
    {MP_ROM_QSTR(MP_QSTR_kernel), MP_ROM_PTR(&rmi_space_kernel)},
    {MP_ROM_QSTR(MP_QSTR_keyboard), MP_ROM_PTR(&rmi_space_keyboard)},
    {MP_ROM_QSTR(MP_QSTR_logger), MP_ROM_PTR(&rmi_space_logger)},
    {MP_ROM_QSTR(MP_QSTR_memory), MP_ROM_PTR(&rmi_space_memory)},
    {MP_ROM_QSTR(MP_QSTR_mouse), MP_ROM_PTR(&rmi_space_mouse)},
    {MP_ROM_QSTR(MP_QSTR_pci), MP_ROM_PTR(&rmi_space_pci)},
    {MP_ROM_QSTR(MP_QSTR_power), MP_ROM_PTR(&rmi_space_power)},
    {MP_ROM_QSTR(MP_QSTR_process), MP_ROM_PTR(&rmi_space_process)},
    {MP_ROM_QSTR(MP_QSTR_scheduler), MP_ROM_PTR(&rmi_space_scheduler)},
    {MP_ROM_QSTR(MP_QSTR_service), MP_ROM_PTR(&rmi_space_service)},
    {MP_ROM_QSTR(MP_QSTR_storage), MP_ROM_PTR(&rmi_space_storage)},
    {MP_ROM_QSTR(MP_QSTR_time), MP_ROM_PTR(&rmi_space_time)},
    {MP_ROM_QSTR(MP_QSTR_usb), MP_ROM_PTR(&rmi_space_usb)},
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

/* Delivers the events the kernel queued for this process. */
void script_py_pump(void) {
    rmi_poll(0);
}
