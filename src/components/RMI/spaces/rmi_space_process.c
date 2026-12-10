// SPDX-License-Identifier: MIT
// Copyright (c) 2026 korbolajnennikolaj

#include "components/RMI/rmi_spaces.h"
#include "components/Memory/heap.h"
#include "components/logger.h"
#include "kernel/proc/process.h"
#include "kernel/scheduler/spinlock.h"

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

static int split_bytes(const rmi_value_t *a, int n, int i, char **buf, const char *out[], int max) {
    *buf = NULL;
    if (!a || i < 0 || i >= n || a[i].type != RMI_BYTES || !a[i].u.b.data) return 0;
    uint32_t len = a[i].u.b.len;
    char *copy = kmalloc((size_t)len + 1);
    if (!copy) return RMI_ERR_NOMEM;
    memcpy(copy, a[i].u.b.data, len);
    copy[len] = '\0';
    *buf = copy;
    uint32_t at = 0;
    int count = 0;
    while (at < len && count < max) {
        uint32_t start = at;
        while (at < len && copy[at] != '\0') at++;
        if (at > start) out[count++] = copy + start;
        at++;
    }
    return count;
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
    struct process *p = rmi_caller();
    return ret_int(ret, cap, p ? p->pid : 0);
}

static int pfn_list(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    (void)a;
    (void)n;
    char buf[8192];
    size_t o = 0;
    buf[0] = '\0';
    struct process *self = rmi_caller();
    int count = proc_count();
    for (int i = 0; i < count && o + 256 < sizeof(buf); i++) {
        struct process *p = proc_at_ref(i);
        if (!p) continue;
        if (self && p->pid != self->pid && p->ppid != self->pid) {
            proc_put(p);
            continue;
        }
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
    struct process *self = rmi_caller();
    struct process *p = proc_find_pid_ref(pid);
    if (!p) return RMI_ERR_NOENT;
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

#define PS_CHILD_MAX 256

struct ps_child {
    int pid;
    int ppid;
    struct process *proc;
    int has_status;
    int status;
};

static struct ps_child ps_children[PS_CHILD_MAX];
static int ps_child_count;
static spinlock_t ps_child_lock = SPINLOCK_INIT;

static void ps_children_remove(int i) {
    memmove(&ps_children[i], &ps_children[i + 1], sizeof(ps_children[0]) * (size_t)(ps_child_count - i - 1));
    ps_child_count--;
}

static void ps_child_add(struct process *p) {
    struct process *dead = NULL;
    int dropped = 0;

    uint64_t f = spin_lock_irqsave(&ps_child_lock);
    if (ps_child_count == PS_CHILD_MAX) {
        dead = ps_children[0].proc;
        dropped = ps_children[0].pid;
        ps_children_remove(0);
    }
    struct ps_child *c = &ps_children[ps_child_count++];
    c->pid = p->pid;
    c->ppid = p->ppid;
    c->proc = p;
    c->has_status = 0;
    c->status = 0;
    spin_unlock_irqrestore(&ps_child_lock, f);

    proc_put(dead);
    if (dropped)
        LOG_WARNING("process space: %d uncollected children, dropping the record of pid %d", PS_CHILD_MAX, dropped);
}

static int ps_child_lookup(int pid, int ppid, int *status, struct process **proc) {
    int found = 0;
    uint64_t f = spin_lock_irqsave(&ps_child_lock);
    for (int i = 0; i < ps_child_count; i++) {
        struct ps_child *c = &ps_children[i];
        if (c->pid != pid || c->ppid != ppid) continue;
        found = 1;
        if (c->has_status) {
            *status = c->status;
            ps_children_remove(i);
        } else {
            __atomic_fetch_add(&c->proc->refs, 1, __ATOMIC_ACQ_REL);
            *proc = c->proc;
        }
        break;
    }
    spin_unlock_irqrestore(&ps_child_lock, f);
    return found;
}

static int ps_child_take(int pid, int ppid, struct process **dead) {
    int removed = 0;
    *dead = NULL;
    uint64_t f = spin_lock_irqsave(&ps_child_lock);
    for (int i = 0; i < ps_child_count; i++) {
        struct ps_child *c = &ps_children[i];
        if (c->ppid != ppid || (pid && c->pid != pid)) continue;
        *dead = c->proc;
        ps_children_remove(i);
        removed = 1;
        break;
    }
    spin_unlock_irqrestore(&ps_child_lock, f);
    return removed;
}

static int ps_child_wait(int self_pid, int pid, int block, int *status) {
    struct process *p = NULL, *dead = NULL;
    int st = 0;

    if (!ps_child_lookup(pid, self_pid, &st, &p)) return -1;
    if (!p) {
        *status = st;
        return 1;
    }
    if (block) {
        proc_wait(p, &st);
    } else if (!__atomic_load_n(&p->done, __ATOMIC_ACQUIRE)) {
        proc_put(p);
        return 0;
    } else {
        st = p->exit_code;
    }
    proc_put(p);
    ps_child_take(pid, self_pid, &dead);
    proc_put(dead);
    *status = st;
    return 1;
}

static void ps_owner_release(int ppid) {
    struct process *dead;
    while (ps_child_take(0, ppid, &dead)) proc_put(dead);
}

void rmi_space_process_on_exit(struct process *p) {
    if (!p) return;
    struct process *dead = NULL;
    uint64_t f = spin_lock_irqsave(&ps_child_lock);
    for (int i = 0; i < ps_child_count; i++) {
        struct ps_child *c = &ps_children[i];
        if (c->proc != p || c->has_status) continue;
        c->status = p->exit_code;
        c->has_status = 1;
        c->proc = NULL;
        dead = p;
        break;
    }
    spin_unlock_irqrestore(&ps_child_lock, f);
    proc_put(dead);
    ps_owner_release(p->pid);
}

static int pfn_spawn(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    const char *path = arg_str(a, n, 0, NULL);
    if (!path) return RMI_ERR_INVAL;
    char *args = NULL;
    const char *argv[PROC_MAX_ARGS];
    int argc = split_bytes(a, n, 1, &args, argv + 1, PROC_MAX_ARGS - 2);
    if (argc < 0) return argc;
    argv[0] = path;
    argv[argc + 1] = NULL;
    struct process *p = NULL;
    int r = proc_spawn_as(rmi_caller(), path, argc + 1, argv, 0, NULL, PROC_ABI_RMI, &p);
    kfree(args);
    if (r < 0) return r == -LX_ENOENT ? RMI_ERR_NOENT : r == -LX_ENOMEM ? RMI_ERR_NOMEM : RMI_ERR_IO;
    ps_child_add(p);
    return ret_int(ret, cap, p->pid);
}

static int pfn_spawn_env(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    const char *path = arg_str(a, n, 0, NULL);
    if (!path) return RMI_ERR_INVAL;
    char *args = NULL, *env = NULL;
    const char *argv[PROC_MAX_ARGS], *envp[PROC_MAX_ARGS + 1];
    int argc = split_bytes(a, n, 1, &args, argv + 1, PROC_MAX_ARGS - 2);
    int envc = argc < 0 ? 0 : split_bytes(a, n, 2, &env, envp, PROC_MAX_ARGS);
    if (argc < 0 || envc < 0) {
        kfree(args);
        return RMI_ERR_NOMEM;
    }
    argv[0] = path;
    argv[argc + 1] = NULL;
    envp[envc] = NULL;
    struct process *p = NULL;
    int r = proc_spawn_as(rmi_caller(), path, argc + 1, argv, envc, envp, PROC_ABI_RMI, &p);
    kfree(args);
    kfree(env);
    if (r < 0) return r == -LX_ENOENT ? RMI_ERR_NOENT : r == -LX_ENOMEM ? RMI_ERR_NOMEM : RMI_ERR_IO;
    ps_child_add(p);
    return ret_int(ret, cap, p->pid);
}

static int pfn_kill(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    struct process *self = rmi_caller();
    int self_pid = self ? self->pid : 0;
    int pid = (int)arg_int(a, n, 0, -1);
    struct process *p = proc_find_pid_ref(pid);
    if (!p) return RMI_ERR_NOENT;
    if (pid != self_pid && p->ppid != self_pid) {
        proc_put(p);
        return RMI_ERR_ACCESS;
    }
    proc_kill(p, 0);
    proc_put(p);
    return ret_int(ret, cap, 0);
}

static int pfn_wait(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    struct process *self = rmi_caller();
    int self_pid = self ? self->pid : 0;
    int pid = (int)arg_int(a, n, 0, -1);
    if (pid == self_pid) return RMI_ERR_INVAL;
    int status = 0;
    if (ps_child_wait(self_pid, pid, 1, &status) > 0) return ret_int(ret, cap, status);
    struct process *p = proc_find_pid_ref(pid);
    if (!p) return RMI_ERR_NOENT;
    if (p->ppid != self_pid) {
        proc_put(p);
        return RMI_ERR_ACCESS;
    }
    proc_wait(p, &status);
    proc_put(p);
    return ret_int(ret, cap, status);
}

static int pfn_wait_try(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    struct process *self = rmi_caller();
    int self_pid = self ? self->pid : 0;
    int pid = (int)arg_int(a, n, 0, -1);
    if (pid == self_pid) return RMI_ERR_INVAL;
    int status = 0;
    int r = ps_child_wait(self_pid, pid, 0, &status);
    if (r > 0) return ret_int(ret, cap, status);
    if (r == 0) return ret_int(ret, cap, -1);
    struct process *p = NULL;
    int count = proc_count();
    for (int i = 0; i < count && !p; i++) {
        struct process *q = proc_at_ref(i);
        if (!q) continue;
        if (q->pid == pid) p = q;
        else proc_put(q);
    }
    if (!p) return ret_int(ret, cap, -2);
    status = __atomic_load_n(&p->done, __ATOMIC_ACQUIRE) ? p->exit_code : -1;
    int mine = p->ppid == self_pid;
    proc_put(p);
    if (!mine) return RMI_ERR_ACCESS;
    return ret_int(ret, cap, status);
}

static int pfn_exit(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    (void)ret;
    (void)cap;
    int code = (int)arg_int(a, n, 0, 0);
    struct process *self = proc_current();
    if (!self) return RMI_ERR_PERM;
    ps_owner_release(self->pid);
    proc_exit_group(code & 0xFF);
    return 0;
}

static int pfn_self(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    (void)a;
    (void)n;
    struct process *p = rmi_caller();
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
    RMI_FUNC_DEF("spawn_env", RMI_ACCESS_PUBLIC_RW, pfn_spawn_env, NULL, "(path:str, args:bytes, env:bytes) -> int"),
    RMI_FUNC_DEF("kill", RMI_ACCESS_PUBLIC_RW, pfn_kill, NULL, "(pid:int) -> int"),
    RMI_FUNC_DEF("wait", RMI_ACCESS_PUBLIC_RW, pfn_wait, NULL, "(pid:int) -> int"),
    RMI_FUNC_DEF("wait_try", RMI_ACCESS_PUBLIC_RW, pfn_wait_try, NULL, "(pid:int) -> int"),
    RMI_FUNC_DEF("exit", RMI_ACCESS_PUBLIC_RW, pfn_exit, NULL, "(code:int)"),
    RMI_SYM_LAST,
};

RMI_SPACE_REGISTER(process, "RMI processes and execution", RMI_ACCESS_PUBLIC_READ, process_syms);
