// SPDX-License-Identifier: MIT
// Copyright (c) 2026 korbolajnennikolaj

// script.h — the ring-3 script runtime of LuOS.
//
// One static ELF, /rmi-script-servant, contains both interpreters.  The
// kernel starts it in one of two roles:
//
//   servant     the space is a .rmi space with @lang lua|python; the
//               process attaches to it, loads the script named by the
//               space and serves the functions the script exports.
//   service     the space is one of the kernel's luos.script.<lang>
//               reservations; the process exports begin/end/dostring/
//               loadfile/eval/version and the kernel shell calls them
//               for its lua, python and run commands.
//
// In both roles the interpreter itself, its heap and every script run in
// ring 3: the kernel only queues RMI requests and copies arguments.

#ifndef LUOS_SCRIPT_H
#define LUOS_SCRIPT_H

#include "rmi.h"
#include "rmi_proto.h"

#include <stddef.h>
#include <stdint.h>

/* The space this process serves (0 before the attach). */
extern rmi_space_t script_self_space;

/* The implementation path of the space this process serves (a script
 * space), kept for a reload. */
extern char script_impl_path[RMI_PATH_MAX];

/* RMI_LANG_LUA / RMI_LANG_PYTHON for a service space, RMI_LANG_NONE for
 * a script servant (the language of the space decides there). */
extern int script_service_lang;
extern int script_active_lang;

/* Registers a function the interpreter exported under `name` into the
 * space `sp`.  `ref` is the interpreter's own handle for the callback (a
 * Lua registry reference or an index into the Python callback list). */
int script_export_add(rmi_space_t sp, const char *name, int ref);
int script_export_find(rmi_space_t sp, const char *name);
void script_export_clear_space(rmi_space_t sp);
void script_export_clear_all(void);
void script_export_remove(rmi_space_t sp, const char *name);

/* Spaces the process exported functions into: the serve loop has to ask
 * them for requests as well, because the kernel routes a call to such a
 * symbol through the servant queue of that space. */
void script_track_space(rmi_space_t sp);
int script_space_count(void);
rmi_space_t script_space_at(int i);

/* Delivers queued events and async completions to the interpreter. */
void script_pump(void);

/* Runs one request of the queue of sp (or waits up to timeout_ms).
 * Returns 1 when a request was served, 0 on timeout, negative on error. */
int script_serve_space(rmi_space_t sp, uint32_t timeout_ms);

/* The whole serve loop of the process. */
void script_serve_loop(rmi_space_t sp);

/* Doorbell helpers shared by the entry point and the serve loop. */
int script_recv(rmi_space_t sp, uint32_t timeout_ms, struct rmi_msg *m, uint8_t *buf, uint32_t cap);
int script_reply(rmi_space_t sp, uint32_t seq, int status, const void *data, uint32_t len);

/* Exports the service functions of the shell into sp. */
int script_service_export(rmi_space_t sp);

/* ---------------------------------------------------------------- */
/* Interpreters                                                     */
/* ---------------------------------------------------------------- */

int script_lua_begin(void);
void script_lua_end(void);
int script_lua_dostring(const char *code);
int script_lua_loadfile(const char *path, char *err, size_t err_cap);
int script_lua_eval(const char *line);
const char *script_lua_version(void);
int script_lua_call(int ref, const rmi_value_t *args, int nargs, rmi_value_t *ret, int cap, int *nret);
int script_lua_load_script(const char *path);
void script_lua_pump(void);
struct lua_State *script_lua_state(void);

int script_py_begin(void);
void script_py_end(void);
int script_py_dostring(const char *code);
int script_py_loadfile(const char *path, char *err, size_t err_cap);
int script_py_eval(const char *line);
const char *script_py_version(void);
int script_py_call(int ref, const rmi_value_t *args, int nargs, rmi_value_t *ret, int cap, int *nret);
void script_py_reset(void);
int script_py_load_script(const char *path);
void script_py_pump(void);

/* Loads the implementation of the space with the interpreter of its
 * language.  Returns an RMI error code. */
int script_servant_load(const char *path);

#endif /* LUOS_SCRIPT_H */
