// SPDX-License-Identifier: MIT
// Copyright (c) 2026 korbolajnennikolaj

#include "components/RMI/rmi_spaces.h"
#include "components/RMI/rmi_internal.h"
#include "components/Memory/heap.h"
#include "components/logger.h"
#include "kernel/proc/process.h"
#include "kernel/scheduler/spinlock.h"
#include "kernel/scheduler/scheduler.h"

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

#define PS_BLOB_MAX (16u * 1024u)

static int split_bytes(const rmi_value_t *a, int n, int i, char **buf, const char *out[], int max, int strict) {
    *buf = NULL;
    if (!a || i >= n) return strict ? RMI_ERR_INVAL : 0;
    if (a[i].type != RMI_BYTES) return RMI_ERR_INVAL;
    uint32_t len = a[i].u.b.len;
    if (!len) return 0;
    if (!a[i].u.b.data) return RMI_ERR_INVAL;
    if (len > PS_BLOB_MAX) return RMI_ERR_TOOBIG;
    char *copy = kmalloc((size_t)len + 1);
    if (!copy) return RMI_ERR_NOMEM;
    memcpy(copy, a[i].u.b.data, len);
    copy[len] = '\0';
    if (strict && copy[len - 1]) {
        kfree(copy);
        return RMI_ERR_INVAL;
    }
    uint32_t at = 0;
    int count = 0;
    while (at < len) {
        uint32_t start = at;
        while (at < len && copy[at] != '\0') at++;
        if (strict || at > start) {
            if (count == max) {
                kfree(copy);
                return RMI_ERR_TOOBIG;
            }
            out[count++] = copy + start;
        }
        at++;
    }
    *buf = copy;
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
    struct process *p = proc_find_any_pid_ref(pid);
    if (!p) return RMI_ERR_NOENT;
    if (self && pid != self->pid && p->ppid != self->pid) {
        proc_put(p);
        return RMI_ERR_ACCESS;
    }
    char line[640], cwd[PROC_PATH_MAX];
    proc_cwd_copy(p, cwd);
    snprintf(line, sizeof(line), "pid=%d ppid=%d threads=%d abi=%s name=%s exe=%s cwd=%s done=%d", p->pid, p->ppid,
             p->threads, p->abi == PROC_ABI_LINUX ? "linux" : "rmi", p->name, p->exe, cwd, p->done ? 1 : 0);
    proc_put(p);
    return ret_str(ret, cap, line);
}

#define PS_CHILD_MAX 256

/* A slot is reserved before starting the process. It owns the spawn
 * reference until exactly one successful wait or parent teardown. */
struct ps_child {
    int ppid;
    int pid;
    struct process *proc;
};

static struct ps_child ps_children[PS_CHILD_MAX];
static spinlock_t ps_child_lock = SPINLOCK_INIT;

static int ps_reserve(struct process *parent) {
    int owner = parent ? parent->pid : -1;
    int slot = RMI_ERR_NOSPACE;
    uint64_t f = spin_lock_irqsave(&ps_child_lock);
    if (parent && (__atomic_load_n(&parent->exiting, __ATOMIC_ACQUIRE) ||
        __atomic_load_n(&parent->threads, __ATOMIC_ACQUIRE) <= 0)) {
        slot = RMI_ERR_INTR;
    } else {
        for (int i = 0; i < PS_CHILD_MAX; i++) {
            if (ps_children[i].ppid) continue;
            ps_children[i].ppid = owner;
            ps_children[i].pid = -1;
            slot = i;
            break;
        }
    }
    spin_unlock_irqrestore(&ps_child_lock, f);
    return slot;
}

static int ps_publish(int slot, int ppid, struct process *p) {
    int kept = 0;
    uint64_t f = spin_lock_irqsave(&ps_child_lock);
    struct ps_child *c = &ps_children[slot];
    if (c->ppid == ppid && c->pid == -1) {
        if (p) {
            c->pid = p->pid;
            c->proc = p;
            kept = 1;
        } else {
            memset(c, 0, sizeof(*c));
        }
    }
    spin_unlock_irqrestore(&ps_child_lock, f);
    return kept;
}

static int ps_child_wait(int self_pid, int pid, int block, int *status) {
    int owner = self_pid ? self_pid : -1;
    struct process *p = NULL;
    uint64_t f = spin_lock_irqsave(&ps_child_lock);
    for (int i = 0; i < PS_CHILD_MAX; i++) {
        struct ps_child *c = &ps_children[i];
        if (c->ppid == owner && c->pid == pid && c->proc) {
            p = c->proc;
            __atomic_fetch_add(&p->refs, 1, __ATOMIC_ACQ_REL);
            break;
        }
    }
    spin_unlock_irqrestore(&ps_child_lock, f);
    if (!p) return RMI_ERR_NOENT;
    int st;
    if (block) {
        struct process *parent = rmi_caller();
        while (!__atomic_load_n(&p->done, __ATOMIC_ACQUIRE)) {
            struct task *t = current_task();
            if ((t && t->kill_pending) ||
                (parent && (__atomic_load_n(&parent->exiting, __ATOMIC_ACQUIRE) ||
                            __atomic_load_n(&parent->threads, __ATOMIC_ACQUIRE) <= 0))) {
                proc_put(p);
                return RMI_ERR_INTR;
            }
            scheduler_wait((void *)p, &p->done, 100);
        }
    } else if (!__atomic_load_n(&p->done, __ATOMIC_ACQUIRE)) {
        proc_put(p);
        return 0;
    }
    st = p->exit_code;

    int removed = 0;
    f = spin_lock_irqsave(&ps_child_lock);
    for (int i = 0; i < PS_CHILD_MAX; i++) {
        struct ps_child *c = &ps_children[i];
        if (c->ppid == owner && c->pid == pid && c->proc == p) {
            memset(c, 0, sizeof(*c));
            removed = 1;
            break;
        }
    }
    spin_unlock_irqrestore(&ps_child_lock, f);
    proc_put(p);
    if (!removed) return RMI_ERR_NOENT;
    proc_put(p);
    *status = st;
    return 1;
}

void rmi_space_process_on_exit(struct process *p) {
    if (!p) return;
    for (int i = 0; i < PS_CHILD_MAX; i++) {
        struct process *child = NULL;
        uint64_t f = spin_lock_irqsave(&ps_child_lock);
        if (ps_children[i].ppid == p->pid) {
            child = ps_children[i].proc;
            memset(&ps_children[i], 0, sizeof(ps_children[i]));
        }
        spin_unlock_irqrestore(&ps_child_lock, f);
        proc_put(child);
    }
}

static int spawn_error(int r) {
    switch (r) {
        case -LX_ENOENT: return RMI_ERR_NOENT;
        case -LX_ENOMEM: return RMI_ERR_NOMEM;
        case -LX_EACCES: return RMI_ERR_ACCESS;
        case -LX_EPERM: return RMI_ERR_PERM;
        case -LX_E2BIG:
        case -LX_ENAMETOOLONG: return RMI_ERR_TOOBIG;
        case -LX_ENOTDIR:
        case -LX_EINVAL: return RMI_ERR_INVAL;
        case -LX_EAGAIN: return RMI_ERR_BUSY;
        default: return RMI_ERR_IO;
    }
}

static int spawn_common(const rmi_value_t *a, int n, rmi_value_t *ret, int cap, int mode) {
    if (cap < 1) return RMI_ERR_TOOBIG;
    const char *path = arg_str(a, n, 0, NULL);
    if (!path || !path[0]) return RMI_ERR_INVAL;
    const char *cwd = mode == 2 ? arg_str(a, n, 3, NULL) : NULL;
    if (mode == 2 && !cwd) return RMI_ERR_INVAL;
    if (cwd && !cwd[0]) cwd = NULL;
    const char *arg0 = mode == 2 && n > 4 ? arg_str(a, n, 4, NULL) : path;
    if (!arg0 || (mode == 2 && n > 5)) return RMI_ERR_INVAL;
    if (strlen(arg0) >= PS_BLOB_MAX) return RMI_ERR_TOOBIG;
    char *args = NULL, *env = NULL;
    const char *argv[PROC_MAX_ARGS], *envp[PROC_MAX_ARGS + 1];
    int argc = split_bytes(a, n, 1, &args, argv + 1, PROC_MAX_ARGS - 2, mode == 2);
    if (argc < 0) return argc;
    int envc = mode ? split_bytes(a, n, 2, &env, envp, PROC_MAX_ARGS, mode == 2) : 0;
    if (envc < 0) {
        kfree(args);
        return envc;
    }
    argv[0] = arg0;
    argv[argc + 1] = NULL;
    envp[envc] = NULL;
    struct process *parent = rmi_caller(), *p = NULL;
    int slot = ps_reserve(parent);
    int r = slot;
    if (slot >= 0) {
        int ppid = parent ? parent->pid : -1;
        int pid;
        size_t image_len = 0;
        const void *image = mode == 2 && argc > 0 && !strcmp(path, RMI_SCRIPT_SERVANT) &&
                            !strcmp(argv[1], "--python-worker") ? rmi_script_image(&image_len) : NULL;
        if (image)
            pid = proc_spawn_image_as_cwd(parent, image, image_len, path, argc + 1, argv, envc, envp,
                                           PROC_ABI_RMI, &p, cwd);
        else
            pid = proc_spawn_as_cwd(parent, path, argc + 1, argv, envc, envp, PROC_ABI_RMI, &p, cwd);
        if (pid < 0) {
            ps_publish(slot, ppid, NULL);
            r = spawn_error(pid);
        } else if (!ps_publish(slot, ppid, p)) {
            proc_put(p);
            r = RMI_ERR_INTR;
        } else {
            r = ret_int(ret, cap, pid);
        }
    }
    kfree(args);
    kfree(env);
    return r;
}

static int pfn_spawn(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    return spawn_common(a, n, ret, cap, 0);
}

static int pfn_spawn_env(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    return spawn_common(a, n, ret, cap, 1);
}

static int pfn_spawn_options(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    if (n != 4) return RMI_ERR_INVAL;
    return spawn_common(a, n, ret, cap, 2);
}

static int pfn_spawn_argv(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    if (n != 5) return RMI_ERR_INVAL;
    return spawn_common(a, n, ret, cap, 2);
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
    proc_kill(p, PROC_EXIT_SIGNAL | LX_SIGKILL);
    proc_put(p);
    return ret_int(ret, cap, 0);
}

static int pfn_wait(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    struct process *self = rmi_caller();
    int self_pid = self ? self->pid : 0;
    int pid = (int)arg_int(a, n, 0, -1);
    if (pid <= 0 || pid == self_pid) return RMI_ERR_INVAL;
    if (cap < 1) return RMI_ERR_TOOBIG;
    int status = 0;
    int r = ps_child_wait(self_pid, pid, 1, &status);
    if (r != RMI_ERR_NOENT) return r > 0 ? ret_int(ret, cap, status) : r;
    struct process *p = proc_find_pid_ref(pid);
    if (!p) return RMI_ERR_NOENT;
    int mine = p->ppid == self_pid;
    proc_put(p);
    return mine ? RMI_ERR_NOENT : RMI_ERR_ACCESS;
}

static int pfn_wait_try(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    struct process *self = rmi_caller();
    int self_pid = self ? self->pid : 0;
    int pid = (int)arg_int(a, n, 0, -1);
    if (pid <= 0 || pid == self_pid) return RMI_ERR_INVAL;
    if (cap < 1) return RMI_ERR_TOOBIG;
    int status = 0;
    int r = ps_child_wait(self_pid, pid, 0, &status);
    if (r != RMI_ERR_NOENT) return r > 0 ? ret_int(ret, cap, status) : r == 0 ? ret_int(ret, cap, -1) : r;
    struct process *p = proc_find_pid_ref(pid);
    if (!p) return ret_int(ret, cap, -2);
    int mine = p->ppid == self_pid;
    proc_put(p);
    return mine ? ret_int(ret, cap, -2) : RMI_ERR_ACCESS;
}

static int pfn_exit(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    (void)ret;
    (void)cap;
    int code = (int)arg_int(a, n, 0, 0);
    struct process *self = proc_current();
    if (!self) return RMI_ERR_PERM;
    proc_exit_group(code & 0xFF);
    return 0;
}

static int pfn_self(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    (void)a;
    (void)n;
    struct process *p = rmi_caller();
    if (!p) return RMI_ERR_PERM;
    char line[640], cwd[PROC_PATH_MAX];
    proc_cwd_copy(p, cwd);
    snprintf(line, sizeof(line), "pid=%d ppid=%d threads=%d abi=%s name=%s exe=%s cwd=%s", p->pid, p->ppid, p->threads,
             p->abi == PROC_ABI_LINUX ? "linux" : "rmi", p->name, p->exe, cwd);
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
    RMI_FUNC_DEF("spawn_options", RMI_ACCESS_PUBLIC_RW, pfn_spawn_options, NULL, "(path:str, args:bytes, env:bytes, cwd:str) -> int"),
    RMI_FUNC_DEF("spawn_argv", RMI_ACCESS_PUBLIC_RW, pfn_spawn_argv, NULL, "(path:str, args:bytes, env:bytes, cwd:str, argv0:str) -> int"),
    RMI_FUNC_DEF("kill", RMI_ACCESS_PUBLIC_RW, pfn_kill, NULL, "(pid:int) -> int"),
    RMI_FUNC_DEF("wait", RMI_ACCESS_PUBLIC_RW, pfn_wait, NULL, "(pid:int) -> int"),
    RMI_FUNC_DEF("wait_try", RMI_ACCESS_PUBLIC_RW, pfn_wait_try, NULL, "(pid:int) -> int"),
    RMI_FUNC_DEF("exit", RMI_ACCESS_PUBLIC_RW, pfn_exit, NULL, "(code:int)"),
    RMI_SYM_LAST,
};

RMI_SPACE_REGISTER(process, "RMI processes and execution", RMI_ACCESS_PUBLIC_READ, process_syms);
