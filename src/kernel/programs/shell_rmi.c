// SPDX-License-Identifier: MIT
// Copyright (c) 2026 korbolajnennikolaj

// shell_rmi.c — the `rmi` shell command.
//
//   rmi                          list the spaces
//   rmi info <space>             space and its symbols
//   rmi space [NAME [SYMBOL]]    all spaces / the symbols of one space / one symbol
//   rmi import <file.rmi>        import a .rmi description (never done automatically)
//   rmi load|unload <space>      start / stop the servant of a space
//   rmi get <space> <var>        read a variable
//   rmi set <space> <var> <v>    write a variable
//   rmi call <space> <fn> [args] call a function
//   rmi describe <space>         print the canonical .rmi text
//   rmi check <file.rmi>         validate a .rmi file
//   rmi selftest                 run the Lua/RMI round trip test

#include "shell_rmi.h"

#include "components/Memory/heap.h"
#include "components/RMI/rmi.h"
#include "components/RMI/rmi_internal.h"
#include "components/logger.h"
#include "kernel/proc/process.h"
#include "kernel/proc/syscall.h"
#include "lua/luos_rmi.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct lua_State;
extern struct lua_State *luos_lua_init(void);
extern int luos_lua_dostring(struct lua_State *L, const char *code);
extern void luos_lua_close(struct lua_State *L);

static int split(char *s, char *argv[], int max) {
    int n = 0;
    for (char *p = s; *p;) {
        while (*p == ' ' || *p == '\t') p++;
        if (!*p) break;
        if (n < max) argv[n++] = p;
        while (*p && *p != ' ' && *p != '\t') p++;
        if (*p) *p++ = '\0';
    }
    return n;
}

static rmi_space_t find_space(const char *name) {
    rmi_space_t hs[RMI_MAX_SPACES];
    int n = rmi_list(0, hs, RMI_MAX_SPACES);
    for (int i = 0; i < n; i++) {
        struct rmi_space_info info;
        if (rmi_info(hs[i], &info) != RMI_OK) continue;
        if (strcmp(info.name, name) == 0 || (info.path[0] && strcmp(info.path, name) == 0)) return hs[i];
    }
    return 0;
}

static const char *kind_name(int k) {
    return k == RMI_NAMED ? "named" : k == RMI_GLOBAL ? "global" : "file";
}

static void print_value(const rmi_value_t *v) {
    char buf[256];
    if (rmi_value_format(v, buf, sizeof(buf)) == RMI_OK) printf("%s", buf);
    else printf("?");
}

static void print_symbols(rmi_space_t h) {
    int total = rmi_symbols(h, NULL, 0);
    if (total <= 0) return;
    struct rmi_sym_info *syms = kmalloc((size_t)total * sizeof(*syms));
    if (!syms) return;
    int n = rmi_symbols(h, syms, total);
    for (int i = 0; i < n; i++) {
        struct rmi_sym_info *s = &syms[i];
        char acc[32];
        printf("  %-4s %-24s %-6s %-11s %s%s%s\n", s->kind == RMI_SYM_FUNC ? "func" : s->kind == RMI_SYM_VAR ? "var" : "event", s->name,
               rmi_type_name(s->type), rmi_access_name(s->access, acc, sizeof(acc)), s->sig[0] ? "sig: " : "", s->sig,
               (s->flags & RMI_SYM_SHARED) ? " [shared]" : "");
    }
    kfree(syms);
}

static int parse_value(const char *s, rmi_value_t *v) {
    memset(v, 0, sizeof(*v));
    if (strcmp(s, "true") == 0 || strcmp(s, "false") == 0) {
        v->type = RMI_BOOL;
        v->u.i = strcmp(s, "true") == 0;
        return RMI_OK;
    }
    char *end = NULL;
    long long i = strtoll(s, &end, 0);
    if (end && *end == '\0' && end != s) {
        v->type = RMI_INT;
        v->u.i = i;
        return RMI_OK;
    }
    double d = strtod(s, &end);
    if (end && *end == '\0' && end != s) {
        v->type = RMI_FLOAT;
        v->u.f = d;
        return RMI_OK;
    }
    v->type = RMI_STR;
    v->u.s = s;
    return RMI_OK;
}

static void cmd_list(const char *kind) {
    rmi_space_t hs[RMI_MAX_SPACES];
    int filter = kind ? (strcmp(kind, "named") == 0 ? RMI_NAMED : strcmp(kind, "global") == 0 ? RMI_GLOBAL : RMI_FILE) : 0;
    int n = rmi_list((rmi_space_kind_t)filter, hs, RMI_MAX_SPACES);
    printf("  %-18s %-7s %-8s %-8s %-6s %s\n", "SPACE", "KIND", "LANG", "SYMBOLS", "LOADED", "IMPL");
    for (int i = 0; i < n; i++) {
        struct rmi_space_info info;
        if (rmi_info(hs[i], &info) != RMI_OK) continue;
        printf("  %-18s %-7s %-8s %-8d %-6s %s\n", info.name, kind_name(info.kind), rmi_lang_name(info.lang), info.nsyms,
               info.loaded ? "yes" : "no", info.impl[0] ? info.impl : "-");
    }
    printf("  %d space(s)\n", n);
}

static const char *sym_kind_name(int kind) {
    return kind == RMI_SYM_FUNC ? "func" : kind == RMI_SYM_VAR ? "var" : "event";
}

static const char *sym_host_name(int host) {
    return host == RMI_HOST_KERNEL ? "kernel" : host == RMI_HOST_SCRIPT ? "script" : host == RMI_HOST_BINARY ? "binary" : "none";
}

/* The kernel stores no description text for a symbol: everything printed
 * about one symbol is derived from its kind, type and flags. */
static const char *flag_names(int flags, char *buf, size_t cap) {
    static const struct { int bit; const char *n; } bits[] = {
        { RMI_SYM_DYNAMIC, "dynamic" }, { RMI_SYM_ASYNC, "async" },
        { RMI_SYM_SHARED, "shared" }, { RMI_SYM_UNDECLARED, "undeclared" },
    };
    size_t o = 0;
    buf[0] = '\0';
    for (size_t i = 0; i < 4; i++) {
        if (!(flags & bits[i].bit)) continue;
        int w = snprintf(buf + o, cap - o, "%s%s", o ? "," : "", bits[i].n);
        if (w < 0 || (size_t)w >= cap - o) {
            buf[o] = '\0';
            break;
        }
        o += (size_t)w;
    }
    if (!o) snprintf(buf, cap, "-");
    return buf;
}

static const char *flag_explain(int flags, char *buf, size_t cap) {
    static const struct { int bit; const char *n; const char *why; } bits[] = {
        { RMI_SYM_DYNAMIC, "dynamic", "the value is computed by a getter on every read" },
        { RMI_SYM_ASYNC, "async", "the call completes later" },
        { RMI_SYM_SHARED, "shared", "the buffer is shared memory" },
        { RMI_SYM_UNDECLARED, "undeclared", "no signature was declared" },
    };
    size_t o = 0;
    buf[0] = '\0';
    for (size_t i = 0; i < 4; i++) {
        if (!(flags & bits[i].bit)) continue;
        int w = snprintf(buf + o, cap - o, "%s%s (%s)", o ? ", " : "", bits[i].n, bits[i].why);
        if (w < 0 || (size_t)w >= cap - o) {
            buf[o] = '\0';
            break;
        }
        o += (size_t)w;
    }
    if (!o) snprintf(buf, cap, "- (none)");
    return buf;
}

static const char *access_rights(int access, int is_public) {
    int r = access & (is_public ? RMI_PUBLIC_READ : RMI_OWNER_READ);
    int w = access & (is_public ? RMI_PUBLIC_WRITE : RMI_OWNER_WRITE);
    return r && w ? "read+write" : r ? "read" : w ? "write" : "none";
}

/* Owner principal: 0 is the kernel, bit 63 marks a pid, bit 62 a runtime. */
static const char *owner_name(rmi_principal_t owner, char *buf, size_t cap) {
    if (owner == 0) snprintf(buf, cap, "kernel");
    else if (owner >> 63) snprintf(buf, cap, "pid %d", (int)(owner & 0x7FFFFFFFFFFFFFFFULL));
    else if (owner >> 62) snprintf(buf, cap, "runtime %d", (int)(owner & 0x3FFFFFFFFFFFFFFFULL));
    else snprintf(buf, cap, "0x%llx", (unsigned long long)owner);
    return buf;
}

static void print_symbol_table(rmi_space_t h, int total) {
    if (total <= 0) return;
    struct rmi_sym_info *syms = kmalloc((size_t)total * sizeof(*syms));
    if (!syms) return;
    int n = rmi_symbols(h, syms, total);
    char acc[32], fl[48];
    printf("  %-24s %-5s %-6s %-20s %-11s %s\n", "SYMBOL", "KIND", "TYPE", "FLAGS", "ACCESS", "SIGNATURE");
    for (int i = 0; i < n; i++) {
        struct rmi_sym_info *s = &syms[i];
        printf("  %-24s %-5s %-6s %-20s %-11s %s\n", s->name, sym_kind_name(s->kind), rmi_type_name(s->type),
               flag_names(s->flags, fl, sizeof(fl)), rmi_access_name(s->access, acc, sizeof(acc)), s->sig[0] ? s->sig : "-");
    }
    kfree(syms);
}

static void print_symbol_detail(rmi_space_t h, const struct rmi_space_info *info, const char *name) {
    struct rmi_sym_info s;
    if (rmi_lookup(h, name, &s) != RMI_OK) {
        printf("  no such symbol: %s.%s\n", info->name, name);
        return;
    }
    char acc[32], fl[192];
    rmi_access_name(s.access, acc, sizeof(acc));
    printf("  symbol  : %s.%s\n", info->name, s.name);
    if (s.kind == RMI_SYM_FUNC) printf("  kind    : func (callable; argument and return types are in the signature)\n");
    else if (s.kind == RMI_SYM_VAR) printf("  kind    : var (a variable holding one value of the type below)\n");
    else printf("  kind    : event (publish/subscribe; it stores no value)\n");
    if (s.kind == RMI_SYM_VAR)
        printf("  type    : %s%s\n", rmi_type_name(s.type), (s.flags & RMI_SYM_SHARED) ? " (shared buffer)" : "");
    else
        printf("  type    : %s (%s)\n", rmi_type_name(s.type),
               s.kind == RMI_SYM_FUNC ? "functions carry their types in the signature" : "events carry their payload types in the signature");
    printf("  flags   : %s\n", flag_explain(s.flags, fl, sizeof(fl)));
    printf("  access  : %s (owner: %s, public: %s)\n", acc, access_rights(s.access, 0), access_rights(s.access, 1));
    printf("  host    : %s\n", sym_host_name(s.host));
    if (s.kind == RMI_SYM_EVENT) printf("  subscribers: %d\n", s.subscribers);
    printf("  sig     : %s\n", s.sig[0] ? s.sig : "-");
}

/* rmi space [NAME [SYMBOL]] */
static void cmd_space(const char *name, const char *sym) {
    if (!name) {
        rmi_space_t hs[RMI_MAX_SPACES];
        int n = rmi_list(0, hs, RMI_MAX_SPACES);
        char acc[32], own[32];
        printf("  %-18s %-8s %-8s %-16s %s\n", "SPACE", "SYMBOLS", "OWNER", "ACCESS", "LANG");
        for (int i = 0; i < n; i++) {
            struct rmi_space_info info;
            if (rmi_info(hs[i], &info) != RMI_OK) continue;
            printf("  %-18s %-8d %-8s %-16s %s\n", info.name, info.nsyms, owner_name(info.owner, own, sizeof(own)),
                   rmi_access_name(info.default_access, acc, sizeof(acc)), rmi_lang_name(info.lang));
        }
        printf("  %d space(s)\n", n);
        return;
    }
    rmi_space_t h = find_space(name);
    if (!h) {
        printf("  no such space: %s\n", name);
        return;
    }
    struct rmi_space_info info;
    if (rmi_info(h, &info) != RMI_OK) {
        printf("  rmi_info %s failed: %s\n", name, rmi_strerror(rmi_errno()));
        return;
    }
    if (sym) {
        print_symbol_detail(h, &info, sym);
        return;
    }
    char acc[32], own[32];
    int total = rmi_symbols(h, NULL, 0);
    int spid = rmi_servant_pid(h);
    printf("  space   : %s (%s)\n", info.name, kind_name(info.kind));
    printf("  path    : %s\n", info.path[0] ? info.path : "-");
    printf("  impl    : %s (%s), %s%s", info.impl[0] ? info.impl : "-", rmi_lang_name(info.lang), info.loaded ? "loaded" : "not loaded",
           spid ? ", servant pid " : "\n");
    if (spid) printf("%d\n", spid);
    printf("  access  : %s, %d symbols, owner %s\n", rmi_access_name(info.default_access, acc, sizeof(acc)), info.nsyms,
           owner_name(info.owner, own, sizeof(own)));
    if (total > 0) print_symbol_table(h, total);
    printf("  %d symbol(s)\n", total < 0 ? info.nsyms : total);
}

static void usage(void) {
    printf("rmi — Runtime Machine Interface (spaces shared between languages)\n");
    printf("  rmi                              list the spaces\n");
    printf("  rmi list [named|global|file]     list one kind only\n");
    printf("  rmi info <space>                 space and its symbols\n");
    printf("  rmi space [NAME [SYMBOL]]         spaces / symbols of one space / one symbol\n");
    printf("  rmi import <file.rmi>            import a .rmi description\n");
    printf("  rmi load|unload <space>          start / stop the servant\n");
    printf("  rmi get <space> <var>            read a variable\n");
    printf("  rmi set <space> <var> <value>    write a variable\n");
    printf("  rmi call <space> <fn> [args...]  call a function\n");
    printf("  rmi describe <space>             print the canonical .rmi text\n");
    printf("  rmi check <file.rmi>             validate a .rmi file\n");
    printf("  rmi exec <binary> [args...]      run an RMI binary (RMI ABI only)\n");
    printf("  rmi selftest                     Lua <-> kernel <-> ring-3 round trip\n");
}

static int selftest(void) {
    static const char *script =
        "local function ok(v, what)\n"
        "  if v == nil then\n"
        "    local e = rmi.errno()\n"
        "    error(what .. ': ' .. tostring(rmi.strerror(e)) .. ' (' .. e .. ')', 2)\n"
        "  end\n"
        "  return v\n"
        "end\n"
        "local k = ok(rmi.import(rmi.NAMED, 'kernel'), 'import kernel')\n"
        "print('  kernel.version()  = ' .. ok(k:call('version'), 'kernel.version()'))\n"
        "print('  kernel.uptime_ms  = ' .. ok(k:get('uptime_ms'), 'kernel.uptime_ms'))\n"
        "local g = ok(rmi.import(rmi.GLOBAL, 'scratch'), 'import scratch')\n"
        "ok(g:var('counter', rmi.INT, 1, rmi.PUBLIC_RW), 'define var')\n"
        "ok(g:set('counter', 41), 'set var')\n"
        "assert(g:get('counter') == 41, 'get var')\n"
        "print('  global counter    = ' .. g:get('counter'))\n"
        "local got = 0\n"
        "local id = ok(g:subscribe('tick', function(v) got = v end), 'subscribe')\n"
        "ok(g:publish('tick', 7), 'publish')\n"
        "assert(got == 7, 'event delivery')\n"
        "ok(g:unsubscribe('tick', id), 'unsubscribe')\n"
        "print('  event tick        = ' .. got)\n"
        "ok(rmi.export(g, 'double', function(x) return x * 2 end, 'x:int -> int'), 'export')\n"
        "assert(g:call('double', 21) == 42, 'lua call')\n"
        "print('  lua double(21)    = ' .. g:call('double', 21))\n"
        "local f = ok(rmi.call_async(k, 'version', {}, function(status, v) end), 'async')\n"
        "local st, v = rmi.wait(f, 2000)\n"
        "assert(st == 0, 'async wait status ' .. tostring(st))\n"
        "assert(type(v) == 'string', 'async wait value')\n"
        "print('  async version     = ' .. v)\n"
        "print('  describe(scratch): ' .. #ok(rmi.describe(g), 'describe') .. ' bytes')\n"
        "local t = ok(rmi.import(rmi.NAMED, 'time'), 'import time')\n"
        "print('  time.uptime_ms   = ' .. ok(t:get('uptime_ms'), 'time.uptime_ms'))\n"
        "local c = ok(rmi.import(rmi.NAMED, 'console'), 'import console')\n"
        "print('  console.width    = ' .. ok(c:get('width'), 'console.width'))\n"
        "local fs = ok(rmi.import(rmi.NAMED, 'fs'), 'import fs')\n"
        "print('  fs.mounts bytes  = ' .. #ok(fs:call('mounts'), 'fs.mounts'))\n"
        "print('  rmi.selftest: PASS')\n";
    struct lua_State *L = luos_lua_init();
    if (!L) {
        printf("  rmi.selftest: cannot create a Lua state\n");
        return 1;
    }
    luos_register_rmi_lib(L);
    luos_rmi_exec_enter(L);
    int status = luos_lua_dostring(L, script);
    luos_rmi_exec_leave(L);
    if (status != 0) printf("  rmi.selftest: FAIL\n");
    luos_rmi_release_state(L);
    luos_lua_close(L);
    return status == 0 ? 0 : -1;
}

int shell_rmi_command(const char *cmd) {
    if (!cmd) return 0;
    char line[1024];
    strncpy(line, cmd, sizeof(line) - 1);
    line[sizeof(line) - 1] = '\0';
    char *av[24];
    int argc = split(line, av, 24);
    if (argc == 0 || strcmp(av[0], "rmi") != 0) return 0;

    if (argc == 1 || strcmp(av[1], "help") == 0) {
        usage();
        return 1;
    }
    const char *op = av[1];
    if (strcmp(op, "list") == 0) {
        cmd_list(argc > 2 ? av[2] : NULL);
        return 1;
    }
    if (strcmp(op, "space") == 0) {
        cmd_space(argc > 2 ? av[2] : NULL, argc > 3 ? av[3] : NULL);
        return 1;
    }
    if (strcmp(op, "selftest") == 0) {
        selftest();
        return 1;
    }
    if ((strcmp(op, "exec") == 0 || strcmp(op, "run") == 0) && argc >= 3) {
        struct process *p = NULL;
        int pid = proc_spawn_abi(av[2], argc - 2, (const char *const *)(av + 2), 0, NULL, PROC_ABI_RMI, &p);
        if (pid < 0) {
            printf("  rmi exec '%s' failed: %d\n", av[2], pid);
            return 1;
        }
        int status = 0;
        proc_wait(p, &status);
        proc_put(p);
        printf("  [pid %d exited with %d]\n", pid, status);
        return 1;
    }
    if (strcmp(op, "import") == 0 && argc >= 3) {
        rmi_space_t h = rmi_import(RMI_FILE, av[2]);
        if (!h) printf("  import '%s' failed: %s\n", av[2], rmi_strerror(rmi_errno()));
        else {
            struct rmi_space_info info;
            if (rmi_info(h, &info) != RMI_OK) printf("  imported '%s', but rmi_info failed: %s\n", av[2], rmi_strerror(rmi_errno()));
            else
                printf("  imported '%s' (%s, %d symbols, servant %s)\n", info.name, rmi_lang_name(info.lang), info.nsyms,
                       info.impl[0] ? info.impl : "none");
        }
        return 1;
    }
    if (strcmp(op, "check") == 0 && argc >= 3) {
        char *text = NULL;
        size_t len = 0;
        int r = rmi_read_file(av[2], &text, &len);
        if (r != RMI_OK) printf("  cannot read '%s': %s\n", av[2], rmi_strerror(r));
        else {
            const char *problem = rmi_check(text);
            printf("  %s: %s\n", av[2], problem ? problem : "ok");
            kfree(text);
        }
        return 1;
    }
    if (argc >= 3 && (strcmp(op, "info") == 0 || strcmp(op, "describe") == 0 || strcmp(op, "load") == 0 || strcmp(op, "unload") == 0 ||
                      strcmp(op, "get") == 0 || strcmp(op, "set") == 0 || strcmp(op, "call") == 0)) {
        rmi_space_t h = find_space(av[2]);
        if (!h) {
            printf("  no such space: %s\n", av[2]);
            return 1;
        }
        struct rmi_space_info info;
        if (strcmp(op, "info") == 0) {
            char acc[32];
            if (rmi_info(h, &info) != RMI_OK) return 1;
            int spid = rmi_servant_pid(h);
            printf("  space   : %s (%s)\n", info.name, kind_name(info.kind));
            printf("  path    : %s\n", info.path[0] ? info.path : "-");
            printf("  impl    : %s (%s), %s%s", info.impl[0] ? info.impl : "-", rmi_lang_name(info.lang),
                   info.loaded ? "loaded" : "not loaded", spid ? ", servant pid " : "\n");
            if (spid) printf("%d\n", spid);
            printf("  access  : %s, %d symbols, owner %llx\n", rmi_access_name(info.default_access, acc, sizeof(acc)), info.nsyms,
                   (unsigned long long)info.owner);
            print_symbols(h);
        } else if (strcmp(op, "describe") == 0) {
            char *buf = kmalloc(8192);
            if (!buf) return 1;
            int n = rmi_describe(h, buf, 8192);
            if (n < 0) printf("  describe failed: %s\n", rmi_strerror(n));
            else printf("%s", buf);
            kfree(buf);
        } else if (strcmp(op, "load") == 0 || strcmp(op, "unload") == 0) {
            int r = strcmp(op, "load") == 0 ? rmi_load(h) : rmi_unload(h);
            printf("  %s %s: %s\n", op, av[2], r == RMI_OK ? "ok" : rmi_strerror(r));
        } else if (strcmp(op, "get") == 0 && argc >= 4) {
            rmi_value_t v;
            int r = rmi_get(h, av[3], &v);
            if (r != RMI_OK) printf("  get failed: %s\n", rmi_strerror(r));
            else {
                printf("  %s.%s = ", av[2], av[3]);
                print_value(&v);
                printf("\n");
                rmi_value_free(&v);
            }
        } else if (strcmp(op, "set") == 0 && argc >= 5) {
            rmi_value_t v;
            parse_value(av[4], &v);
            int r = rmi_set(h, av[3], &v);
            printf("  set %s.%s: %s\n", av[2], av[3], r == RMI_OK ? "ok" : rmi_strerror(r));
        } else if (strcmp(op, "call") == 0 && argc >= 4) {
            rmi_value_t args[RMI_MAX_ARGS], ret[RMI_MAX_RET];
            int nargs = argc - 4, nret = 0;
            if (nargs > RMI_MAX_ARGS) nargs = RMI_MAX_ARGS;
            memset(ret, 0, sizeof(ret));
            for (int i = 0; i < nargs; i++) parse_value(av[4 + i], &args[i]);
            int r = rmi_call(h, av[3], args, nargs, ret, RMI_MAX_RET, &nret);
            if (r != RMI_OK) printf("  call failed: %s\n", rmi_strerror(r));
            else {
                printf("  %s(", av[3]);
                for (int i = 0; i < nargs; i++) printf("%s%s", i ? ", " : "", av[4 + i]);
                printf(") -> ");
                for (int i = 0; i < nret; i++) {
                    if (i) printf(", ");
                    print_value(&ret[i]);
                }
                printf("\n");
                for (int i = 0; i < nret; i++) rmi_value_free(&ret[i]);
            }
        } else {
            usage();
        }
        return 1;
    }
    usage();
    return 1;
}
