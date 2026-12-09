// SPDX-License-Identifier: MIT
// Copyright (c) 2026 korbolajnennikolaj

// lua_runtime.c — the Lua half of the ring-3 script runtime.
//
// The interpreter state, its stack and every script run here, in ring 3.
// The kernel shell asks for a session with begin/end and runs chunks with
// dostring/loadfile/eval; a .rmi space with @lang lua is loaded by
// script_lua_load_script() and its state stays up for the callbacks the
// script exported.

#include "script.h"

#include "lua/lauxlib.h"
#include "lua/lua.h"
#include "lua/lualib.h"
#include "lua/luos_rmi.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static lua_State *g_L;

lua_State *script_lua_state(void) { return g_L; }

static lua_State *open_state(void) {
    lua_State *L = luaL_newstate();
    if (!L) return NULL;
    luaL_openlibs(L);
    luos_register_rmi_lib(L);
    return L;
}

int script_lua_begin(void) {
    if (g_L) return 0;
    g_L = open_state();
    return g_L ? 0 : -1;
}

void script_lua_end(void) {
    if (!g_L) return;
    luos_rmi_reset();
    script_export_clear_all();
    lua_close(g_L);
    g_L = NULL;
}

static int run_chunk(lua_State *L, const char *code, size_t len, const char *name) {
    if (!L) return -1;
    if (luaL_loadbuffer(L, code, len ? len : strlen(code), name ? name : "=(shell)") != LUA_OK) {
        const char *msg = lua_tostring(L, -1);
        printf("Lua error: %s\n", msg ? msg : "(unknown)");
        lua_pop(L, 1);
        return -1;
    }
    if (lua_pcall(L, 0, 0, 0) != LUA_OK) {
        const char *msg = lua_tostring(L, -1);
        printf("Lua error: %s\n", msg ? msg : "(unknown)");
        lua_pop(L, 1);
        return -1;
    }
    return 0;
}

int script_lua_dostring(const char *code) {
    if (!code) return -1;
    if (g_L) return run_chunk(g_L, code, strlen(code), "=(shell)");
    lua_State *L = open_state();
    if (!L) return -1;
    int r = run_chunk(L, code, strlen(code), "=(shell)");
    script_export_clear_all();
    lua_close(L);
    return r;
}

int script_lua_loadfile(const char *path, char *err, size_t err_cap) {
    if (!path) return -1;
    if (err && err_cap) err[0] = '\0';
    lua_State *L = open_state();
    if (!L) {
        if (err && err_cap) snprintf(err, err_cap, "out of memory");
        return -1;
    }
    int status = luaL_loadfile(L, path);
    if (status != LUA_OK) {
        const char *msg = lua_tostring(L, -1);
        if (err && err_cap) snprintf(err, err_cap, "%s", msg ? msg : "load failed");
        lua_pop(L, 1);
        lua_close(L);
        return -1;
    }
    status = lua_pcall(L, 0, 0, 0);
    if (status != LUA_OK) {
        const char *msg = lua_tostring(L, -1);
        if (err && err_cap) snprintf(err, err_cap, "%s", msg ? msg : "runtime error");
        lua_pop(L, 1);
        lua_close(L);
        return -1;
    }
    lua_close(L);
    return 0;
}

int script_lua_eval(const char *line) {
    if (!line) return -1;
    if (!g_L) return -1;
    char try_expr[1024];
    snprintf(try_expr, sizeof(try_expr), "return %s", line);
    int status = luaL_loadstring(g_L, try_expr);
    if (status == LUA_OK) {
        status = lua_pcall(g_L, 0, LUA_MULTRET, 0);
        if (status == LUA_OK) {
            int nresults = lua_gettop(g_L);
            if (nresults > 0) {
                for (int i = 1; i <= nresults; i++) {
                    if (i > 1) printf("\t");
                    const char *s = luaL_tolstring(g_L, i, NULL);
                    if (s) printf("%s", s);
                    lua_pop(g_L, 1);
                }
                printf("\n");
            }
            lua_settop(g_L, 0);
            return 0;
        }
        const char *msg = lua_tostring(g_L, -1);
        printf("Error: %s\n", msg ? msg : "?");
        lua_pop(g_L, 1);
        return -1;
    }
    lua_pop(g_L, 1);
    return run_chunk(g_L, line, strlen(line), "=(repl)");
}

const char *script_lua_version(void) { return LUA_VERSION; }

int script_lua_load_script(const char *path) {
    if (!path) return RMI_ERR_INVAL;
    script_export_clear_space(script_self_space);
    script_lua_end();
    g_L = open_state();
    if (!g_L) return RMI_ERR_NOMEM;
    int status = luaL_loadfile(g_L, path);
    if (status == LUA_OK) status = lua_pcall(g_L, 0, 0, 0);
    if (status != LUA_OK) {
        const char *msg = lua_tostring(g_L, -1);
        printf("rmi: lua script '%s' failed to start: %s\n", path, msg ? msg : "(non-string error)");
        lua_close(g_L);
        g_L = NULL;
        return RMI_ERR_CALLBACK;
    }
    lua_settop(g_L, 0);
    return RMI_OK;
}

void script_lua_pump(void) { luos_rmi_pump(); }
