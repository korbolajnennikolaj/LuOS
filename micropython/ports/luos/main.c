// SPDX-License-Identifier: MIT
// Copyright (c) 2026 korbolajnennikolaj

// main.c — MicroPython integration into the LuOS Kernel.
// The embedding model mirrors the official micropython/ports/embed port
// (see ports/embed/port/embed_util.c), with one difference: the runtime is
// not kept for the whole kernel uptime. mp_luos_init starts it with a
// fresh heap and mp_luos_deinit frees it again, so the shell starts one
// runtime per command or REPL session (mp_luos_exec_str, mp_rmi_exec_script)
// and a script never sees the state of an earlier one. The "friendly" REPL
// of the embed port (mp_luos_run_repl) is kept for API completeness.

#include <string.h>
#include "py/compile.h"
#include "py/runtime.h"
#include "py/repl.h"
#include "py/gc.h"
#include "py/stackctrl.h"
#include "py/builtin.h"
#include "py/mperrno.h"
#include "shared/runtime/pyexec.h"
#include "stdio.h"
#include "mp_luos.h"
#include "mp_kernel.h"
#include "components/Memory/heap.h" // For kmalloc
#include "components/drivers.h"
#include "drivers/Timer/timer.h"
#include "drivers/Timer/tsc_driver.h"
#include "kernel/scheduler/scheduler.h"

#define MP_LUOS_HEAP_SIZE (1024 * 1024)

static char *mp_heap = NULL;
static char *mp_stack_top_ptr = NULL;

uint64_t mp_kernel_uptime_ms(void) {
    struct tsc_driver *tsc = get_self_driver(TIMER_DRIVER, TSC_TIMER);
    return tsc && tsc->get_tsc_uptime_ms ? tsc->get_tsc_uptime_ms() : 0;
}

// ----------------------------------------------------------------------
// Required MicroPython runtime hooks
// ----------------------------------------------------------------------

void nlr_jump_fail(void *val) {
    (void)val;
    printf("[MPY] FATAL: Uncaught NLR exception!\n");
    while (1) asm volatile("hlt");
}

void gc_collect(void) {
    gc_collect_start();
    // Conservatively scan the kernel stack between the current SP and
    // the saved stack top (mp_stack_top_ptr, see mp_luos_init).
    void *dummy;
    gc_collect_root((void **)&dummy, ((mp_uint_t)mp_stack_top_ptr - (mp_uint_t)&dummy) / sizeof(mp_uint_t));
    gc_collect_end();
}

// No filesystem — there are no imports from disk.
mp_import_stat_t mp_import_stat(const char *path) {
    (void)path;
    return MP_IMPORT_STAT_NO_EXIST;
}

// builtin open() is implemented in modfile.c, backed by the kernel's
// rootfs mount (see kernel/rootfs.h) — real disk I/O, not a stub. Only
// module *imports* from disk stay unsupported (mp_import_stat() above).

#if !(MICROPY_READER_POSIX || MICROPY_READER_VFS)
// py/builtinimport.c and py/builtinevex.c reference mp_lexer_new_from_file()
// in the "load a .py file from disk" code path — on LuOS this path is
// unreachable (mp_import_stat always returns MP_IMPORT_STAT_NO_EXIST),
// but the symbol still has to exist, or the final kernel link would
// fail with "undefined reference". We give an honest error if it's
// ever reached anyway.
mp_lexer_t *mp_lexer_new_from_file(qstr filename) {
    (void)filename;
    mp_raise_OSError(MP_ENOENT);
}
#endif

// ----------------------------------------------------------------------
// Initialization / deinitialization
// ----------------------------------------------------------------------

#define MP_LUOS_STACK_MARGIN (48 * 1024)

static void mp_luos_bind_stack(void *here) {
    uintptr_t lo = 0, hi = 0;
    if (scheduler_current_stack(&lo, &hi) &&
        (uintptr_t)here > lo && (uintptr_t)here <= hi) {
        size_t size = hi - lo;
        size_t limit = (size > MP_LUOS_STACK_MARGIN + 16 * 1024)
            ? size - MP_LUOS_STACK_MARGIN : size / 2;
        mp_stack_top_ptr = (char *)hi;
        mp_stack_set_top((void *)hi);
        mp_stack_set_limit(limit);
    } else {
        mp_stack_top_ptr = (char *)here;
        mp_stack_set_top(here);
        mp_stack_set_limit(32 * 1024);
    }
}

// Binds the GC stack scan to the thread that is about to run Python
// code.  The one interpreter is run by the shell thread (mp_luos_exec_str)
// and by the thread of a Python script servant (modrmi.c) in turn; each
// binds the stack before it enters the VM, so that a collection scans the
// stack that really holds the Python objects.
void mp_luos_bind_thread(void) {
    int stack_dummy;
    mp_luos_bind_stack(&stack_dummy);
}

// Starts the MicroPython runtime: heap, GC, compiler, RMI runtime. A
// runtime that is already up is reused, so a script may start the runtime
// it wants to run in (mp_rt_load) without ending one that is running.
// Returns 0 when the runtime is up, -1 if the heap could not be allocated.
int mp_luos_init(void) {
    if (mp_heap) return 0;
    int stack_dummy;

    // Allocate the MicroPython heap out of the kernel heap.
    char *heap = (char *)kmalloc(MP_LUOS_HEAP_SIZE);
    if (!heap) return -1;
    // The block is reused memory: MicroPython starts on a zeroed heap and
    // a zeroed state, exactly as it did on the zeroed memory of the first
    // start (mp_init does not clear the root pointers, qstr pool or GC
    // tables itself). No global, module or object of an earlier runtime
    // survives this.
    memset(heap, 0, MP_LUOS_HEAP_SIZE);
    memset(&mp_state_ctx, 0, sizeof(mp_state_ctx));
    mp_heap = heap;

    mp_luos_bind_stack(&stack_dummy);
    gc_init(mp_heap, mp_heap + MP_LUOS_HEAP_SIZE);

    mp_init();
    // the RMI runtime registers here already, not on the first `import rmi`
    mp_rmi_runtime_register();
    return 0;
}

// Stops the runtime started with mp_luos_init() and frees its heap. The
// RMI host goes first, so the kernel keeps no callback into the freed
// interpreter and a Python servant is loaded again on its next use.
void mp_luos_deinit(void) {
    char *heap = mp_heap;
    if (!heap) return;
    // From here on mp_luos_init() starts a new runtime instead of reusing
    // this one, so a servant another task is loading right now does not
    // land in the heap freed below.
    mp_heap = NULL;
    mp_rmi_runtime_release();
    mp_deinit();
    kfree(heap);
}

// ----------------------------------------------------------------------
// Code execution
// ----------------------------------------------------------------------

// Compiles and runs a single line/block of Python code. Returns 0 on
// success and -1 if an unhandled exception was raised (the exception
// text is printed via printf/mp_hal in that case) or no runtime is up.
// Used by the "python"/"py" command of the kernel's interactive shell —
// the same way luos_lua_dostring() is used by the "lua" command.
int mp_luos_exec_str(const char *src) {
    if (!mp_heap) return -1;
    int stack_dummy;
    mp_luos_bind_stack(&stack_dummy);
    nlr_buf_t nlr;
    if (nlr_push(&nlr) == 0) {
        mp_lexer_t *lex = mp_lexer_new_from_str_len(MP_QSTR__lt_stdin_gt_, src, strlen(src), 0);
        qstr source_name = lex->source_name;
        mp_parse_tree_t parse_tree = mp_parse(lex, MP_PARSE_FILE_INPUT); // <-- FIXED
        mp_obj_t module_fun = mp_compile(&parse_tree, source_name, true);
        mp_call_function_0(module_fun);
        nlr_pop();
        return 0;
    } else {
        mp_obj_print_exception(&mp_plat_print, (mp_obj_t)nlr.ret_val);
        return -1;
    }
}

// MicroPython version string (for the fastfetch banner etc.), see mp_luos.h.
const char *mp_luos_version_string(void) {
    return MICROPY_VERSION_STRING;
}

// MicroPython's own "friendly" REPL (with its own command history via
// shared/readline). Used when a classic REPL style is needed on top of
// mp_hal_stdin_rx_chr/mp_hal_stdout_tx_strn (see mphalport.c). It runs in
// the runtime the caller has to start with mp_luos_init().
void mp_luos_run_repl(void) {
    if (!mp_heap) return;
    int stack_dummy;
    mp_luos_bind_stack(&stack_dummy);
    printf("\nMicroPython REPL on LuOS\n");
    printf("Type \"import luos; luos.reboot()\" to test bridges.\n\n");

    for (;;) {
        if (pyexec_friendly_repl() != 0) break;
    }
}
