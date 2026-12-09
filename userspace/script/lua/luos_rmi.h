// SPDX-License-Identifier: MIT
// Copyright (c) 2026 korbolajnennikolaj

// luos_rmi.h — the Lua root library `rmi` (see luos_rmi.c).

#ifndef LUOS_LUOS_RMI_H
#define LUOS_LUOS_RMI_H

#include "rmi.h"

struct lua_State;

/* Opens the global table `rmi` in L.  In ring 3 every call of the library
 * is a doorbell into the kernel; the callbacks of the interpreter are
 * served by the RECV loop of the process (serve.c). */
void luos_register_rmi_lib(struct lua_State *L);
/* Kept for the callers of the old kernel API: the interpreter of a
 * process is the only one that can run a callback in its own state, so
 * there is nothing to mark. */
void luos_rmi_exec_enter(struct lua_State *L);
void luos_rmi_exec_leave(struct lua_State *L);
/* Call before lua_close(): forgets the subscriptions and callbacks the
 * state still holds. */
void luos_rmi_release_state(struct lua_State *L);
/* Delivers queued events and async completions to the interpreter. */
void luos_rmi_pump(void);
/* Forgets the callbacks of a state that is about to be closed. */
void luos_rmi_reset(void);

/* Calls a function the script exported with rmi.export(). */
int script_lua_call(int ref, const rmi_value_t *args, int nargs, rmi_value_t *ret, int cap, int *nret);

#endif
