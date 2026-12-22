// SPDX-License-Identifier: MIT
// Copyright (c) 2026 korbolajnennikolaj

#ifndef MP_LUOS_H
#define MP_LUOS_H

// Public API for MicroPython integration into the LuOS kernel (see
// this port's main.c). The Python counterpart of src/lua/lua.h for
// the Lua interpreter.

// Starts the MicroPython runtime (heap, GC, compiler, RMI runtime) with
// no state of an earlier runtime: every shell command or REPL session
// calls it first. A runtime that is already up is reused. Returns 0 when
// the runtime is up, -1 if the heap could not be allocated.
int mp_luos_init(void);

// Stops the runtime started with mp_luos_init(): RMI drops what the
// scripts exported into it and the MicroPython heap is freed. Call it
// when the command or session that started the runtime has ended.
void mp_luos_deinit(void);

// Binds the GC stack scan to the calling thread before it runs Python
// code in the runtime (the script servant of a Python space does).
void mp_luos_bind_thread(void);
/* Bind to a local variable in the outer interpreter entry frame. */
void mp_luos_bind_stack(void *here);

// Compiles and runs one line/block of Python code (e.g. a line typed
// into the kernel shell's interactive REPL). Returns 0 on success,
// -1 if an unhandled exception was raised (the text has already been
// printed) or no runtime is up.
int mp_luos_exec_str(const char *src);
int mp_luos_worker(int argc, char **argv);

// Runs MicroPython's own "friendly" REPL (with its own command
// history via readline) on top of mp_hal_stdin_rx_chr/mp_hal_stdout_tx_strn.
void mp_luos_run_repl(void);

// MicroPython version string (e.g. "1.29.0-preview") — for banners
// like fastfetch, the counterpart of LUA_VERSION for Lua.
const char *mp_luos_version_string(void);

#endif // MP_LUOS_H
