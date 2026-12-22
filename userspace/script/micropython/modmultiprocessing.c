// SPDX-License-Identifier: MIT
// Copyright (c) 2026 korbolajnennikolaj

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <rmi/process.h>
#include <rmi/stream.h>

#include "py/runtime.h"
#include "py/objfun.h"
#include "py/mperrno.h"
#include "mp_luos.h"

#define WORKER_PATH "/rmi-script-servant"
#define ARGS_MAX (RMI_PROCESS_MAX_ARGS - 3)

#define PIPE_MAX (1024u * 1024u)
#define HANDSHAKE_NS 5000000000ULL
#define PIPE_MARKER 0xA5u

// A single one-way, child-to-parent pipe. Endpoints are established by
// Process.start before the child invokes the target, so the parent can
// close immediately and no unrelated stream offer can precede this one.
typedef struct connection_obj {
    mp_obj_base_t base;
    struct connection_obj *reader;
    int id;
    bool writing, closed, consumed;
} connection_obj_t;
static const mp_obj_type_t connection_type;

static connection_obj_t *connection_new(bool writing) {
    connection_obj_t *c = mp_obj_malloc_with_finaliser(connection_obj_t, &connection_type);
    c->reader = NULL;
    c->id = 0;
    c->writing = writing;
    c->closed = c->consumed = false;
    return c;
}

static void connection_close_internal(connection_obj_t *c, bool aborting) {
    if (!c || c->closed) return;
    c->closed = true;
    if (c->id) {
        if (!c->writing) rmi_stream_release(c->id);
        else if (aborting) rmi_stream_abort(c->id);
        else rmi_stream_finish(c->id);
        c->id = 0;
    }
}

static mp_obj_t connection_close(mp_obj_t obj) {
    connection_close_internal(MP_OBJ_TO_PTR(obj), false);
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_1(connection_close_obj, connection_close);

static void write_all(connection_obj_t *c, const uint8_t *buf, size_t n) {
    while (n) {
        uint32_t chunk = n > RMI_STREAM_CAPACITY ? RMI_STREAM_CAPACITY : n;
        int r = rmi_stream_write(c->id, buf, chunk);
        if (r == RMI_ERR_AGAIN) { sleep_ms(1); continue; }
        if (r <= 0) { connection_close_internal(c, true); mp_raise_OSError(MP_EPIPE); }
        buf += r; n -= r;
    }
}

static void read_all(connection_obj_t *c, uint8_t *buf, size_t n, bool header) {
    size_t off = 0;
    while (off < n) {
        uint32_t chunk = n - off > RMI_STREAM_CAPACITY ? RMI_STREAM_CAPACITY : n - off;
        int r = rmi_stream_read(c->id, buf + off, chunk);
        if (r == RMI_ERR_AGAIN) { sleep_ms(1); continue; }
        if (r == 0 && !off && header) mp_raise_type(&mp_type_EOFError);
        if (r <= 0) { connection_close_internal(c, true); mp_raise_OSError(MP_EIO); }
        off += r;
    }
}

static mp_obj_t connection_send_bytes(mp_obj_t obj, mp_obj_t data) {
    connection_obj_t *c = MP_OBJ_TO_PTR(obj);
    if (!c->writing || c->closed || !c->id) mp_raise_OSError(MP_EBADF);
    mp_buffer_info_t buf;
    mp_get_buffer_raise(data, &buf, MP_BUFFER_READ);
    if (buf.len > PIPE_MAX) mp_raise_ValueError(MP_ERROR_TEXT("pipe message too large"));
    uint32_t n = buf.len;
    uint8_t hdr[4] = { n, n >> 8, n >> 16, n >> 24 };
    write_all(c, hdr, sizeof(hdr));
    write_all(c, buf.buf, n);
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_2(connection_send_bytes_obj, connection_send_bytes);

static mp_obj_t connection_recv_bytes(size_t n_args, const mp_obj_t *args) {
    connection_obj_t *c = MP_OBJ_TO_PTR(args[0]);
    if (c->writing || c->closed || !c->id) mp_raise_OSError(MP_EBADF);
    mp_int_t max = n_args == 2 ? mp_obj_get_int(args[1]) : PIPE_MAX;
    if (max < 0) mp_raise_ValueError(MP_ERROR_TEXT("negative maximum length"));
    uint8_t hdr[4];
    read_all(c, hdr, sizeof(hdr), true);
    uint32_t len = (uint32_t)hdr[0] | ((uint32_t)hdr[1] << 8) | ((uint32_t)hdr[2] << 16) | ((uint32_t)hdr[3] << 24);
    if (len > PIPE_MAX || len > (mp_uint_t)max) { connection_close_internal(c, true); mp_raise_OSError(MP_EIO); }
    vstr_t v;
    // Allocate before consuming the frame body. On allocation failure the
    // connection can no longer be decoded, so close it before re-raising.
    nlr_buf_t nlr;
    if (nlr_push(&nlr) == 0) {
        vstr_init_len(&v, len);
        nlr_pop();
    } else {
        connection_close_internal(c, true);
        nlr_raise(nlr.ret_val);
    }
    read_all(c, (uint8_t *)v.buf, len, false);
    return mp_obj_new_bytes_from_vstr(&v);
}
static MP_DEFINE_CONST_FUN_OBJ_VAR_BETWEEN(connection_recv_bytes_obj, 1, 2, connection_recv_bytes);

static const mp_rom_map_elem_t connection_methods[] = {
    { MP_ROM_QSTR(MP_QSTR_send_bytes), MP_ROM_PTR(&connection_send_bytes_obj) },
    { MP_ROM_QSTR(MP_QSTR_recv_bytes), MP_ROM_PTR(&connection_recv_bytes_obj) },
    { MP_ROM_QSTR(MP_QSTR_close), MP_ROM_PTR(&connection_close_obj) },
    { MP_ROM_QSTR(MP_QSTR___del__), MP_ROM_PTR(&connection_close_obj) },
};
static MP_DEFINE_CONST_DICT(connection_methods_dict, connection_methods);
static MP_DEFINE_CONST_OBJ_TYPE(connection_type, MP_QSTR_Connection, MP_TYPE_FLAG_NONE,
    locals_dict, &connection_methods_dict);

static mp_obj_t make_pipe(size_t n_args, const mp_obj_t *args, mp_map_t *kw) {
    static const mp_arg_t allowed[] = {{ MP_QSTR_duplex, MP_ARG_BOOL, {.u_bool = true} }};
    mp_arg_val_t parsed[1];
    mp_arg_parse_all(n_args, args, kw, 1, allowed, parsed);
    if (parsed[0].u_bool) mp_raise_NotImplementedError(MP_ERROR_TEXT("only Pipe(duplex=False) is supported"));
    connection_obj_t *r = connection_new(false), *w = connection_new(true);
    w->reader = r;
    mp_obj_t ends[] = { MP_OBJ_FROM_PTR(r), MP_OBJ_FROM_PTR(w) };
    return mp_obj_new_tuple(2, ends);
}
static MP_DEFINE_CONST_FUN_OBJ_KW(make_pipe_obj, 0, make_pipe);

// Only importable top-level Python functions and scalar arguments are
// supported. The child imports the module in a fresh VM; no heap or
// function bytecode is copied or interpreted as source.
typedef struct {
    mp_obj_base_t base;
    mp_obj_t module, name, args;
    int pid, code;
    bool done;
} process_obj_t;

static mp_obj_t process_make_new(const mp_obj_type_t *type, size_t n_args, size_t n_kw, const mp_obj_t *args) {
    enum { ARG_target, ARG_args };
    static const mp_arg_t allowed[] = {
        { MP_QSTR_target, MP_ARG_REQUIRED | MP_ARG_OBJ, {.u_obj = MP_OBJ_NULL} },
        { MP_QSTR_args, MP_ARG_OBJ, {.u_obj = MP_OBJ_NULL} },
    };
    mp_arg_val_t parsed[MP_ARRAY_SIZE(allowed)];
    mp_arg_parse_all_kw_array(n_args, n_kw, args, MP_ARRAY_SIZE(allowed), allowed, parsed);
    mp_obj_t target = parsed[ARG_target].u_obj;
    if (mp_obj_get_type(target) != &mp_type_fun_bc) mp_raise_TypeError(MP_ERROR_TEXT("target must be an imported function"));
    mp_obj_fun_bc_t *fn = MP_OBJ_TO_PTR(target);
    mp_obj_t globals = MP_OBJ_FROM_PTR(fn->context->module.globals);
    mp_obj_t module = mp_obj_dict_get(globals, MP_OBJ_NEW_QSTR(MP_QSTR___name__));
    mp_obj_t name = MP_OBJ_NEW_QSTR(mp_obj_fun_bc_get_name(fn));
    if (strcmp(mp_obj_str_get_str(module), "__main__") == 0 || mp_obj_dict_get(globals, name) != target)
        mp_raise_ValueError(MP_ERROR_TEXT("target must be importable by module and name"));
    mp_obj_t packed = parsed[ARG_args].u_obj;
    if (packed == MP_OBJ_NULL) packed = mp_obj_new_tuple(0, NULL);
    size_t count;
    mp_obj_t *items;
    mp_obj_get_array(packed, &count, &items);
    if (count > ARGS_MAX) mp_raise_ValueError(MP_ERROR_TEXT("too many worker arguments"));
    process_obj_t *self = mp_obj_malloc(process_obj_t, type);
    self->module = module;
    self->name = name;
    self->args = mp_obj_new_tuple(count, items);
    self->pid = 0;
    self->code = 0;
    self->done = false;
    return MP_OBJ_FROM_PTR(self);
}

static mp_obj_t encode_arg(mp_obj_t obj, connection_obj_t **pipe) {
    char temp[32];
    if (mp_obj_get_type(obj) == &connection_type) {
        connection_obj_t *c = MP_OBJ_TO_PTR(obj);
        if (*pipe || !c->writing || !c->reader || c->closed || c->consumed || c->reader->closed || c->reader->id)
            mp_raise_ValueError(MP_ERROR_TEXT("one new child writer endpoint is supported"));
        int pid = rmi_process_self();
        if (pid <= 0) mp_raise_OSError(MP_EIO);
        *pipe = c;
        int n = snprintf(temp, sizeof(temp), "p%d", pid);
        return mp_obj_new_str(temp, n);
    }
    if (obj == mp_const_none) return mp_obj_new_str("n", 1);
    if (obj == mp_const_true) return mp_obj_new_str("b1", 2);
    if (obj == mp_const_false) return mp_obj_new_str("b0", 2);
    if (mp_obj_is_int(obj)) {
        int n = snprintf(temp, sizeof(temp), "i%lld", (long long)mp_obj_get_int(obj));
        return mp_obj_new_str(temp, n);
    }
    if (mp_obj_is_str(obj)) {
        size_t len;
        const char *s = mp_obj_str_get_data(obj, &len);
        if (len > 4096 || memchr(s, 0, len)) mp_raise_ValueError(MP_ERROR_TEXT("invalid worker string argument"));
        vstr_t v;
        vstr_init(&v, len + 1);
        vstr_add_char(&v, 's');
        vstr_add_strn(&v, s, len);
        return mp_obj_new_str_from_vstr(&v);
    }
    mp_raise_TypeError(MP_ERROR_TEXT("worker arguments must be int, str, bool or None"));
}

static mp_obj_t process_start(mp_obj_t self_in) {
    process_obj_t *self = MP_OBJ_TO_PTR(self_in);
    if (self->pid) mp_raise_ValueError(MP_ERROR_TEXT("process already started"));
    size_t count;
    mp_obj_t *items;
    mp_obj_get_array(self->args, &count, &items);
    mp_obj_t roots = mp_obj_new_list(0, NULL);
    connection_obj_t *pipe = NULL;
    for (size_t i = 0; i < count; ++i) mp_obj_list_append(roots, encode_arg(items[i], &pipe));
    mp_obj_get_array(roots, &count, &items);
    char *argv[RMI_PROCESS_MAX_ARGS + 1];
    argv[0] = "--python-worker";
    argv[1] = (char *)mp_obj_str_get_str(self->module);
    argv[2] = (char *)mp_obj_str_get_str(self->name);
    for (size_t i = 0; i < count; ++i) argv[i + 3] = (char *)mp_obj_str_get_str(items[i]);
    argv[count + 3] = NULL;
    int pid = rmi_process_spawn_options(WORKER_PATH, argv, NULL, NULL);
    if (pid < 0) mp_raise_OSError(errno);
    self->pid = pid;
    if (pipe) {
        pipe->consumed = true;
        connection_obj_t *reader = pipe->reader;
        uint64_t start = monotonic_ns();
        int r = RMI_ERR_AGAIN;
        while (monotonic_ns() - start < HANDSHAKE_NS) {
            if (!reader->id) {
                r = rmi_stream_accept(pid, 0);
                if (r > 0) reader->id = r;
                else if (r != RMI_ERR_AGAIN) break;
            }
            if (reader->id) {
                uint8_t marker = 0;
                r = rmi_stream_read(reader->id, &marker, 1);
                if (r == 1 && marker == PIPE_MARKER) { self->args = mp_const_none; return mp_const_none; }
                if (r != RMI_ERR_AGAIN) break;
            }
            int status;
            int waited = reader->id ? 0 : rmi_process_try_wait(pid, &status);
            if (waited > 0) {
                self->done = true;
                self->code = RMI_PROCESS_SIGNALED(status) ? -(status & 0xff) : status;
                break;
            }
            if (waited < 0) break;
            sleep_ms(1);
        }
        connection_close_internal(reader, true);
        if (!self->done) {
            rmi_process_kill(pid);
            int status;
            if (rmi_process_wait(pid, &status) > 0) {
                self->done = true;
                self->code = RMI_PROCESS_SIGNALED(status) ? -(status & 0xff) : status;
            }
        }
        mp_raise_OSError(MP_EIO);
    }
    self->args = mp_const_none;
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_1(process_start_obj, process_start);

static void poll_process(process_obj_t *p, bool block) {
    if (!p->pid || p->done) return;
    int status;
    int r = block ? rmi_process_wait(p->pid, &status) : rmi_process_try_wait(p->pid, &status);
    if (r < 0) mp_raise_OSError(errno);
    if (r > 0) {
        p->done = true;
        p->code = RMI_PROCESS_SIGNALED(status) ? -(status & 0xff) : status;
    }
}

static mp_obj_t process_join(size_t n_args, const mp_obj_t *args, mp_map_t *kw) {
    enum { ARG_timeout };
    static const mp_arg_t allowed[] = {{ MP_QSTR_timeout, MP_ARG_OBJ, {.u_obj = MP_OBJ_NULL} }};
    mp_arg_val_t parsed[1];
    mp_arg_parse_all(n_args - 1, args + 1, kw, 1, allowed, parsed);
    process_obj_t *p = MP_OBJ_TO_PTR(args[0]);
    if (!p->pid) mp_raise_ValueError(MP_ERROR_TEXT("process not started"));
    mp_obj_t timeout = parsed[ARG_timeout].u_obj;
    if (timeout == MP_OBJ_NULL || timeout == mp_const_none) poll_process(p, true);
    else {
        mp_float_t seconds = mp_obj_get_float(timeout);
        if (!(seconds >= 0) || seconds > 86400 * 365) mp_raise_ValueError(MP_ERROR_TEXT("invalid timeout"));
        uint64_t start = monotonic_ns(), limit = (uint64_t)(seconds * 1e9);
        do {
            poll_process(p, false);
            if (p->done || monotonic_ns() - start >= limit) break;
            sleep_ms(1);
        } while (true);
    }
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_KW(process_join_obj, 1, process_join);

static mp_obj_t process_alive(mp_obj_t self_in) {
    process_obj_t *p = MP_OBJ_TO_PTR(self_in);
    poll_process(p, false);
    return mp_obj_new_bool(p->pid && !p->done);
}
static MP_DEFINE_CONST_FUN_OBJ_1(process_alive_obj, process_alive);

static mp_obj_t process_kill(mp_obj_t self_in) {
    process_obj_t *p = MP_OBJ_TO_PTR(self_in);
    if (!p->pid) mp_raise_ValueError(MP_ERROR_TEXT("process not started"));
    poll_process(p, false);
    if (!p->done && rmi_process_kill(p->pid) < 0) {
        if (errno != ENOENT) mp_raise_OSError(errno);
        poll_process(p, false);
    }
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_1(process_kill_obj, process_kill);

static void process_attr(mp_obj_t self, qstr attr, mp_obj_t *dest) {
    if (dest[0] != MP_OBJ_NULL) return;
    process_obj_t *p = MP_OBJ_TO_PTR(self);
    if (attr == MP_QSTR_pid) dest[0] = p->pid ? mp_obj_new_int(p->pid) : mp_const_none;
    else if (attr == MP_QSTR_exitcode) {
        poll_process(p, false);
        dest[0] = p->done ? mp_obj_new_int(p->code) : mp_const_none;
    } else dest[1] = MP_OBJ_SENTINEL;
}

static const mp_rom_map_elem_t process_methods[] = {
    { MP_ROM_QSTR(MP_QSTR_start), MP_ROM_PTR(&process_start_obj) },
    { MP_ROM_QSTR(MP_QSTR_join), MP_ROM_PTR(&process_join_obj) },
    { MP_ROM_QSTR(MP_QSTR_is_alive), MP_ROM_PTR(&process_alive_obj) },
    { MP_ROM_QSTR(MP_QSTR_terminate), MP_ROM_PTR(&process_kill_obj) },
    { MP_ROM_QSTR(MP_QSTR_kill), MP_ROM_PTR(&process_kill_obj) },
};
static MP_DEFINE_CONST_DICT(process_methods_dict, process_methods);
static MP_DEFINE_CONST_OBJ_TYPE(process_type, MP_QSTR_Process, MP_TYPE_FLAG_NONE,
    make_new, process_make_new, attr, process_attr, locals_dict, &process_methods_dict);

static const mp_rom_map_elem_t globals[] = {
    { MP_ROM_QSTR(MP_QSTR___name__), MP_ROM_QSTR(MP_QSTR_multiprocessing) },
    { MP_ROM_QSTR(MP_QSTR_Process), MP_ROM_PTR(&process_type) },
    { MP_ROM_QSTR(MP_QSTR_Pipe), MP_ROM_PTR(&make_pipe_obj) },
};
static MP_DEFINE_CONST_DICT(globals_dict, globals);
const mp_obj_module_t mp_module_multiprocessing = { .base = { &mp_type_module }, .globals = (mp_obj_dict_t *)&globals_dict };
MP_REGISTER_MODULE(MP_QSTR_multiprocessing, mp_module_multiprocessing);

static mp_obj_t decode_arg(const char *s, connection_obj_t *volatile *pipe) {
    if (*s == 'p') {
        char *end;
        long pid = strtol(s + 1, &end, 10);
        if (*pipe || *end || pid <= 0 || pid > INT32_MAX) mp_raise_ValueError(MP_ERROR_TEXT("invalid pipe endpoint"));
        // The worker is spawned by the process named in this token, not
        // merely an arbitrary caller who knows a live PID.
        struct rmi_process_info self;
        int me = rmi_process_self();
        if (me <= 0 || rmi_process_info(me, &self) < 0 || self.ppid != pid) mp_raise_OSError(MP_EACCES);
        connection_obj_t *c = connection_new(true);
        *pipe = c;
        c->id = rmi_stream_create(pid);
        if (c->id <= 0) { c->id = 0; mp_raise_OSError(MP_EIO); }
        uint8_t marker = PIPE_MARKER;
        uint64_t start = monotonic_ns();
        int r;
        do {
            r = rmi_stream_write(c->id, &marker, 1);
            if (r == 1) return MP_OBJ_FROM_PTR(c);
            if (r != RMI_ERR_AGAIN) break;
            sleep_ms(1);
        } while (monotonic_ns() - start < HANDSHAKE_NS);
        connection_close_internal(c, true);
        mp_raise_OSError(MP_EIO);
    }
    if (!strcmp(s, "n")) return mp_const_none;
    if (!strcmp(s, "b0")) return mp_const_false;
    if (!strcmp(s, "b1")) return mp_const_true;
    if (*s == 's') return mp_obj_new_str(s + 1, strlen(s + 1));
    if (*s == 'i' && s[1]) {
        char *end;
        errno = 0;
        long val = strtol(s + 1, &end, 10);
        if (!*end && !errno) return mp_obj_new_int(val);
    }
    mp_raise_ValueError(MP_ERROR_TEXT("invalid worker argument"));
}

int mp_luos_worker(int argc, char **argv) {
    if (argc < 2 || argc > 2 + ARGS_MAX || mp_luos_init() != 0) return 2;
    mp_luos_bind_stack(__builtin_frame_address(0));
    nlr_buf_t nlr;
    int code = 0;
    connection_obj_t *volatile pipe = NULL;
    if (nlr_push(&nlr) == 0) {
        mp_obj_t args[ARGS_MAX];
        for (int i = 2; i < argc; ++i) args[i - 2] = decode_arg(argv[i], &pipe);
        mp_obj_t name = mp_obj_new_str(argv[1], strlen(argv[1]));
        mp_obj_t from = mp_obj_new_tuple(1, &name);
        mp_obj_t module = mp_import_name(qstr_from_str(argv[0]), from, MP_OBJ_NEW_SMALL_INT(0));
        mp_obj_t fn = mp_load_attr(module, qstr_from_str(argv[1]));
        mp_call_function_n_kw(fn, argc - 2, 0, args);
        nlr_pop();
    } else {
        mp_obj_print_exception(&mp_plat_print, MP_OBJ_FROM_PTR(nlr.ret_val));
        code = 1;
    }
    connection_close_internal(pipe, code != 0);
    mp_luos_deinit();
    return code;
}
