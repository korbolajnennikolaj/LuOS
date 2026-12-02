// SPDX-License-Identifier: MIT
// Copyright (c) 2026 korbolajnennikolaj

// luos_rmi.h — the Lua root library `rmi` (see luos_rmi.c).

#ifndef LUOS_LUOS_RMI_H
#define LUOS_LUOS_RMI_H

struct lua_State;

/* Opens the global table `rmi` in L and registers L as an RMI script
 * host, so that callbacks (events, async completions) can run in it. */
void luos_register_rmi_lib(struct lua_State *L);
/* Mark the interpreter busy while it runs code that was not started by
 * RMI itself (shell `lua` command, `lua-file`, dostring). Without the
 * marks another task could run a callback in the same lua_State. */
void luos_rmi_exec_enter(struct lua_State *L);
void luos_rmi_exec_leave(struct lua_State *L);
/* Call before lua_close(): forgets the host bound to L so that no
 * callback can run in a closed state. */
void luos_rmi_release_state(struct lua_State *L);

#endif
