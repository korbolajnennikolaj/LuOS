// SPDX-License-Identifier: MIT
// Copyright (c) 2026 korbolajnennikolaj

// modfile.c — the built-in `file` object type for MicroPython in ring 3,
// and the global open() function that creates it.
//
// Files are the file descriptors of the process: the RMI libc turns
// open/read/write/lseek into calls on the kernel fs space, so Python's
// open("/some/path") reads and writes the same mounted filesystem the
// shell's cat/ls use.  If nothing is mounted, open() reports an ordinary
// OSError (ENODEV) instead of pretending a filesystem exists.
//
// File objects implement MicroPython's generic stream protocol
// (py/stream.h): read()/readline()/readlines()/write()/iteration/seek()/
// tell()/close()/context-manager support come from it; this file only
// provides the low-level callbacks that talk to the file descriptors.

#include <errno.h>
#include <unistd.h>

#include "py/obj.h"
#include "py/runtime.h"
#include "py/mperrno.h"
#include "py/stream.h"
#include "py/builtin.h"

static int errno_to_mp(int e) {
    switch (e) {
        case 0: return 0;
        case ENOENT: return MP_ENOENT;
        case EEXIST: return MP_EEXIST;
        case ENOTDIR: return MP_ENOTDIR;
        case EISDIR: return MP_EISDIR;
        case ENOSPC: return MP_ENOSPC;
        case EINVAL: return MP_EINVAL;
        case EPERM: return MP_EPERM;
        case ENOMEM: return MP_ENOMEM;
        case EIO: return MP_EIO;
        case ENODEV: return MP_ENODEV;
        case EBADF: return MP_EBADF;
        case EACCES: return MP_EACCES;
        default: return MP_EIO;
    }
}

typedef struct _mp_luos_file_obj_t {
    mp_obj_base_t base;
    int fd;
    bool open_flag;
} mp_luos_file_obj_t;

static const mp_obj_module_t mp_module_os;

static const mp_obj_type_t mp_type_luos_file;
static const mp_obj_type_t mp_type_luos_text_file;

static void file_obj_print(const mp_print_t *print, mp_obj_t self_in, mp_print_kind_t kind) {
    (void)kind;
    mp_luos_file_obj_t *self = MP_OBJ_TO_PTR(self_in);
    mp_printf(print, "<file %s>", self->open_flag ? "open" : "closed");
}

static mp_uint_t file_read(mp_obj_t self_in, void *buf, mp_uint_t size, int *errcode) {
    mp_luos_file_obj_t *self = MP_OBJ_TO_PTR(self_in);
    if (!self->open_flag) { *errcode = MP_EBADF; return MP_STREAM_ERROR; }
    long n = read(self->fd, buf, size);
    if (n < 0) { *errcode = errno_to_mp(errno); return MP_STREAM_ERROR; }
    return (mp_uint_t)n;
}

static mp_uint_t file_write(mp_obj_t self_in, const void *buf, mp_uint_t size, int *errcode) {
    mp_luos_file_obj_t *self = MP_OBJ_TO_PTR(self_in);
    if (!self->open_flag) { *errcode = MP_EBADF; return MP_STREAM_ERROR; }
    long n = write(self->fd, buf, size);
    if (n < 0) { *errcode = errno_to_mp(errno); return MP_STREAM_ERROR; }
    return (mp_uint_t)n;
}

static mp_uint_t file_ioctl(mp_obj_t self_in, mp_uint_t request, uintptr_t arg, int *errcode) {
    mp_luos_file_obj_t *self = MP_OBJ_TO_PTR(self_in);

    if (request == MP_STREAM_CLOSE) {
        if (self->open_flag) {
            close(self->fd);
            self->open_flag = false;
        }
        return 0;
    }

    if (!self->open_flag) { *errcode = MP_EBADF; return MP_STREAM_ERROR; }

    if (request == MP_STREAM_SEEK) {
        struct mp_stream_seek_t *s = (struct mp_stream_seek_t *)arg;
        int whence;
        switch (s->whence) {
            case MP_SEEK_SET: whence = SEEK_SET; break;
            case MP_SEEK_CUR: whence = SEEK_CUR; break;
            case MP_SEEK_END: whence = SEEK_END; break;
            default: *errcode = MP_EINVAL; return MP_STREAM_ERROR;
        }
        long pos = lseek(self->fd, (long)s->offset, whence);
        if (pos < 0) { *errcode = errno_to_mp(errno); return MP_STREAM_ERROR; }
        s->offset = (mp_off_t)pos;
        return 0;
    }

    if (request == MP_STREAM_FLUSH) {
        return 0; /* writes go straight to the filesystem */
    }

    *errcode = MP_EINVAL;
    return MP_STREAM_ERROR;
}

static mp_obj_t file_obj_close(mp_obj_t self_in) {
    int errcode = 0;
    file_ioctl(self_in, MP_STREAM_CLOSE, 0, &errcode);
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_1(file_obj_close_obj, file_obj_close);

static mp_obj_t file_obj___enter__(mp_obj_t self_in) {
    return self_in;
}
static MP_DEFINE_CONST_FUN_OBJ_1(file_obj___enter___obj, file_obj___enter__);

static mp_obj_t file_obj___exit__(size_t n_args, const mp_obj_t *args) {
    (void)n_args;
    return file_obj_close(args[0]);
}
static MP_DEFINE_CONST_FUN_OBJ_VAR_BETWEEN(file_obj___exit___obj, 4, 4, file_obj___exit__);

static const mp_rom_map_elem_t file_locals_dict_table[] = {
    { MP_ROM_QSTR(MP_QSTR_read), MP_ROM_PTR(&mp_stream_read_obj) },
    { MP_ROM_QSTR(MP_QSTR_readinto), MP_ROM_PTR(&mp_stream_readinto_obj) },
    { MP_ROM_QSTR(MP_QSTR_readline), MP_ROM_PTR(&mp_stream_unbuffered_readline_obj) },
    { MP_ROM_QSTR(MP_QSTR_readlines), MP_ROM_PTR(&mp_stream_unbuffered_readlines_obj) },
    { MP_ROM_QSTR(MP_QSTR_write), MP_ROM_PTR(&mp_stream_write_obj) },
    { MP_ROM_QSTR(MP_QSTR_seek), MP_ROM_PTR(&mp_stream_seek_obj) },
    { MP_ROM_QSTR(MP_QSTR_tell), MP_ROM_PTR(&mp_stream_tell_obj) },
    { MP_ROM_QSTR(MP_QSTR_flush), MP_ROM_PTR(&mp_stream_flush_obj) },
    { MP_ROM_QSTR(MP_QSTR_close), MP_ROM_PTR(&file_obj_close_obj) },
    { MP_ROM_QSTR(MP_QSTR___del__), MP_ROM_PTR(&file_obj_close_obj) },
    { MP_ROM_QSTR(MP_QSTR___enter__), MP_ROM_PTR(&file_obj___enter___obj) },
    { MP_ROM_QSTR(MP_QSTR___exit__), MP_ROM_PTR(&file_obj___exit___obj) },
};
static MP_DEFINE_CONST_DICT(file_locals_dict, file_locals_dict_table);

static const mp_stream_p_t file_stream_p = {
    .read = file_read,
    .write = file_write,
    .ioctl = file_ioctl,
    .is_text = false,
};

static MP_DEFINE_CONST_OBJ_TYPE(
    mp_type_luos_file,
    MP_QSTR_file,
    MP_TYPE_FLAG_ITER_IS_STREAM,
    print, file_obj_print,
    protocol, &file_stream_p,
    locals_dict, &file_locals_dict
    );

static const mp_stream_p_t text_file_stream_p = {
    .read = file_read,
    .write = file_write,
    .ioctl = file_ioctl,
    .is_text = true,
};

static MP_DEFINE_CONST_OBJ_TYPE(
    mp_type_luos_text_file,
    MP_QSTR_TextIOWrapper,
    MP_TYPE_FLAG_ITER_IS_STREAM,
    print, file_obj_print,
    protocol, &text_file_stream_p,
    locals_dict, &file_locals_dict
    );

/* open(path, mode='r') — the builtin `open()` of this port (see the
 * comment in the former kernel port: MICROPY_VFS is off, so py/builtins.c
 * expects the port to provide mp_builtin_open_obj). */
mp_obj_t mp_builtin_open(size_t n_args, const mp_obj_t *args, mp_map_t *kwargs) {
    enum { ARG_mode };
    static const mp_arg_t allowed_args[] = {
        { MP_QSTR_mode, MP_ARG_OBJ, {.u_obj = MP_OBJ_NEW_QSTR(MP_QSTR_r)} },
    };
    mp_arg_val_t parsed[MP_ARRAY_SIZE(allowed_args)];
    mp_arg_parse_all(n_args - 1, args + 1, kwargs,
                      MP_ARRAY_SIZE(allowed_args), allowed_args, parsed);

    const char *path = mp_obj_str_get_str(args[0]);
    const char *mode = mp_obj_str_get_str(parsed[ARG_mode].u_obj);

    bool binary = false, text = false, plus = false;
    int flags = 0;
    switch (mode[0]) {
        case 'r': flags = O_RDONLY; break;
        case 'w': flags = O_WRONLY | O_CREAT | O_TRUNC; break;
        case 'a': flags = O_WRONLY | O_CREAT | O_APPEND; break;
        case 'x': flags = O_WRONLY | O_CREAT | O_EXCL; break;
        default: mp_raise_ValueError(MP_ERROR_TEXT("invalid mode"));
    }
    for (const char *p = mode + 1; *p; ++p) {
        if (*p == 'b' && !binary && !text) binary = true;
        else if (*p == 't' && !text && !binary) text = true;
        else if (*p == '+' && !plus) plus = true;
        else mp_raise_ValueError(MP_ERROR_TEXT("invalid mode"));
    }
    if (plus) flags = (flags & ~3) | O_RDWR;

    const mp_obj_type_t *type = binary ? &mp_type_luos_file : &mp_type_luos_text_file;
    mp_luos_file_obj_t *o = mp_obj_malloc_with_finaliser(mp_luos_file_obj_t, type);
    o->open_flag = false;
    int fd = open(path, flags, 0644);
    if (fd < 0) mp_raise_OSError(errno_to_mp(errno));
    o->fd = fd;
    o->open_flag = true;

    if (flags & O_APPEND) lseek(fd, 0, SEEK_END);
    return MP_OBJ_FROM_PTR(o);
}
MP_DEFINE_CONST_FUN_OBJ_KW(mp_builtin_open_obj, 1, mp_builtin_open);
