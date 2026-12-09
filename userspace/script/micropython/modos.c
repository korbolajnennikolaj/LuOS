// SPDX-License-Identifier: MIT
// Copyright (c) 2026 korbolajnennikolaj

// modos.c — the "os" module for MicroPython in ring 3.
//
// Directory and metadata operations go through the kernel fs space (the
// same mounted filesystem the shell's ls/cd/cat use), file removal and
// renaming through the POSIX layer of the RMI libc.  os.uname() is static
// system information and works without a filesystem.

#include <errno.h>
#include <string.h>
#include <unistd.h>

#include "py/obj.h"
#include "py/runtime.h"
#include "py/mperrno.h"
#include "kernel/kernel_info.h"
#include "rmi.h"
#include "script.h"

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
        default: return MP_EIO;
    }
}

static rmi_space_t fs_space(void) {
    static rmi_space_t sp;
    if (!sp) sp = rmi_import(RMI_NAMED, "fs");
    return sp;
}

static void raise_rmi(int r) {
    mp_raise_OSError(r == RMI_ERR_NOENT     ? MP_ENOENT
                     : r == RMI_ERR_ACCESS   ? MP_EACCES
                     : r == RMI_ERR_NOSPACE  ? MP_ENOSPC
                     : r == RMI_ERR_INVAL    ? MP_EINVAL
                                             : MP_EIO);
}

static void check_mounted(void) {
    if (!fs_space()) mp_raise_OSError(MP_ENODEV);
}

/* ---------------------------------------------------------------- */
/* uname                                                             */
/* ---------------------------------------------------------------- */

static mp_obj_t mod_os_uname(void) {
    mp_obj_t items[5] = {
        mp_obj_new_str("LuOS", 4),
        mp_obj_new_str("luos", 4),
        mp_obj_new_str(KERNEL_VERSION, strlen(KERNEL_VERSION)),
        mp_obj_new_str(MICROPY_VERSION_STRING, strlen(MICROPY_VERSION_STRING)),
        mp_obj_new_str("x86_64", 6),
    };
    return mp_obj_new_tuple(5, items);
}
static MP_DEFINE_CONST_FUN_OBJ_0(mod_os_uname_obj, mod_os_uname);

/* ---------------------------------------------------------------- */
/* working directory                                                 */
/* ---------------------------------------------------------------- */

static mp_obj_t mod_os_getcwd(void) {
    char buf[512];
    if (!getcwd(buf, sizeof(buf))) mp_raise_OSError(MP_EIO);
    return mp_obj_new_str(buf, strlen(buf));
}
static MP_DEFINE_CONST_FUN_OBJ_0(mod_os_getcwd_obj, mod_os_getcwd);

static mp_obj_t mod_os_chdir(mp_obj_t path_obj) {
    check_mounted();
    if (chdir(mp_obj_str_get_str(path_obj)) != 0) mp_raise_OSError(errno_to_mp(errno));
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_1(mod_os_chdir_obj, mod_os_chdir);

/* ---------------------------------------------------------------- */
/* directory listing and metadata                                    */
/* ---------------------------------------------------------------- */

/* Calls a function of the fs space and returns its string answer (or
 * NULL, with the RMI error raised). */
static char *fs_text(const char *fn, const char *path) {
    static char buf[60000];
    rmi_value_t a[1], ret[1];
    int nret = 0;
    memset(a, 0, sizeof(a));
    memset(ret, 0, sizeof(ret));
    a[0].type = RMI_STR;
    a[0].u.s = path;
    int r = rmi_call(fs_space(), fn, a, 1, ret, 1, &nret);
    if (r != RMI_OK) raise_rmi(r);
    if (nret < 1 || ret[0].type != RMI_STR || !ret[0].u.s) {
        rmi_value_free(&ret[0]);
        mp_raise_OSError(MP_EIO);
    }
    strncpy(buf, ret[0].u.s, sizeof(buf) - 1);
    buf[sizeof(buf) - 1] = '\0';
    rmi_value_free(&ret[0]);
    return buf;
}

static mp_obj_t mod_os_listdir(size_t n_args, const mp_obj_t *args) {
    check_mounted();
    const char *path = n_args >= 1 ? mp_obj_str_get_str(args[0]) : "/";
    const char *text = fs_text("list", path);
    mp_obj_t list = mp_obj_new_list(0, NULL);
    const char *p = text;
    while (*p) {
        const char *nl = strchr(p, '\n');
        size_t n = nl ? (size_t)(nl - p) : strlen(p);
        if (n) mp_obj_list_append(list, mp_obj_new_str(p, n));
        if (!nl) break;
        p = nl + 1;
    }
    return list;
}
static MP_DEFINE_CONST_FUN_OBJ_VAR_BETWEEN(mod_os_listdir_obj, 0, 1, mod_os_listdir);

static mp_obj_t mod_os_stat(mp_obj_t path_obj) {
    check_mounted();
    const char *text = fs_text("stat", mp_obj_str_get_str(path_obj));
    long long size = 0;
    unsigned mode = 0;
    int dir = 0;
    const char *p = strstr(text, "size=");
    if (p) size = strtol(p + 5, NULL, 10);
    p = strstr(text, "mode=");
    if (p) mode = (unsigned)strtol(p + 5, NULL, 8);
    p = strstr(text, "dir=");
    if (p) dir = (int)strtol(p + 4, NULL, 10);
    mp_obj_t items[10] = {
        mp_obj_new_int_from_uint((mp_uint_t)mode),
        mp_obj_new_int(0), mp_obj_new_int(0), mp_obj_new_int(1),
        mp_obj_new_int(0), mp_obj_new_int(0),
        mp_obj_new_int_from_uint((mp_uint_t)size),
        mp_obj_new_int(0), mp_obj_new_int(0), mp_obj_new_int(0),
    };
    (void)dir;
    return mp_obj_new_tuple(10, items);
}
static MP_DEFINE_CONST_FUN_OBJ_1(mod_os_stat_obj, mod_os_stat);

/* ---------------------------------------------------------------- */
/* remove / mkdir / rmdir / rename                                   */
/* ---------------------------------------------------------------- */

static mp_obj_t mod_os_remove(mp_obj_t path_obj) {
    check_mounted();
    if (unlink(mp_obj_str_get_str(path_obj)) != 0) mp_raise_OSError(errno_to_mp(errno));
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_1(mod_os_remove_obj, mod_os_remove);

static mp_obj_t mod_os_mkdir(mp_obj_t path_obj) {
    check_mounted();
    if (mkdir(mp_obj_str_get_str(path_obj), 0755) != 0) mp_raise_OSError(errno_to_mp(errno));
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_1(mod_os_mkdir_obj, mod_os_mkdir);

static mp_obj_t mod_os_rmdir(mp_obj_t path_obj) {
    check_mounted();
    if (rmdir(mp_obj_str_get_str(path_obj)) != 0) mp_raise_OSError(errno_to_mp(errno));
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_1(mod_os_rmdir_obj, mod_os_rmdir);

static mp_obj_t mod_os_rename(mp_obj_t from_obj, mp_obj_t to_obj) {
    check_mounted();
    if (rename(mp_obj_str_get_str(from_obj), mp_obj_str_get_str(to_obj)) != 0)
        mp_raise_OSError(errno_to_mp(errno));
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_2(mod_os_rename_obj, mod_os_rename);

/* ---------------------------------------------------------------- */
/* Module registration                                               */
/* ---------------------------------------------------------------- */

static const mp_rom_map_elem_t os_module_globals_table[] = {
    { MP_ROM_QSTR(MP_QSTR___name__), MP_ROM_QSTR(MP_QSTR_os) },

    { MP_ROM_QSTR(MP_QSTR_uname), MP_ROM_PTR(&mod_os_uname_obj) },
    { MP_ROM_QSTR(MP_QSTR_getcwd), MP_ROM_PTR(&mod_os_getcwd_obj) },
    { MP_ROM_QSTR(MP_QSTR_chdir), MP_ROM_PTR(&mod_os_chdir_obj) },

    { MP_ROM_QSTR(MP_QSTR_listdir), MP_ROM_PTR(&mod_os_listdir_obj) },
    { MP_ROM_QSTR(MP_QSTR_stat), MP_ROM_PTR(&mod_os_stat_obj) },
    { MP_ROM_QSTR(MP_QSTR_remove), MP_ROM_PTR(&mod_os_remove_obj) },
    { MP_ROM_QSTR(MP_QSTR_mkdir), MP_ROM_PTR(&mod_os_mkdir_obj) },
    { MP_ROM_QSTR(MP_QSTR_rmdir), MP_ROM_PTR(&mod_os_rmdir_obj) },
    { MP_ROM_QSTR(MP_QSTR_rename), MP_ROM_PTR(&mod_os_rename_obj) },
};
static MP_DEFINE_CONST_DICT(os_module_globals, os_module_globals_table);

const mp_obj_module_t mp_module_os = {
    .base = { &mp_type_module },
    .globals = (mp_obj_dict_t *)&os_module_globals,
};

MP_REGISTER_MODULE(MP_QSTR_os, mp_module_os);
