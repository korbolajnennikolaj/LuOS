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

/* Splits a NUL-separated bytes value (the format of `args` and `env`) into
 * at most `max` pointers into that value; empty entries are skipped. */
static int split_bytes(const rmi_value_t *a, int n, int i, const char *out[], int max) {
    if (!a || i < 0 || i >= n || a[i].type != RMI_BYTES || !a[i].u.b.data) return 0;
    const char *data = (const char *)a[i].u.b.data;
    uint32_t len = a[i].u.b.len, at = 0;
    int count = 0;
    while (at < len && count < max) {
        uint32_t start = at;
        while (at < len && data[at] != '\0') at++;
        if (at > start) out[count++] = data + start;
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

/* ---- Collectable children -------------------------------------------------- */

#define PS_CHILD_MAX 256

/* One child handed out by `spawn` / `spawn_env` whose exit status its parent
 * has not collected yet.  While the child runs, `proc` holds a reference that
 * keeps its status readable.  When the child exits, rmi_space_process_on_exit()
 * copies the status into `status`, sets `has_status` and releases that
 * reference, so an uncollected child costs no kernel process slot. */
struct ps_child {
    int pid;
    int ppid;
    struct process *proc; /* NULL once the status has been copied */
    int has_status;
    int status;
};

/* Insertion order: index 0 is the oldest record. */
static struct ps_child ps_children[PS_CHILD_MAX];
static int ps_child_count;
static spinlock_t ps_child_lock = SPINLOCK_INIT;

/* Removes the record at `i`; the table lock must be held. */
static void ps_children_remove(int i) {
    memmove(&ps_children[i], &ps_children[i + 1], sizeof(ps_children[0]) * (size_t)(ps_child_count - i - 1));
    ps_child_count--;
}

/* Keeps the reference that proc_spawn_abi() handed out, so the exit status of
 * `p` stays collectable.  When the table is full the oldest record is dropped
 * and its parent can no longer collect that status. */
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

/* Looks up child `pid` of parent `ppid`.  Returns 1 when the record was found:
 * either the exit status was already captured (the record is removed and
 * `*status` is set), or the child still runs (`*proc` then gets a reference the
 * caller must drop with proc_put()).  Returns 0 when there is no such record. */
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

/* Removes the first record of child `pid` of parent `ppid` (of any child of
 * `ppid` when `pid` is 0) and hands the reference the record held to the
 * caller (`*dead`, NULL when it held none).  Returns 1 when a record was
 * removed. */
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

/* Exit status of child `pid` of `self`, for children handed out by `spawn` and
 * `spawn_env()`.  Returns 1 and sets `*status` once the status was collected
 * (the record is removed and its reference released), 0 while the child still
 * runs (only when `block` is 0), and -1 when `pid` is not a child in the table. */
static int ps_child_wait(struct process *self, int pid, int block, int *status) {
    struct process *p = NULL, *dead = NULL;
    int st = 0;

    if (!ps_child_lookup(pid, self->pid, &st, &p)) return -1;
    if (!p) { /* the child exited before this call: its status was kept */
        *status = st;
        return 1;
    }
    if (block) {
        proc_wait(p, &st); /* p cannot be freed while we hold this reference */
    } else if (!__atomic_load_n(&p->done, __ATOMIC_ACQUIRE)) {
        proc_put(p);
        return 0;
    } else {
        st = p->exit_code;
    }
    proc_put(p);
    ps_child_take(pid, self->pid, &dead);
    proc_put(dead);
    *status = st;
    return 1;
}

/* The process with pid `ppid` exits and will not collect its children anymore:
 * drop their records. */
static void ps_owner_release(int ppid) {
    struct process *dead;
    while (ps_child_take(0, ppid, &dead)) proc_put(dead);
}

/* Runs in the kernel exit path of every process, before it is marked done and
 * released.  When `p` is a collectable child its status is copied into its
 * record and the table's reference on `p` is released.  When `p` has
 * uncollected children their records are dropped. */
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
    struct process *self = proc_current();
    if (!self) return RMI_ERR_PERM;
    const char *path = arg_str(a, n, 0, NULL);
    if (!path) return RMI_ERR_INVAL;
    const char *argv[PROC_MAX_ARGS];
    int argc = 1 + split_bytes(a, n, 1, argv + 1, PROC_MAX_ARGS - 2);
    argv[0] = path;
    argv[argc] = NULL;
    struct process *p = NULL;
    int r = proc_spawn_abi(path, argc, argv, 0, NULL, PROC_ABI_RMI, &p);
    if (r < 0) return r == -LX_ENOENT ? RMI_ERR_NOENT : r == -LX_ENOMEM ? RMI_ERR_NOMEM : RMI_ERR_IO;
    ps_child_add(p); /* keeps the reference: the exit status stays collectable */
    return ret_int(ret, cap, p->pid);
}

static int pfn_spawn_env(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    struct process *self = proc_current();
    if (!self) return RMI_ERR_PERM;
    const char *path = arg_str(a, n, 0, NULL);
    if (!path) return RMI_ERR_INVAL;
    const char *argv[PROC_MAX_ARGS], *envp[PROC_MAX_ARGS + 1];
    int argc = 1 + split_bytes(a, n, 1, argv + 1, PROC_MAX_ARGS - 2);
    argv[0] = path;
    argv[argc] = NULL;
    int envc = split_bytes(a, n, 2, envp, PROC_MAX_ARGS);
    envp[envc] = NULL;
    struct process *p = NULL;
    int r = proc_spawn_abi(path, argc, argv, envc, envp, PROC_ABI_RMI, &p);
    if (r < 0) return r == -LX_ENOENT ? RMI_ERR_NOENT : r == -LX_ENOMEM ? RMI_ERR_NOMEM : RMI_ERR_IO;
    ps_child_add(p); /* keeps the reference: the exit status stays collectable */
    return ret_int(ret, cap, p->pid);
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
    int status = 0;
    if (ps_child_wait(self, pid, 1, &status) > 0) return ret_int(ret, cap, status);
    /* Not a child handed out by spawn / spawn_env(): as before. */
    struct process *p = proc_find_pid_ref(pid);
    if (!p) return RMI_ERR_NOENT;
    if (p->ppid != self->pid) {
        proc_put(p);
        return RMI_ERR_ACCESS;
    }
    proc_wait(p, &status);
    proc_put(p);
    return ret_int(ret, cap, status);
}

/* Non-blocking wait: -2 when the pid is unknown or already reaped, -1 while
 * the process still runs, otherwise its exit status.  A child of spawn /
 * spawn_env keeps its status until it is collected here or with wait(). */
static int pfn_wait_try(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    struct process *self = proc_current();
    if (!self) return RMI_ERR_PERM;
    int pid = (int)arg_int(a, n, 0, -1);
    if (pid == self->pid) return RMI_ERR_INVAL;
    int status = 0;
    int r = ps_child_wait(self, pid, 0, &status);
    if (r > 0) return ret_int(ret, cap, status);
    if (r == 0) return ret_int(ret, cap, -1);
    /* Not a child handed out by spawn / spawn_env(): as before.  The kernel
     * keeps no status for such a process and proc_find_pid_ref() skips
     * finished processes, so the table is scanned. */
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
    int mine = p->ppid == self->pid;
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
    if (self) ps_owner_release(self->pid); /* the kernel exit path repeats this */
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
    RMI_FUNC_DEF("spawn_env", RMI_ACCESS_PUBLIC_RW, pfn_spawn_env, NULL, "(path:str, args:bytes, env:bytes) -> int"),
    RMI_FUNC_DEF("kill", RMI_ACCESS_PUBLIC_RW, pfn_kill, NULL, "(pid:int) -> int"),
    RMI_FUNC_DEF("wait", RMI_ACCESS_PUBLIC_RW, pfn_wait, NULL, "(pid:int) -> int"),
    RMI_FUNC_DEF("wait_try", RMI_ACCESS_PUBLIC_RW, pfn_wait_try, NULL, "(pid:int) -> int"),
    RMI_FUNC_DEF("exit", RMI_ACCESS_PUBLIC_RW, pfn_exit, NULL, "(code:int)"),
    RMI_SYM_LAST,
};

RMI_SPACE_REGISTER(process, "RMI processes and execution", RMI_ACCESS_PUBLIC_READ, process_syms);
