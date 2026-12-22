// SPDX-License-Identifier: MIT
// Copyright (c) 2026 korbolajnennikolaj

// main.c — MicroPython integration into the ring-3 script runtime.
//
// The embedding model mirrors the official micropython/ports/embed port:
// the runtime is started with a fresh heap for every command or session
// (mp_luos_init / mp_luos_deinit), so a script never sees the state of an
// earlier one.  In ring 3 the heap comes from the RMI libc (malloc), the
// clock from the time space and the console from fds 0/1/2.

#include <string.h>
#include "py/compile.h"
#include "py/runtime.h"
#include "py/repl.h"
#include "py/gc.h"
#include "py/stackctrl.h"
#include "py/builtin.h"
#include "py/mperrno.h"
#include "shared/runtime/pyexec.h"
#include "shared/runtime/gchelper.h"
#include "stdio.h"
#include "stdlib.h"
#include "mp_luos.h"
#include "mp_kernel.h"
#include "script.h"
#include "time.h"
#include <unistd.h>
#include <errno.h>
#include "rmi.h"

#define MP_LUOS_HEAP_SIZE (4 * 1024 * 1024)
#define MP_LUOS_STACK_LIMIT (256 * 1024)

static char *mp_heap = NULL;
static char *mp_stack_top_ptr = NULL;

uint64_t mp_kernel_uptime_ms(void) { return uptime_ms(); }

/* ---------------------------------------------------------------- */
/* Required MicroPython runtime hooks                                */
/* ---------------------------------------------------------------- */

void nlr_jump_fail(void *val) {
    (void)val;
    printf("[MPY] FATAL: Uncaught NLR exception!\n");
    abort();
}

void gc_collect(void) {
    gc_collect_start();
    gc_helper_collect_regs_and_stack();
    gc_collect_end();
}

mp_import_stat_t mp_import_stat(const char *path) {
    rmi_space_t fs = rmi_import(RMI_NAMED, "fs");
    if (!fs) return MP_IMPORT_STAT_NO_EXIST;
    rmi_value_t arg = { .type = RMI_STR, .u.s = path }, ret;
    int n = 0;
    if (rmi_call(fs, "stat", &arg, 1, &ret, 1, &n) != RMI_OK || n != 1 || ret.type != RMI_STR)
        return MP_IMPORT_STAT_NO_EXIST;
    bool dir = strstr(ret.u.s, " dir=1") != NULL;
    rmi_value_free(&ret);
    return dir ? MP_IMPORT_STAT_DIR : MP_IMPORT_STAT_FILE;
}

mp_lexer_t *mp_lexer_new_from_file(qstr filename) {
    int fd = open(qstr_str(filename), O_RDONLY);
    if (fd < 0) mp_raise_OSError(errno);
    long size = lseek(fd, 0, SEEK_END);
    if (size < 0 || size > 1024 * 1024 || lseek(fd, 0, SEEK_SET) < 0) {
        close(fd);
        mp_raise_OSError(MP_EIO);
    }
    char *buf = m_new_maybe(char, (size_t)size + 1);
    if (!buf) { close(fd); mp_raise_OSError(MP_ENOMEM); }
    size_t off = 0;
    while (off < (size_t)size) {
        long n = read(fd, buf + off, (size_t)size - off);
        if (n <= 0) { close(fd); m_del(char, buf, (size_t)size + 1); mp_raise_OSError(MP_EIO); }
        off += n;
    }
    close(fd);
    return mp_lexer_new_from_str_len(filename, buf, off, (size_t)size + 1);
}

/* ---------------------------------------------------------------- */
/* Initialization / deinitialization                                 */
/* ---------------------------------------------------------------- */

void mp_luos_bind_stack(void *here) {
    /* A nested entry (a callback into the running interpreter) leaves the
     * top where it is: the collection still has to see the frames of the
     * outer entry, and the top stays valid when the nested entry has
     * returned.  A new runtime starts with a cleared state, so the top is
     * written back on every entry. */
    if (!mp_stack_top_ptr || (char *)here > mp_stack_top_ptr) mp_stack_top_ptr = (char *)here;
    mp_stack_set_top(mp_stack_top_ptr);
    mp_stack_set_limit(MP_LUOS_STACK_LIMIT);
}

void mp_luos_bind_thread(void) {
    mp_luos_bind_stack(__builtin_frame_address(0));
}

int mp_luos_init(void) {
    if (mp_heap) return 0;

    char *heap = (char *)malloc(MP_LUOS_HEAP_SIZE);
    if (!heap) return -1;
    /* The block is reused memory: MicroPython starts on a zeroed heap and
     * a zeroed state, so nothing of an earlier runtime survives. */
    memset(heap, 0, MP_LUOS_HEAP_SIZE);
    memset(&mp_state_ctx, 0, sizeof(mp_state_ctx));
    mp_heap = heap;

    mp_luos_bind_stack(__builtin_frame_address(0));
    gc_init(mp_heap, mp_heap + MP_LUOS_HEAP_SIZE);

    mp_init();
    return 0;
}

void mp_luos_deinit(void) {
    char *heap = mp_heap;
    if (!heap) return;
    script_py_reset();
    mp_heap = NULL;
    gc_sweep_all();
    mp_deinit();
    free(heap);
}

/* ---------------------------------------------------------------- */
/* Code execution                                                    */
/* ---------------------------------------------------------------- */

int mp_luos_exec_str(const char *src) {
    if (!mp_heap) return -1;
    mp_luos_bind_stack(__builtin_frame_address(0));
    nlr_buf_t nlr;
    if (nlr_push(&nlr) == 0) {
        mp_lexer_t *lex = mp_lexer_new_from_str_len(MP_QSTR__lt_stdin_gt_, src, strlen(src), 0);
        qstr source_name = lex->source_name;
        mp_parse_tree_t parse_tree = mp_parse(lex, MP_PARSE_FILE_INPUT);
        mp_obj_t module_fun = mp_compile(&parse_tree, source_name, true);
        mp_call_function_0(module_fun);
        nlr_pop();
        return 0;
    } else {
        mp_obj_print_exception(&mp_plat_print, (mp_obj_t)nlr.ret_val);
        return -1;
    }
}

const char *mp_luos_version_string(void) {
    return MICROPY_VERSION_STRING;
}

void mp_luos_run_repl(void) {
    if (!mp_heap) return;
    mp_luos_bind_stack(__builtin_frame_address(0));
    printf("\nMicroPython REPL on LuOS\n");
    printf("Type \"import luos; luos.reboot()\" to test bridges.\n\n");

    for (;;) {
        if (pyexec_friendly_repl() != 0) break;
    }
}
