// SPDX-License-Identifier: MIT
// Copyright (c) 2026 korbolajnennikolaj

#include "components/RMI/rmi_spaces.h"
#include "components/Memory/heap.h"
#include "kernel/proc/process.h"

#include <stdio.h>
#include <string.h>

static int ret_int(rmi_value_t *ret, int cap, int64_t v) {
    if (cap < 1) return RMI_ERR_TOOBIG;
    rmi_value_clear(&ret[0]);
    ret[0].type = RMI_INT;
    ret[0].u.i = v;
    return 1;
}

static int ret_str(rmi_value_t *ret, int cap, const char *s) {
    if (cap < 1) return RMI_ERR_TOOBIG;
    int r = rmi_value_set_str(&ret[0], s);
    return r == RMI_OK ? 1 : r;
}

static const char *arg_str(const rmi_value_t *a, int n, int i, const char *def) {
    if (!a || i >= n || i < 0 || a[i].type != RMI_STR || !a[i].u.s) return def;
    return a[i].u.s;
}

static int64_t arg_int(const rmi_value_t *a, int n, int i, int64_t def) {
    if (!a || i >= n || i < 0) return def;
    if (a[i].type == RMI_INT || a[i].type == RMI_BOOL) return a[i].u.i;
    if (a[i].type == RMI_FLOAT) return (int64_t)a[i].u.f;
    return def;
}

static int pget_count(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    (void)a;
    (void)n;
    return ret_int(ret, cap, (int64_t)proc_count());
}

static int pget_pid(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    (void)a;
    (void)n;
    struct process *p = proc_current();
    return ret_int(ret, cap, p ? p->pid : 0);
}

static int pfn_list(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    (void)a;
    (void)n;
    char buf[8192];
    size_t o = 0;
    buf[0] = '\0';
    int count = proc_count();
    for (int i = 0; i < count && o + 256 < sizeof(buf); i++) {
        struct process *p = proc_at_ref(i);
        if (!p) continue;
        int w = snprintf(buf + o, sizeof(buf) - o, "pid=%d ppid=%d threads=%d abi=%s exe=%s\n", p->pid, p->ppid,
                         p->threads, p->abi == PROC_ABI_LINUX ? "linux" : "rmi", p->exe);
        proc_put(p);
        if (w > 0) o += (size_t)w;
    }
    return ret_str(ret, cap, buf);
}

static int pfn_info(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    int pid = (int)arg_int(a, n, 0, -1);
    struct process *self = proc_current();
    struct process *p = proc_find_pid_ref(pid);
    if (!p) return RMI_ERR_NOENT;
    /* Only the process itself, its parent, or the kernel may read the
     * full exe/cwd/name record of a PID. */
    if (self && pid != self->pid && p->ppid != self->pid) {
        proc_put(p);
        return RMI_ERR_ACCESS;
    }
    char line[640];
    snprintf(line, sizeof(line), "pid=%d ppid=%d threads=%d abi=%s name=%s exe=%s cwd=%s done=%d", p->pid, p->ppid,
             p->threads, p->abi == PROC_ABI_LINUX ? "linux" : "rmi", p->name, p->exe, p->cwd, p->done ? 1 : 0);
    proc_put(p);
    return ret_str(ret, cap, line);
}

static int pfn_spawn(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    struct process *self = proc_current();
    if (!self) return RMI_ERR_PERM;
    const char *path = arg_str(a, n, 0, NULL);
    if (!path) return RMI_ERR_INVAL;
    const char *args = NULL;
    uint32_t args_len = 0;
    if (n > 1 && a[1].type == RMI_BYTES) {
        args = (const char *)a[1].u.b.data;
        args_len = a[1].u.b.len;
    }
    const char *argv[PROC_MAX_ARGS];
    int argc = 0;
    argv[argc++] = path;
    uint32_t i = 0;
    while (args && i < args_len && argc < PROC_MAX_ARGS - 1) {
        uint32_t start = i;
        while (i < args_len && args[i] != '\0') i++;
        if (i > start) argv[argc++] = args + start;
        i++;
    }
    argv[argc] = NULL;
    struct process *p = NULL;
    int r = proc_spawn_abi(path, argc, argv, 0, NULL, PROC_ABI_RMI, &p);
    if (r < 0) return r == -LX_ENOENT ? RMI_ERR_NOENT : r == -LX_ENOMEM ? RMI_ERR_NOMEM : RMI_ERR_IO;
    int pid = p->pid;
    proc_put(p); /* the process keeps its own reference */
    return ret_int(ret, cap, pid);
}

static int pfn_kill(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    struct process *self = proc_current();
    if (!self) return RMI_ERR_PERM;
    int pid = (int)arg_int(a, n, 0, -1);
    struct process *p = proc_find_pid_ref(pid);
    if (!p) return RMI_ERR_NOENT;
    if (pid != self->pid && p->ppid != self->pid) {
        proc_put(p);
        return RMI_ERR_ACCESS;
    }
    proc_kill(p, 0);
    proc_put(p);
    return ret_int(ret, cap, 0);
}

static int pfn_wait(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    struct process *self = proc_current();
    if (!self) return RMI_ERR_PERM;
    int pid = (int)arg_int(a, n, 0, -1);
    if (pid == self->pid) return RMI_ERR_INVAL;
    struct process *p = proc_find_pid_ref(pid);
    if (!p) return RMI_ERR_NOENT;
    if (p->ppid != self->pid) {
        proc_put(p);
        return RMI_ERR_ACCESS;
    }
    int status = 0;
    proc_wait(p, &status);
    proc_put(p);
    return ret_int(ret, cap, status);
}

static int pfn_exit(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    (void)ret;
    (void)cap;
    int code = (int)arg_int(a, n, 0, 0);
    proc_exit_group(code & 0xFF);
    return 0;
}

static int pfn_self(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    (void)a;
    (void)n;
    struct process *p = proc_current();
    if (!p) return RMI_ERR_PERM;
    char line[640];
    snprintf(line, sizeof(line), "pid=%d ppid=%d threads=%d abi=%s name=%s exe=%s cwd=%s", p->pid, p->ppid, p->threads,
             p->abi == PROC_ABI_LINUX ? "linux" : "rmi", p->name, p->exe, p->cwd);
    return ret_str(ret, cap, line);
}

static const struct rmi_sym_def process_syms[] = {
    RMI_VAR_GETTER("count", RMI_INT, RMI_ACCESS_PUBLIC_READ, pget_count, NULL),
    RMI_VAR_GETTER("pid", RMI_INT, RMI_ACCESS_PUBLIC_READ, pget_pid, NULL),
    RMI_FUNC_DEF("list", RMI_ACCESS_PUBLIC_READ, pfn_list, NULL, "() -> str"),
    RMI_FUNC_DEF("info", RMI_ACCESS_PUBLIC_READ, pfn_info, NULL, "(pid:int) -> str"),
    RMI_FUNC_DEF("self", RMI_ACCESS_PUBLIC_READ, pfn_self, NULL, "() -> str"),
    RMI_FUNC_DEF("spawn", RMI_ACCESS_PUBLIC_RW, pfn_spawn, NULL, "(path:str, args:bytes) -> int"),
    RMI_FUNC_DEF("kill", RMI_ACCESS_PUBLIC_RW, pfn_kill, NULL, "(pid:int) -> int"),
    RMI_FUNC_DEF("wait", RMI_ACCESS_PUBLIC_RW, pfn_wait, NULL, "(pid:int) -> int"),
    RMI_FUNC_DEF("exit", RMI_ACCESS_PUBLIC_RW, pfn_exit, NULL, "(code:int)"),
    RMI_SYM_LAST,
};

RMI_SPACE_REGISTER(process, "RMI processes and execution", RMI_ACCESS_PUBLIC_READ, process_syms);
