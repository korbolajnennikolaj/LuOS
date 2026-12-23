// SPDX-License-Identifier: MIT
// Copyright (c) 2026 korbolajnennikolaj

#include "drivers/GPU/gpu_dmaview.h"
#include "drivers/GPU/gpu_core.h"
#include "rmi_internal.h"
#include "rmi_spaces.h"
#include "components/Memory/heap.h"
#include "components/logger.h"
#include "kernel/proc/linux_abi.h"
#include "kernel/proc/process.h"
#include "kernel/scheduler/scheduler.h"
#include "kernel/scheduler/task.h"

#include <string.h>

#define RMI_MAX_SERVANTS RMI_MAX_SPACES

static struct rmi_servant *servants[RMI_MAX_SERVANTS];

int rmi_servant_spawning(struct rmi_space *sp) {
    uint64_t f = rmi_space_lock(sp);
    int s = sp->spawning;
    rmi_space_unlock(sp, f);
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
    uint64_t f = rmi_space_lock(sp);
    struct rmi_servant *srv = sp->srv;
    if (!srv) {
        rmi_space_unlock(sp, f);
        return;
    }
    int alive = srv->alive;
    int pid = alive && srv->proc ? srv->proc->pid : 0;
    srv->stopping = 1;
    srv->attached = 0;
    fail_all_locked(srv, RMI_ERR_NOTLOADED);
    sp->loaded = 0;
    rmi_space_unlock(sp, f);
    if (alive && pid) {
        struct process *p = proc_find_pid_ref(pid);
        if (!p) return;
        int others = 0;
        uint64_t g = spin_lock_irqsave(&rmi_lock);
        for (int i = 0; i < RMI_MAX_SERVANTS; i++)
            if (servants[i] && servants[i] != srv && servants[i]->alive && servants[i]->proc == p) others++;
        spin_unlock_irqrestore(&rmi_lock, g);
        if (others) {
            f = rmi_space_lock(sp);
            srv->alive = 0;
            rmi_space_unlock(sp, f);
            proc_put(p);
            return;
        }
        proc_kill(p, 0);
        proc_put(p);
        for (int i = 0; i < 400 && srv->alive; i++) scheduler_sleep_ms(5);
        if (srv->alive) LOG_WARNING("rmi: '%s': servant '%s' did not exit on stop", sp->name, sp->impl);
    }
}

void rmi_servant_release(struct rmi_space *sp) {
    if (!sp) return;
    rmi_servant_stop(sp);
    struct rmi_servant *srv = sp->srv;
    if (!srv) return;
    uint64_t g = spin_lock_irqsave(&rmi_lock);
    for (int i = 0; i < RMI_MAX_SERVANTS; i++)
        if (servants[i] == srv) servants[i] = NULL;
    spin_unlock_irqrestore(&rmi_lock, g);
    uint64_t sf = rmi_space_lock(sp);
    sp->srv = NULL;
    rmi_space_unlock(sp, sf);
    kfree(srv);
}

extern const unsigned char rmi_script_image_start[];
extern const unsigned char *const rmi_script_image_end;

const void *rmi_script_image(size_t *len) {
    if (rmi_script_image_end <= rmi_script_image_start) return NULL;
    if (len) *len = (size_t)(rmi_script_image_end - rmi_script_image_start);
    return rmi_script_image_start;
}

static int servant_spawn(struct rmi_space *sp, const char *exe) {
    if (!exe || !exe[0]) return RMI_ERR_NOIMPL;
    uint64_t f = rmi_space_lock(sp);
    struct rmi_servant *srv = sp->srv;
    int ready = srv && srv->alive && srv->attached && !srv->stopping;
    rmi_space_unlock(sp, f);
    if (ready) return RMI_OK;

    rmi_servant_stop(sp);
    f = rmi_space_lock(sp);
    srv = sp->srv;
    if (!srv) {
        rmi_space_unlock(sp, f);
        srv = kmalloc(sizeof(*srv));
        if (!srv) return RMI_ERR_NOMEM;
        memset(srv, 0, sizeof(*srv));
        srv->sp = sp;
        uint64_t g = spin_lock_irqsave(&rmi_lock);
        int slot = -1;
        for (int i = 0; i < RMI_MAX_SERVANTS && slot < 0; i++)
            if (!servants[i]) slot = i;
        f = rmi_space_lock(sp);
        if (slot < 0 || sp->srv) {
            rmi_space_unlock(sp, f);
            spin_unlock_irqrestore(&rmi_lock, g);
            kfree(srv);
            return sp->srv ? RMI_OK : RMI_ERR_NOSPACE;
        }
        servants[slot] = srv;
        sp->srv = srv;
        rmi_space_unlock(sp, f);
        spin_unlock_irqrestore(&rmi_lock, g);
    } else {
        rmi_space_unlock(sp, f);
    }

    f = rmi_space_lock(sp);
    srv->head = srv->tail = NULL;
    srv->seq = 0;
    srv->pending = 0;
    rmi_space_unlock(sp, f);
    const char *argv[2] = {exe, sp->name};
    struct process *p = NULL;
    f = rmi_space_lock(sp);
    sp->spawning = 1;
    sp->spawner = (void *)current_task();
    rmi_space_unlock(sp, f);
    int r;
    size_t img_len = 0;
    const void *img = rmi_script_image(&img_len);
    if (img && strcmp(exe, RMI_SCRIPT_SERVANT) == 0) {
        r = proc_spawn_image(img, img_len, RMI_SCRIPT_SERVANT, 2, argv, 0, NULL, PROC_ABI_RMI, &p);
        if (r < 0) r = proc_spawn_abi(exe, 2, argv, 0, NULL, PROC_ABI_RMI, &p);
    } else {
        r = proc_spawn_abi(exe, 2, argv, 0, NULL, PROC_ABI_RMI, &p);
    }
    if (r < 0) {
        f = rmi_space_lock(sp);
        sp->spawning = 0;
        sp->spawner = NULL;
        rmi_space_unlock(sp, f);
        LOG_WARNING("rmi: '%s': cannot start servant '%s' (errno %d)", sp->name, exe, -r);
        return spawn_error(r);
    }
    int done = __atomic_load_n(&p->done, __ATOMIC_ACQUIRE) ? 1 : 0;
    f = rmi_space_lock(sp);
    if (__atomic_load_n(&p->done, __ATOMIC_ACQUIRE)) done = 1;
    if (done) {
        srv->proc = NULL;
        srv->alive = 0;
        srv->attached = 0;
        srv->stopping = 0;
        sp->spawning = 0;
        sp->spawner = NULL;
        rmi_space_unlock(sp, f);
        proc_put(p);
        return RMI_ERR_IO;
    }
    srv->proc = p;
    srv->spawned = 1;
    if (!srv->attached) {
        srv->alive = 1;
        srv->attached = 0;
    }
    srv->stopping = 0;
    sp->spawning = 0;
    sp->spawner = NULL;
    rmi_space_unlock(sp, f);

    uint64_t waited = 0;
    while (!__atomic_load_n(&srv->attached, __ATOMIC_ACQUIRE) && srv->alive && waited < RMI_ATTACH_TIMEOUT_MS) {
        scheduler_wait((void *)&srv->attached, &srv->attached, 50);
        waited += 50;
    }
    if (!srv->attached) {
        int err = srv->alive ? RMI_ERR_TIMEOUT : RMI_ERR_IO;
        LOG_WARNING("rmi: '%s': servant '%s' did not attach (%s)", sp->name, exe, srv->alive ? "timeout" : "exited");
        rmi_servant_stop(sp);
        return err;
    }
    LOG_INFO("rmi: '%s': servant '%s' attached (pid %d)", sp->name, exe, p->pid);
    return RMI_OK;
}

void rmi_servant_wake(void) {
}

int rmi_servant_start(struct rmi_space *sp) {
    return servant_spawn(sp, sp->impl);
}

int rmi_servant_start_image(struct rmi_space *sp, const char *exe) {
    return servant_spawn(sp, exe);
}

struct rmi_servant *rmi_servant_attach(struct rmi_space *sp, struct process *proc) {
    if (!sp || !proc) return NULL;
    uint64_t g = spin_lock_irqsave(&rmi_lock);
    uint64_t f = rmi_space_lock(sp);
    struct rmi_servant *srv = sp->srv;
    if (srv && srv->alive && srv->proc != proc) {
        rmi_space_unlock(sp, f);
        spin_unlock_irqrestore(&rmi_lock, g);
        return NULL;
    }
    if (!srv) {
        srv = kmalloc(sizeof(*srv));
        if (!srv) {
            rmi_space_unlock(sp, f);
            spin_unlock_irqrestore(&rmi_lock, g);
            return NULL;
        }
        memset(srv, 0, sizeof(*srv));
        srv->sp = sp;
        int slot = -1;
        for (int i = 0; i < RMI_MAX_SERVANTS && slot < 0; i++)
            if (!servants[i]) slot = i;
        if (slot < 0) {
            rmi_space_unlock(sp, f);
            spin_unlock_irqrestore(&rmi_lock, g);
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
    rmi_space_unlock(sp, f);
    scheduler_wake_all((void *)&srv->attached);
    spin_unlock_irqrestore(&rmi_lock, g);
    return srv;
}

void rmi_servant_detach(struct rmi_servant *srv) {
    if (!srv) return;
    uint64_t f = rmi_space_lock(srv->sp);
    srv->attached = 0;
    fail_all_locked(srv, RMI_ERR_NOTLOADED);
    if (srv->sp) srv->sp->loaded = 0;
    rmi_space_unlock(srv->sp, f);
}

void rmi_proc_exit_hook(struct process *p) {
    if (!p) return;
    rmi_space_audio_on_exit(p);
    gpu_vk_scanout_drop(p->pid);
    gpu_scanout_drop(p->pid);
    rmi_stream_drop_process(p);
    rmi_space_process_on_exit(p);
    int puts = 0;
    uint64_t f = spin_lock_irqsave(&rmi_lock);
    for (int i = 0; i < RMI_MAX_SERVANTS; i++) {
        struct rmi_servant *srv = servants[i];
        if (!srv || !srv->sp) continue;
        uint64_t g = rmi_space_lock(srv->sp);
        if (srv->proc != p) {
            rmi_space_unlock(srv->sp, g);
            continue;
        }
        srv->alive = 0;
        srv->attached = 0;
        srv->stopping = 0;
        srv->proc = NULL;
        fail_all_locked(srv, RMI_ERR_CALLBACK);
        srv->sp->loaded = 0;
        if (srv->spawned) {
            srv->spawned = 0;
            puts++;
        }
        rmi_space_unlock(srv->sp, g);
        scheduler_wake_all((void *)&srv->attached);
    }
    spin_unlock_irqrestore(&rmi_lock, f);
    rmi_event_drop_process(p);
    rmi_future_drop_process(p);
    rmi_hosts_drop_process(p);
    gpu_dmaview_owner_exit(p->pid);
    rmi_shared_owner_exit(p);
    while (puts-- > 0) proc_put(p);
}

static int servant_enqueue(struct rmi_space *sp, struct rmi_servant *srv, struct rmi_request *req) {
    uint64_t f = rmi_space_lock(sp);
    if (!srv->attached || !srv->alive) {
        rmi_space_unlock(sp, f);
        return RMI_ERR_NOTLOADED;
    }
    req->seq = ++srv->seq;
    if (srv->tail) srv->tail->next = req;
    else srv->head = req;
    srv->tail = req;
    srv->pending = 1;
    rmi_space_unlock(sp, f);
    scheduler_wake_all((void *)&srv->pending);
    rmi_servant_wake();
    return RMI_OK;
}

int rmi_servants_of(struct process *p, struct rmi_space **out, int max) {
    uint64_t f = spin_lock_irqsave(&rmi_lock);
    int n = 0;
    for (int i = 0; i < RMI_MAX_SERVANTS && n < max; i++) {
        struct rmi_servant *srv = servants[i];
        if (!srv || !srv->sp) continue;
        uint64_t g = rmi_space_lock(srv->sp);
        if (srv->proc == p && srv->alive && srv->attached) out[n++] = srv->sp;
        rmi_space_unlock(srv->sp, g);
    }
    spin_unlock_irqrestore(&rmi_lock, f);
    return n;
}

int rmi_servant_pid(rmi_space_t h) {
    struct rmi_space *sp = rmi_space_ref(h);
    if (!sp) return 0;
    int pid = 0;
    uint64_t f = rmi_space_lock(sp);
    struct rmi_servant *srv = sp->srv;
    if (srv && srv->alive && srv->attached && srv->proc) pid = srv->proc->pid;
    rmi_space_unlock(sp, f);
    rmi_space_unref(sp);
    return pid;
}

static void servant_wait_timeout(struct rmi_space *sp, struct rmi_servant *srv, struct rmi_request *req, int *status,
                                 uint8_t **rets, uint32_t *rets_len, uint32_t timeout_ms) {
    uint64_t waited = 0;
    int intr = 0;
    while (!__atomic_load_n(&req->replied, __ATOMIC_ACQUIRE)) {
        if (timeout_ms != RMI_WAIT_FOREVER && waited >= timeout_ms) break;
        if (stopped()) {
            intr = 1;
            break;
        }
        scheduler_wait((void *)&req->replied, &req->replied, 100);
        waited += 100;
    }

    uint64_t f = rmi_space_lock(sp);
    *status = req->status;
    *rets = req->rets;
    *rets_len = req->rets_len;
    req->rets = NULL;
    if (!__atomic_load_n(&req->replied, __ATOMIC_ACQUIRE)) {
        list_remove(srv, req);
        bool left = false;
        for (struct rmi_request *q = srv->head; q; q = q->next)
            if (!q->served) left = true;
        srv->pending = left;
        *status = intr ? RMI_ERR_INTR : RMI_ERR_TIMEOUT;
        *rets = NULL;
        *rets_len = 0;
    }
    rmi_space_unlock(sp, f);
}

static void servant_wait(struct rmi_space *sp, struct rmi_servant *srv, struct rmi_request *req, int *status,
                         uint8_t **rets, uint32_t *rets_len) {
    servant_wait_timeout(sp, srv, req, status, rets, rets_len, RMI_CALL_TIMEOUT_MS);
}

int rmi_servant_call_timeout(struct rmi_space *sp, const char *fn, rmi_principal_t caller, const rmi_value_t *args,
                             int nargs, rmi_value_t *ret, int cap, int *nret, uint32_t timeout_ms) {
    if (nret) *nret = 0;
    uint64_t f = rmi_space_lock(sp);
    struct rmi_servant *srv = sp->srv;
    int ready = srv && srv->attached && srv->alive;
    rmi_space_unlock(sp, f);
    if (!ready) {
        int r = rmi_ensure_loaded(sp);
        if (r != RMI_OK) return r;
        f = rmi_space_lock(sp);
        srv = sp->srv;
        ready = srv && srv->attached && srv->alive;
        rmi_space_unlock(sp, f);
        if (!ready) return RMI_ERR_NOTLOADED;
    }
    if (!fn || !fn[0]) return RMI_ERR_NOENT;

    struct task *me = current_task();
    if (me && me->proc && srv->proc == (struct process *)me->proc) return RMI_ERR_LOOP;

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
    strncpy(req->fn, fn, sizeof(req->fn) - 1);

    int status = servant_enqueue(sp, srv, req);
    uint8_t *rets = NULL;
    uint32_t rets_len = 0;
    if (status == RMI_OK) servant_wait_timeout(sp, srv, req, &status, &rets, &rets_len, timeout_ms);
    request_free(req);

    int n = 0;
    if (status == RMI_OK) {
        status = rmi_wire_decode(rets, rets_len, ret, cap, &n);
        if (status != RMI_OK) n = 0;
    }
    kfree(rets);
    if (nret) *nret = n;
    return status;
}

int rmi_servant_call(struct rmi_space *sp, const char *fn, rmi_principal_t caller, const rmi_value_t *args,
                     int nargs, rmi_value_t *ret, int cap, int *nret) {
    return rmi_servant_call_timeout(sp, fn, caller, args, nargs, ret, cap, nret, RMI_CALL_TIMEOUT_MS);
}

int rmi_servant_load(struct rmi_space *sp) {
    struct rmi_servant *srv = sp->srv;
    if (!srv) return RMI_ERR_NOTLOADED;
    struct rmi_request *req = kmalloc(sizeof(*req));
    if (!req) return RMI_ERR_NOMEM;
    memset(req, 0, sizeof(*req));
    req->kind = RMI_REQ_LOAD;
    req->caller = RMI_PRINCIPAL_KERNEL;
    strcpy(req->fn, RMI_LOAD_FN);
    int status = servant_enqueue(sp, srv, req);
    uint8_t *rets = NULL;
    uint32_t rets_len = 0;
    if (status == RMI_OK) servant_wait(sp, srv, req, &status, &rets, &rets_len);
    request_free(req);
    kfree(rets);
    return status;
}

int rmi_servant_recv(struct rmi_servant *srv, uint32_t timeout_ms, struct rmi_msg *msg, uint8_t *buf, uint32_t cap) {
    if (!srv || !msg) return RMI_ERR_INVAL;
    struct rmi_space *sp = srv->sp;
    uint64_t waited = 0;
    for (;;) {
        uint64_t f = rmi_space_lock(sp);
        struct rmi_request *req = srv->head;
        while (req && (req->served || (req->kind != RMI_REQ_CALL && req->kind != RMI_REQ_LOAD))) req = req->next;
        if (req) {
            if (req->args_len > cap) {
                list_remove(srv, req);
                req->status = RMI_ERR_TOOBIG;
                req->nret = 0;
                __atomic_store_n(&req->replied, 1, __ATOMIC_RELEASE);
                scheduler_wake_all((void *)&req->replied);
                bool left = false;
                for (struct rmi_request *q = srv->head; q; q = q->next)
                    if (!q->served) left = true;
                srv->pending = left;
                rmi_space_unlock(sp, f);
                continue;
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
            rmi_space_unlock(sp, f);
            return RMI_OK;
        }
        int alive = srv->alive && srv->attached && !srv->stopping;
        int pending = srv->pending;
        rmi_space_unlock(sp, f);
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
    uint64_t f = rmi_space_lock(srv->sp);
    struct rmi_request *req = srv->head;
    while (req && req->seq != seq) req = req->next;
    if (!req) {
        rmi_space_unlock(srv->sp, f);
        kfree(copy);
        return RMI_ERR_NOENT;
    }
    list_remove(srv, req);
    req->status = status;
    req->rets = copy;
    req->rets_len = status == RMI_OK ? len : 0;
    __atomic_store_n(&req->replied, 1, __ATOMIC_RELEASE);
    scheduler_wake_all((void *)&req->replied);
    rmi_space_unlock(srv->sp, f);
    return RMI_OK;
}
