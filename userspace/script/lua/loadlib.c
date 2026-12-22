#define LUA_LIB

#include "lprefix.h"

#include "luos_file.h"
#include <stdlib.h>
#include <string.h>

#include "lua.h"
#include "lauxlib.h"
#include "lualib.h"

static int ll_loadlib (lua_State *L) {
    (void)L;
    lua_pushnil(L);
    lua_pushstring(L, "dynamic libraries not available");
    lua_pushstring(L, "absent");
    return 3;
}

static int searcher_preload (lua_State *L) {
    const char *name = luaL_checkstring(L, 1);
    lua_getfield(L, LUA_REGISTRYINDEX, LUA_PRELOAD_TABLE);
    if (lua_getfield(L, -1, name) == LUA_TNIL) {
        lua_pushfstring(L, "no field package.preload['%s']", name);
        return 1;
    }
    lua_pushstring(L, ":preload:");
    return 2;
}

/* Results are a pathname, or nil and one diagnostic per candidate. */
static int searchpath(lua_State *L, const char *name, const char *path,
                      const char *sep, const char *rep) {
    if (*sep) name = luaL_gsub(L, name, sep, rep);
    luaL_Buffer errors;
    luaL_buffinit(L, &errors);
    while (*path) {
        const char *end = strchr(path, ';');
        size_t n = end ? (size_t)(end - path) : strlen(path);
        if (n) {
            const char *pattern = lua_pushlstring(L, path, n);
            const char *candidate = luaL_gsub(L, pattern, "?", name);
            FILE *f = fopen(candidate, "rb");
            if (f) { fclose(f); return 1; }
            /* Pop transient strings before touching the buffer's stack slot. */
            lua_pop(L, 2);
            luaL_addstring(&errors, "\n\tno file '");
            /* Recreate the path while rooted on the Lua stack. */
            pattern = lua_pushlstring(L, path, n);
            luaL_gsub(L, pattern, "?", name);
            lua_remove(L, -2);
            luaL_addvalue(&errors);
            luaL_addchar(&errors, 39);
        }
        if (!end) break;
        path = end + 1;
    }
    luaL_pushresult(&errors);
    lua_pushnil(L);
    lua_insert(L, -2);
    return 2;
}

static int ll_searchpath(lua_State *L) {
    return searchpath(L, luaL_checkstring(L, 1), luaL_checkstring(L, 2),
                      luaL_optstring(L, 3, "."), luaL_optstring(L, 4, "/"));
}

static int searcher_lua(lua_State *L) {
    const char *name = luaL_checkstring(L, 1);
    lua_getfield(L, lua_upvalueindex(1), "path");
    const char *path = luaL_checkstring(L, -1);
    if (searchpath(L, name, path, ".", "/") != 1) return 1;
    const char *file = lua_tostring(L, -1);
    if (luaL_loadfilex(L, file, "t") != LUA_OK)
        return luaL_error(L, "loading module '%s' from '%s': %s", name, file, lua_tostring(L, -1));
    lua_insert(L, -2);
    return 2;
}

static const luaL_Reg pk_funcs[] = {
    {"loadlib", ll_loadlib},
    {"searchpath", ll_searchpath},
    {NULL, NULL}
};

static void createsearcherstable(lua_State *L) {
    lua_createtable(L, 2, 0);
    lua_pushcfunction(L, searcher_preload);
    lua_rawseti(L, -2, 1);
    lua_pushvalue(L, -2);
    lua_pushcclosure(L, searcher_lua, 1);
    lua_rawseti(L, -2, 2);
    lua_setfield(L, -2, "searchers");
}

static int ll_require(lua_State *L) {
    const char *name = luaL_checkstring(L, 1);
    lua_settop(L, 1);
    lua_getfield(L, LUA_REGISTRYINDEX, LUA_LOADED_TABLE);
    lua_getfield(L, 2, name);
    if (lua_toboolean(L, -1)) return 1;
    lua_pop(L, 1);
    lua_getfield(L, lua_upvalueindex(1), "searchers");
    luaL_checktype(L, 3, LUA_TTABLE);
    luaL_Buffer errors;
    luaL_buffinit(L, &errors);
    for (int i = 1; ; ++i) {
        if (lua_rawgeti(L, 3, i) == LUA_TNIL) {
            lua_pop(L, 1);
            luaL_pushresult(&errors);
            return luaL_error(L, "module '%s' not found:%s", name, lua_tostring(L, -1));
        }
        lua_pushvalue(L, 1);
        lua_call(L, 1, 2);
        if (lua_isfunction(L, -2)) {
            /* Preserve loader data below loader/module/data for the first require. */
            lua_pushvalue(L, -1);
            lua_insert(L, -3);
            lua_pushvalue(L, 1);
            lua_insert(L, -2);
            lua_call(L, 2, 1);
            if (!lua_isnil(L, -1)) lua_setfield(L, 2, name);
            else lua_pop(L, 1);
            if (lua_getfield(L, 2, name) == LUA_TNIL) {
                lua_pop(L, 1);
                lua_pushboolean(L, 1);
                lua_pushvalue(L, -1);
                lua_setfield(L, 2, name);
            }
            lua_insert(L, -2);
            return 2;
        }
        lua_pop(L, 1);
        if (lua_type(L, -1) == LUA_TSTRING) luaL_addvalue(&errors);
        else lua_pop(L, 1);
    }
}

LUAMOD_API int luaopen_package (lua_State *L) {
    luaL_newlib(L, pk_funcs);

    luaL_getsubtable(L, LUA_REGISTRYINDEX, LUA_LOADED_TABLE);
    lua_setfield(L, -2, "loaded");

    luaL_getsubtable(L, LUA_REGISTRYINDEX, LUA_PRELOAD_TABLE);
    lua_setfield(L, -2, "preload");

    createsearcherstable(L);

    lua_pushliteral(L, "/\n;\n?\n!\n-");
    lua_setfield(L, -2, "config");

    lua_pushliteral(L, "./?.lua;./?/init.lua");
    lua_setfield(L, -2, "path");
    lua_pushliteral(L, "");
    lua_setfield(L, -2, "cpath");

    lua_pushvalue(L, -1);
    lua_pushcclosure(L, ll_require, 1);
    lua_setglobal(L, "require");

    return 1;
}
