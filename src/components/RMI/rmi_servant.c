// SPDX-License-Identifier: MIT
// Copyright (c) 2026 korbolajnennikolaj

#include "rmi_internal.h"
#include "components/Memory/heap.h"
#include "components/logger.h"
#include "kernel/proc/linux_abi.h"
#include "kernel/proc/process.h"
#include "kernel/scheduler/scheduler.h"
#include "kernel/scheduler/task.h"

#include <string.h>

#define RMI_MAX_SERVANTS RMI_MAX_SPACES

static struct rmi_servant *servants[RMI_MAX_SERVANTS];

static struct rmi_space *spawning_space;

int rmi_servant_spawning(struct rmi_space *sp) {
    uint64_t f = spin_lock_irqsave(&rmi_lock);
    int s = spawning_space == sp;
    spin_unlock_irqrestore(&rmi_lock, f);
    return s;
}

static int stopped(void) {
    struct task *t = current_task();
    return t && t->kill_pending;
}

static void list_remove(struct rmi_servant *srv, struct rmi_request *req) {
    struct rmi_request **pp = &srv->head;
    while (*pp && *pp != req) pp = &(*pp)->next;
    if (*pp) *pp = req->next;
    if (srv->tail == req) {
        struct rmi_request *t = srv->head;
        while (t && t->next) t = t->next;
        srv->tail = t;
    }
    req->next = NULL;
}

static void fail_all_locked(struct rmi_servant *srv, int status) {
    struct rmi_request *req = srv->head;
    srv->head = srv->tail = NULL;
    srv->pending = 0;
    while (req) {
        struct rmi_request *next = req->next;
        req->next = NULL;
        req->status = status;
        req->nret = 0;
        __atomic_store_n(&req->replied, 1, __ATOMIC_RELEASE);
        scheduler_wake_all((void *)&req->replied);
        req = next;
    }
}

static void request_free(struct rmi_request *req) {
    if (!req) return;
    kfree(req->args);
    kfree(req->rets);
    kfree(req);
}

static int spawn_error(int lx) {
    if (lx == -LX_ENOENT) return RMI_ERR_NOENT;
    if (lx == -LX_ENOMEM) return RMI_ERR_NOMEM;
    if (lx == -LX_E2BIG) return RMI_ERR_TOOBIG;
    return RMI_ERR_IO;
}

void rmi_servant_stop(struct rmi_space *sp) {
    if (!sp) return;
    uint64_t f = spin_lock_irqsave(&rmi_lock);
    struct rmi_servant *srv = sp->srv;
    if (!srv) {
        spin_unlock_irqrestore(&rmi_lock, f);
        return;
    }
    int alive = srv->alive;
    srv->stopping = 1;
    srv->attached = 0;
    fail_all_locked(srv, RMI_ERR_NOTLOADED);
    spin_unlock_irqrestore(&rmi_lock, f);
    if (alive) {
        proc_kill(srv->proc, 0);
        for (int i = 0; i < 400 && srv->alive; i++) scheduler_sleep_ms(5);
        if (srv->alive) LOG_WARNING("rmi: '%s': servant '%s' did not exit on stop", sp->name, sp->impl);
    }
    sp->loaded = 0;
}

void rmi_servant_release(struct rmi_space *sp) {
    if (!sp) return;
    rmi_servant_stop(sp);
    uint64_t f = spin_lock_irqsave(&rmi_lock);
    struct rmi_servant *srv = sp->srv;
    sp->srv = NULL;
    if (srv) {
        for (int i = 0; i < RMI_MAX_SERVANTS; i++)
            if (servants[i] == srv) servants[i] = NULL;
    }
    spin_unlock_irqrestore(&rmi_lock, f);
    kfree(srv);
}

int rmi_servant_start(struct rmi_space *sp) {
    if (!sp->impl[0]) return RMI_ERR_NOIMPL;
    uint64_t f = spin_lock_irqsave(&rmi_lock);
    struct rmi_servant *srv = sp->srv;
    int ready = srv && srv->alive && srv->attached && !srv->stopping;
    spin_unlock_irqrestore(&rmi_lock, f);
    if (ready) return RMI_OK;

    rmi_servant_stop(sp);
    srv = sp->srv;
    if (!srv) {
        srv = kmalloc(sizeof(*srv));
        if (!srv) return RMI_ERR_NOMEM;
        memset(srv, 0, sizeof(*srv));
        srv->sp = sp;
        f = spin_lock_irqsave(&rmi_lock);
        int slot = -1;
        for (int i = 0; i < RMI_MAX_SERVANTS && slot < 0; i++)
            if (!servants[i]) slot = i;
        if (slot < 0 || sp->srv) {
            spin_unlock_irqrestore(&rmi_lock, f);
            kfree(srv);
            return sp->srv ? RMI_OK : RMI_ERR_NOSPACE;
        }
        servants[slot] = srv;
        sp->srv = srv;
        spin_unlock_irqrestore(&rmi_lock, f);
    }

    srv->head = srv->tail = NULL;
    srv->seq = 0;
    srv->pending = 0;
    const char *argv[2] = { sp->impl, sp->name };
    struct process *p = NULL;
    f = spin_lock_irqsave(&rmi_lock);
    spawning_space = sp;
    spin_unlock_irqrestore(&rmi_lock, f);
    int r = proc_spawn_abi(sp->impl, 2, argv, 0, NULL, PROC_ABI_RMI, &p);
    if (r < 0) {
        f = spin_lock_irqsave(&rmi_lock);
        spawning_space = NULL;
        spin_unlock_irqrestore(&rmi_lock, f);
        LOG_WARNING("rmi: '%s': cannot start servant '%s' (errno %d)", sp->name, sp->impl, -r);
        return spawn_error(r);
    }
    f = spin_lock_irqsave(&rmi_lock);
    srv->proc = p;
    srv->spawned = 1;
    srv->alive = 1;
    srv->attached = 0;
    srv->stopping = 0;
    spawning_space = NULL;
    spin_unlock_irqrestore(&rmi_lock, f);

    uint64_t waited = 0;
    while (!__atomic_load_n(&srv->attached, __ATOMIC_ACQUIRE) && srv->alive && waited < RMI_ATTACH_TIMEOUT_MS) {
        scheduler_wait((void *)&srv->attached, &srv->attached, 50);
        waited += 50;
    }
    if (!srv->attached) {
        int err = srv->alive ? RMI_ERR_TIMEOUT : RMI_ERR_IO;
        LOG_WARNING("rmi: '%s': servant '%s' did not attach (%s)", sp->name, sp->impl,
                    srv->alive ? "timeout" : "exited");
        rmi_servant_stop(sp);
        return err;
    }
    LOG_INFO("rmi: '%s': servant '%s' attached (pid %d)", sp->name, sp->impl, p->pid);
    return RMI_OK;
}

struct rmi_servant *rmi_servant_attach(struct rmi_space *sp, struct process *proc) {
    if (!sp || !proc) return NULL;
    uint64_t f = spin_lock_irqsave(&rmi_lock);
    struct rmi_servant *srv = sp->srv;
    if (srv && srv->alive && srv->proc != proc) {
        spin_unlock_irqrestore(&rmi_lock, f);
        return NULL;
    }
    if (!srv) {
        srv = kmalloc(sizeof(*srv));
        if (!srv) {
            spin_unlock_irqrestore(&rmi_lock, f);
            return NULL;
        }
        memset(srv, 0, sizeof(*srv));
        srv->sp = sp;
        int slot = -1;
        for (int i = 0; i < RMI_MAX_SERVANTS && slot < 0; i++)
            if (!servants[i]) slot = i;
        if (slot < 0) {
            spin_unlock_irqrestore(&rmi_lock, f);
            kfree(srv);
            return NULL;
        }
        servants[slot] = srv;
        sp->srv = srv;
    }
    if (!(srv->alive && srv->proc == proc)) {
        srv->proc = proc;
        srv->spawned = 0;
    }
    srv->alive = 1;
    srv->attached = 1;
    srv->stopping = 0;
    scheduler_wake_all((void *)&srv->attached);
    spin_unlock_irqrestore(&rmi_lock, f);
    return srv;
}

void rmi_servant_detach(struct rmi_servant *srv) {
    if (!srv) return;
    uint64_t f = spin_lock_irqsave(&rmi_lock);
    srv->attached = 0;
    fail_all_locked(srv, RMI_ERR_NOTLOADED);
    if (srv->sp) srv->sp->loaded = 0;
    spin_unlock_irqrestore(&rmi_lock, f);
}

void rmi_proc_exit_hook(struct process *p) {
    if (!p) return;
    int puts = 0;
    uint64_t f = spin_lock_irqsave(&rmi_lock);
    for (int i = 0; i < RMI_MAX_SERVANTS; i++) {
        struct rmi_servant *srv = servants[i];
        if (!srv || srv->proc != p) continue;
        srv->alive = 0;
        srv->attached = 0;
        srv->stopping = 0;
        fail_all_locked(srv, RMI_ERR_CALLBACK);
        if (srv->sp) srv->sp->loaded = 0;
        if (srv->spawned) {
            srv->spawned = 0;
            puts++;
        }
        scheduler_wake_all((void *)&srv->attached);
    }
    spin_unlock_irqrestore(&rmi_lock, f);
    rmi_event_drop_process(p);
    rmi_future_drop_process(p);
    while (puts-- > 0) proc_put(p);
}

int rmi_servant_call(struct rmi_space *sp, int sym_index, rmi_principal_t caller, const rmi_value_t *args,
                     int nargs, rmi_value_t *ret, int cap, int *nret) {
    if (nret) *nret = 0;
    struct rmi_servant *srv = sp->srv;
    if (!srv || !srv->attached || !srv->alive) {
        int r = rmi_ensure_loaded(sp);
        if (r != RMI_OK) return r;
        srv = sp->srv;
        if (!srv || !srv->attached || !srv->alive) return RMI_ERR_NOTLOADED;
    }
    if (sym_index < 0 || sym_index >= sp->nsyms) return RMI_ERR_NOENT;

    int size = rmi_wire_size(args, nargs);
    if (size < 0) return size;
    struct rmi_request *req = kmalloc(sizeof(*req));
    if (!req) return RMI_ERR_NOMEM;
    memset(req, 0, sizeof(*req));
    req->args = kmalloc((size_t)size);
    if (!req->args) {
        kfree(req);
        return RMI_ERR_NOMEM;
    }
    req->args_len = (uint32_t)rmi_wire_encode(req->args, (uint32_t)size, args, nargs);
    req->nargs = nargs;
    req->caller = caller;
    strncpy(req->fn, sp->syms[sym_index].name, sizeof(req->fn) - 1);

    uint64_t f = spin_lock_irqsave(&rmi_lock);
    if (!srv->attached || !srv->alive) {
        spin_unlock_irqrestore(&rmi_lock, f);
        request_free(req);
        return RMI_ERR_NOTLOADED;
    }
    req->seq = ++srv->seq;
    if (srv->tail) srv->tail->next = req;
    else srv->head = req;
    srv->tail = req;
    srv->pending = 1;
    scheduler_wake_all((void *)&srv->pending);
    spin_unlock_irqrestore(&rmi_lock, f);

    uint64_t waited = 0;
    int intr = 0;
    while (!__atomic_load_n(&req->replied, __ATOMIC_ACQUIRE)) {
        if (waited >= RMI_CALL_TIMEOUT_MS) break;
        if (stopped()) {
            intr = 1;
            break;
        }
        scheduler_wait((void *)&req->replied, &req->replied, 100);
        waited += 100;
    }

    f = spin_lock_irqsave(&rmi_lock);
    int status = req->status;
    uint8_t *rets = req->rets;
    uint32_t rets_len = req->rets_len;
    req->rets = NULL;
    if (!__atomic_load_n(&req->replied, __ATOMIC_ACQUIRE)) {
        list_remove(srv, req);
        bool left = false;
        for (struct rmi_request *q = srv->head; q; q = q->next)
            if (!q->served) left = true;
        srv->pending = left;
        status = intr ? RMI_ERR_INTR : RMI_ERR_TIMEOUT;
        rets = NULL;
        rets_len = 0;
    }
    spin_unlock_irqrestore(&rmi_lock, f);

    int n = 0;
    if (status == RMI_OK) {
        status = rmi_wire_decode(rets, rets_len, ret, cap, &n);
        if (status != RMI_OK) n = 0;
    }
    kfree(rets);
    request_free(req);
    if (nret) *nret = n;
    return status;
}

int rmi_servant_recv(struct rmi_servant *srv, uint32_t timeout_ms, struct rmi_msg *msg, uint8_t *buf, uint32_t cap) {
    if (!srv || !msg) return RMI_ERR_INVAL;
    uint64_t waited = 0;
    for (;;) {
        uint64_t f = spin_lock_irqsave(&rmi_lock);
        struct rmi_request *req = srv->head;
        while (req && req->served) req = req->next;
        if (req) {
            if (req->args_len > cap) {
                spin_unlock_irqrestore(&rmi_lock, f);
                return RMI_ERR_TOOBIG;
            }
            req->served = 1;
            bool left = false;
            for (struct rmi_request *q = req->next; q; q = q->next)
                if (!q->served) left = true;
            srv->pending = left;
            uint32_t n = req->args_len;
            if (n && buf) memcpy(buf, req->args, n);
            msg->op = RMI_OP_RECV;
            msg->buf_len = n;
            msg->aux[0] = req->seq;
            msg->aux[1] = (uint64_t)(uint32_t)req->nargs;
            strncpy(msg->name, req->fn, sizeof(msg->name) - 1);
            msg->name[sizeof(msg->name) - 1] = '\0';
            spin_unlock_irqrestore(&rmi_lock, f);
            return RMI_OK;
        }
        int alive = srv->alive && srv->attached && !srv->stopping;
        int pending = srv->pending;
        spin_unlock_irqrestore(&rmi_lock, f);
        if (!alive) return RMI_ERR_NOTLOADED;
        if (stopped()) return RMI_ERR_INTR;
        if (!pending) {
            if (timeout_ms != RMI_WAIT_FOREVER && waited >= timeout_ms) return RMI_ERR_TIMEOUT;
            scheduler_wait((void *)&srv->pending, &srv->pending, 50);
            waited += 50;
        }
    }
}

int rmi_servant_reply(struct rmi_servant *srv, uint32_t seq, int status, const uint8_t *buf, uint32_t len) {
    if (!srv) return RMI_ERR_INVAL;
    uint8_t *copy = NULL;
    if (status == RMI_OK && len) {
        copy = kmalloc(len);
        if (!copy) return RMI_ERR_NOMEM;
        memcpy(copy, buf, len);
    }
    uint64_t f = spin_lock_irqsave(&rmi_lock);
    struct rmi_request *req = srv->head;
    while (req && req->seq != seq) req = req->next;
    if (!req) {
        spin_unlock_irqrestore(&rmi_lock, f);
        kfree(copy);
        return RMI_ERR_NOENT;
    }
    list_remove(srv, req);
    req->status = status;
    req->rets = copy;
    req->rets_len = status == RMI_OK ? len : 0;
    __atomic_store_n(&req->replied, 1, __ATOMIC_RELEASE);
    scheduler_wake_all((void *)&req->replied);
    spin_unlock_irqrestore(&rmi_lock, f);
    return RMI_OK;
}
