// SPDX-License-Identifier: MIT
// Copyright (c) 2026 korbolajnennikolaj

// rmi_scriptproc.c — script implementations of spaces run in a process.
//
// A space whose .rmi says `@lang lua` or `@lang python` and names a script
// used to run its interpreter inside the kernel, on the thread of whoever
// called the space: no process of its own and no pid, and a long callback
// delayed its caller.  Now the kernel starts the image
// /rmi-script-servant for it (userspace/rmi/examples/script_servant.c), a
// ring-3 process whose whole program is a loop around two doorbells:
//
//   SCRIPT_ATTACH  name of the space   the process becomes the servant of
//                                      the space
//   SCRIPT_SERVE                        run the next queued piece of work
//                                      (a call, the load of the script,
//                                      an event or a completion) in the
//                                      interpreter of this process
//
// A call into the space takes the same road as a call into a binary
// servant (rmi_servant_call): the request is queued, the servant executes
// it on its own thread and replies.  A Lua or Python callback therefore
// runs with the pid of its servant process (rmi.process.self() shows it),
// and a script that blocks or fails neither blocks nor crashes its caller.
//
// Lua: every script space gets a process of its own, because its
// interpreter is created per space anyway.  MicroPython has a single
// interpreter in the kernel (one heap, one VM state), so all Python script
// spaces share one servant process; a further Python space sends its load
// request to the process that is already up.
//
// Without the servant image (a built-in filesystem without it) the script
// is loaded into the kernel as before.

#include "rmi_internal.h"
#include "components/Memory/heap.h"
#include "components/logger.h"
#include "kernel/proc/linux_abi.h"
#include "kernel/proc/process.h"
#include "kernel/scheduler/scheduler.h"
#include "kernel/scheduler/task.h"

#include <string.h>

bool rmi_script_lang(int lang) {
    return lang == RMI_LANG_LUA || lang == RMI_LANG_PYTHON;
}

/* Every script servant waits here between two requests; a new request, an
 * event or a completion wakes them all and each looks for work of its own. */
static volatile int script_wake;

void rmi_servant_wake(void) {
    scheduler_wake_all((void *)&script_wake);
}

/* The process that runs the one interpreter of a singleton runtime (the
 * space `skip` is left out: it is about to get a servant of its own). */
static struct process *singleton_servant(const struct rmi_runtime_ops *ops, struct rmi_space *skip) {
    rmi_space_t ids[RMI_MAX_SPACES];
    int n = rmi_list(0, ids, RMI_MAX_SPACES);
    struct process *found = NULL;
    for (int i = 0; i < n && !found; i++) {
        struct rmi_space *s = rmi_space_ref(ids[i]);
        if (!s) continue;
        struct rmi_servant *srv = s->srv;
        if (s != skip && s->lang == ops->lang && srv && srv->alive && srv->attached) found = srv->proc;
        rmi_space_unref(s);
    }
    return found;
}

/* Runs the top level of the script of sp inside an interpreter that belongs
 * to the servant process of the space. */
static int servant_load(struct rmi_space *sp) {
    const struct rmi_runtime_ops *ops = rmi_runtime_for_lang(sp->lang);
    if (!ops) {
        LOG_WARNING("rmi: no %s runtime registered for '%s'", sp->lang == RMI_LANG_LUA ? "Lua" : "MicroPython", sp->impl);
        return RMI_ERR_NOTLOADED;
    }
    struct rmi_host *h = sp->rt;
    if (!h || h->destroying) {
        h = rmi_host_create(ops->name);
        if (!h) return RMI_ERR_NOMEM;
        /* The interpreter belongs to the servant process from now on: what
         * the script exports is owned by its pid.  A singleton interpreter
         * that a shell command started (no process yet) is taken over. */
        struct process *owner = sp->srv ? sp->srv->proc : NULL;
        if (owner) {
            uint64_t f = spin_lock_irqsave(&rmi_lock);
            if (!h->proc) {
                h->proc = owner;
                h->principal = RMI_PRINCIPAL_PID(owner->pid);
            }
            spin_unlock_irqrestore(&rmi_lock, f);
        }
    }
    int r = rmi_script_load_into(sp, ops, h, sp->impl);
    uint64_t f = rmi_space_lock(sp);
    sp->loaded = r == RMI_OK;
    rmi_space_unlock(sp, f);
    return r;
}

int rmi_script_servant_start(struct rmi_space *sp) {
    const struct rmi_runtime_ops *ops = rmi_runtime_for_lang(sp->lang);
    if (!ops) {
        LOG_WARNING("rmi: no %s runtime registered for '%s'", sp->lang == RMI_LANG_LUA ? "Lua" : "MicroPython", sp->impl);
        return RMI_ERR_NOTLOADED;
    }
    struct rmi_servant *srv = sp->srv;
    if (!(srv && srv->alive && srv->attached)) {
        struct process *shared = ops->singleton ? singleton_servant(ops, sp) : NULL;
        if (shared) {
            /* the interpreter is up in another servant process: join it */
            if (!rmi_servant_attach(sp, shared)) return RMI_ERR_IO;
        } else {
            int r = rmi_servant_start_image(sp, RMI_SCRIPT_SERVANT);
            if (r == RMI_ERR_NOENT) {
                static int told;
                if (!told) {
                    LOG_INFO("rmi: no " RMI_SCRIPT_SERVANT " in the filesystem: script '%s' runs in the kernel", sp->impl);
                    told = 1;
                }
                return rmi_script_load_space(sp, sp->impl);
            }
            if (r != RMI_OK) {
                /* two Python spaces started at once: the process that
                 * attached first is the servant of the single interpreter */
                shared = ops->singleton ? singleton_servant(ops, sp) : NULL;
                if (!shared || !rmi_servant_attach(sp, shared)) return r;
            }
        }
    }
    int r = rmi_servant_load(sp);
    if (r == RMI_ERR_TIMEOUT) {
        /* The servant did not answer: forget it, the next use starts a new
         * one instead of waiting for a process that is gone. */
        uint64_t f = rmi_space_lock(sp);
        if (sp->srv) {
            sp->srv->alive = 0;
            sp->srv->attached = 0;
        }
        rmi_space_unlock(sp, f);
    }
    return r;
}

/* SCRIPT_ATTACH: the servant image the kernel started for sp attaches. */
int rmi_script_attach(struct rmi_space *sp, struct process *proc) {
    if (!sp || !proc) return RMI_ERR_INVAL;
    if (!rmi_script_lang(sp->lang)) return RMI_ERR_PERM;
    const struct rmi_runtime_ops *ops = rmi_runtime_for_lang(sp->lang);
    if (ops && ops->singleton) {
        struct process *owner = singleton_servant(ops, sp);
        if (owner && owner != proc) return RMI_ERR_EXIST;
    }
    return rmi_servant_attach(sp, proc) ? RMI_OK : RMI_ERR_ACCESS;
}

/* A request taken out of the queue of a servant; the arguments are a copy,
 * the request itself may be released by its caller at any time. */
struct rmi_taken {
    int kind;
    uint32_t seq;
    char fn[RMI_NAME_MAX];
    int nargs;
    uint8_t *args;
    uint32_t args_len;
};

static bool servant_take(struct rmi_servant *srv, struct rmi_taken *out) {
    struct rmi_space *sp = srv->sp;
    uint64_t f = rmi_space_lock(sp);
    struct rmi_request *req = srv->head;
    while (req && req->served) req = req->next;
    if (!req) {
        rmi_space_unlock(sp, f);
        return false;
    }
    req->served = 1;
    bool left = false;
    for (struct rmi_request *q = req->next; q; q = q->next)
        if (!q->served) left = true;
    srv->pending = left;
    out->kind = req->kind;
    out->seq = req->seq;
    out->nargs = req->nargs;
    out->args_len = req->args_len;
    out->args = NULL;
    strncpy(out->fn, req->fn, sizeof(out->fn));
    out->fn[sizeof(out->fn) - 1] = '\0';
    if (req->args_len) {
        out->args = kmalloc(req->args_len);
        if (out->args) memcpy(out->args, req->args, req->args_len);
    }
    rmi_space_unlock(sp, f);
    return out->args_len == 0 || out->args != NULL;
}

static int serve_taken(struct rmi_space *sp, struct rmi_servant *srv, struct rmi_taken *t) {
    if (t->kind == RMI_REQ_LOAD) {
        int r = servant_load(sp);
        int rr = rmi_servant_reply(srv, t->seq, r, NULL, 0);
        if (r != RMI_OK) LOG_WARNING("rmi: '%s': script '%s' did not start (%s)", sp->name, sp->impl, rmi_strerror(r));
        return r != RMI_OK ? r : rr;
    }

    rmi_value_t args[RMI_MAX_ARGS], rets[RMI_MAX_RET];
    memset(args, 0, sizeof(args));
    memset(rets, 0, sizeof(rets));
    int nargs = 0, nret = 0;
    int r = rmi_wire_decode(t->args, t->args_len, args, RMI_MAX_ARGS, &nargs);
    struct rmi_host *rt = NULL;
    int cb = 0;
    if (r == RMI_OK) {
        uint64_t f = rmi_space_lock(sp);
        struct rmi_symbol *sym = rmi_sym_find_kind(sp, t->fn, RMI_SYM_FUNC);
        /* only what the interpreter of this servant exported into this space */
        if (sym && sym->host == RMI_HOST_SCRIPT && sym->rt == sp->rt) {
            rt = sym->rt;
            cb = sym->cb;
        }
        rmi_space_unlock(sp, f);
        if (!rt) r = RMI_ERR_NOIMPL;
    }
    if (r == RMI_OK) r = rmi_script_call(rt, cb, args, nargs, rets, RMI_MAX_RET, &nret);
    for (int i = 0; i < nargs; i++) rmi_value_free(&args[i]);

    uint8_t *buf = NULL;
    uint32_t len = 0;
    if (r == RMI_OK) {
        int size = rmi_wire_size(rets, nret);
        if (size < 0) r = size;
        else {
            buf = kmalloc((size_t)size ? (size_t)size : 1);
            if (!buf) r = RMI_ERR_NOMEM;
            else len = (uint32_t)rmi_wire_encode(buf, (uint32_t)size, rets, nret);
        }
    }
    for (int i = 0; i < nret; i++) rmi_value_free(&rets[i]);
    int rr = rmi_servant_reply(srv, t->seq, r, buf, len);
    kfree(buf);
    return r != RMI_OK ? r : rr;
}

/* One piece of work of the servants of proc: the first queued request whose
 * interpreter is free, else a queued event or completion. */
static bool serve_one(struct process *proc) {
    struct rmi_space *mine[RMI_MAX_SPACES];
    int n = rmi_servants_of(proc, mine, RMI_MAX_SPACES);
    for (int i = 0; i < n; i++) {
        struct rmi_space *sp = mine[i];
        /* An interpreter that another task is using right now (a Python
         * command of the shell in the one MicroPython runtime) is left
         * alone: the request stays queued until that task is done. */
        if (sp->rt && !rmi_host_runnable(sp->rt)) continue;
        struct rmi_taken t;
        if (!servant_take(sp->srv, &t)) continue;
        int r = serve_taken(sp, sp->srv, &t);
        kfree(t.args);
        if (r != RMI_OK) return true;
    }
    struct rmi_host *hosts[RMI_MAX_HOSTS];
    int nh = rmi_hosts_of_process(proc, hosts, RMI_MAX_HOSTS);
    for (int i = 0; i < nh; i++)
        if (rmi_host_pump(hosts[i]) > 0) return true;
    return false;
}

/* SCRIPT_SERVE: hand the thread of the servant process to its interpreters
 * until one request, event or completion has been run. */
int rmi_script_serve(struct process *proc, uint32_t timeout_ms) {
    uint64_t waited = 0;
    for (;;) {
        if (serve_one(proc)) return RMI_OK;
        struct rmi_space *mine[1];
        struct task *t = current_task();
        if (rmi_servants_of(proc, mine, 1) == 0) return RMI_ERR_NOTLOADED;
        if (t && t->kill_pending) return RMI_ERR_INTR;
        if (timeout_ms != RMI_WAIT_FOREVER && waited >= timeout_ms) return RMI_ERR_TIMEOUT;
        scheduler_wait((void *)&script_wake, &script_wake, 20);
        waited += 20;
    }
}
