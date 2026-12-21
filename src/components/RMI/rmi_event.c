// SPDX-License-Identifier: MIT
// Copyright (c) 2026 korbolajnennikolaj

#include "rmi_internal.h"
#include "components/Memory/heap.h"
#include "components/logger.h"
#include "kernel/proc/process.h"
#include "kernel/scheduler/scheduler.h"
#include "kernel/scheduler/task.h"

#include <stdio.h>
#include <string.h>

static struct rmi_symbol *event_of(struct rmi_space *sp, const char *name, rmi_principal_t who) {
    struct rmi_symbol *ev = rmi_sym_find_kind(sp, name, RMI_SYM_EVENT);
    if (!ev && rmi_may_add(sp, who))
        ev = rmi_sym_add(sp, name, RMI_SYM_EVENT, RMI_NIL, rmi_access_default_for(sp), who);
    return ev;
}

static struct rmi_subscription subs[RMI_MAX_SUBS];
static struct rmi_future futures[RMI_MAX_FUTURES];
static volatile int rmi_event_channel;
static int64_t next_sub_id = 1;
static int64_t next_future_id = 1;

int rmi_event_subscribers(const struct rmi_space *sp, const struct rmi_symbol *sym) {
    if (!sym || sym->kind != RMI_SYM_EVENT) return 0;
    int n = 0;
    for (int i = 0; i < RMI_MAX_SUBS; i++)
        if (subs[i].used && subs[i].sp == sp && strcmp(subs[i].event, sym->name) == 0) n++;
    return n;
}

static struct rmi_subscription *sub_by_id(int id) {
    for (int i = 0; i < RMI_MAX_SUBS; i++)
        if (subs[i].used && subs[i].id == id) return &subs[i];
    return NULL;
}

static void ring_item_free(struct rmi_ring_item *it) {
    while (it) {
        struct rmi_ring_item *next = it->next;
        kfree(it->data);
        kfree(it);
        it = next;
    }
}

static int ring_push(struct rmi_subscription *sub, const char *name, const rmi_value_t *args, int nargs) {
    int size = rmi_wire_size(args, nargs);
    if (size < 0) return size;
    /* This queue feeds a ring-3 doorbell; the limit applies to the whole frame. */
    if ((uint32_t)size > RMI_MSG_BUF_MAX || (uint32_t)size > RMI_QUEUE_MAX_BYTES)
        return RMI_ERR_TOOBIG;
    struct rmi_ring_item *it = kmalloc(sizeof(*it));
    if (!it) return RMI_ERR_NOMEM;
    memset(it, 0, sizeof(*it));
    it->data = kmalloc((size_t)size);
    if (!it->data) {
        kfree(it);
        return RMI_ERR_NOMEM;
    }
    it->len = (uint32_t)rmi_wire_encode(it->data, (uint32_t)size, args, nargs);
    it->nargs = nargs;
    strncpy(it->name, name, sizeof(it->name) - 1);
    it->next = NULL;
    while (sub->q_head &&
           (sub->q_count >= RMI_QUEUE_MAX_ITEMS || sub->q_bytes + (uint32_t)size > RMI_QUEUE_MAX_BYTES)) {
        struct rmi_ring_item *old = sub->q_head;
        sub->q_head = old->next;
        if (!sub->q_head) sub->q_tail = NULL;
        sub->q_bytes -= old->len;
        sub->q_count--;
        kfree(old->data);
        kfree(old);
    }
    if (sub->q_tail) sub->q_tail->next = it;
    else sub->q_head = it;
    sub->q_tail = it;
    sub->q_bytes += it->len;
    sub->q_count++;
    return RMI_OK;
}

static int ring_pop(struct rmi_subscription *sub, uint32_t cap, char *name, uint8_t **data, uint32_t *len, int *nargs) {
    struct rmi_ring_item *it = sub->q_head;
    if (!it) return RMI_ERR_NOENT;
    /* Called with rmi_lock held: retain the complete frame until it fits. */
    if (it->len > cap) return RMI_ERR_TOOBIG;
    sub->q_head = it->next;
    if (!sub->q_head) sub->q_tail = NULL;
    if (name) {
        strncpy(name, it->name, RMI_NAME_MAX - 1);
        name[RMI_NAME_MAX - 1] = '\0';
    }
    if (data) *data = it->data;
    if (len) *len = it->len;
    if (nargs) *nargs = it->nargs;
    sub->q_bytes -= it->len;
    sub->q_count--;
    kfree(it);
    return RMI_OK;
}

int rmi_event_poll(int id, rmi_principal_t who, uint32_t timeout_ms, uint32_t cap, char *name, uint8_t **data,
                   uint32_t *len, int *nargs, int *out_id) {
    if (data) *data = NULL;
    if (len) *len = 0;
    if (nargs) *nargs = 0;
    uint64_t waited = 0;
    for (;;) {
        __atomic_store_n(&rmi_event_channel, 0, __ATOMIC_RELEASE);
        uint64_t f = spin_lock_irqsave(&rmi_lock);
        int r = RMI_ERR_NOENT;
        int found = 0;
        for (int i = 0; i < RMI_MAX_SUBS; i++) {
            struct rmi_subscription *s = &subs[i];
            if (!s->used || s->owner != who || (id > 0 && s->id != id)) continue;
            found = 1;
            if (r != RMI_OK && s->q_head) {
                r = ring_pop(s, cap, name, data, len, nargs);
                if (r == RMI_OK && out_id) *out_id = s->id;
                if (!s->q_head) s->q_pending = 0;
            }
        }
        spin_unlock_irqrestore(&rmi_lock, f);
        if (r == RMI_OK || r == RMI_ERR_TOOBIG) return r;
        if (!found) return RMI_ERR_NOENT;
        struct task *t = current_task();
        if (t && t->kill_pending) return RMI_ERR_INTR;
        if (timeout_ms != RMI_WAIT_FOREVER && waited >= timeout_ms) return RMI_ERR_TIMEOUT;
        scheduler_wait((void *)&rmi_event_channel, &rmi_event_channel, 50);
        waited += 50;
    }
}

int rmi_event_subscribe(struct rmi_space *sp, struct rmi_symbol *ev, rmi_principal_t who, rmi_event_fn_t fn, void *ctx,
                        struct rmi_host *rt, int cb, struct process *proc) {
    if (!ev || ev->kind != RMI_SYM_EVENT) return RMI_ERR_INVAL;
    int r = rmi_access_check(ev, who, false);
    if (r != RMI_OK) return r;
    struct rmi_subscription *sub = NULL;
    for (int i = 0; i < RMI_MAX_SUBS; i++) {
        if (!subs[i].used) {
            sub = &subs[i];
            break;
        }
    }
    if (!sub) return RMI_ERR_NOSPACE;
    memset(sub, 0, sizeof(*sub));
    sub->used = 1;
    sub->id = (int)next_sub_id++;
    sub->sp = sp;
    snprintf(sub->event, sizeof(sub->event), "%s", ev->name);
    sub->owner = who;
    sub->fn = fn;
    sub->ctx = ctx;
    sub->rt = rt;
    sub->cb = cb;
    sub->proc = proc;
    return sub->id;
}

int rmi_subscribe(rmi_space_t h, const char *event, rmi_event_fn_t cb, void *ctx) {
    if (!event || !cb) return rmi_set_error(RMI_ERR_INVAL);
    struct rmi_space *sp = rmi_space_ref(h);
    if (!sp) return rmi_set_error(RMI_ERR_NOENT);
    rmi_principal_t who = rmi_principal_current();
    uint64_t f = spin_lock_irqsave(&rmi_lock);
    uint64_t g = rmi_space_lock(sp);
    struct rmi_symbol *ev = event_of(sp, event, who);
    int r = ev ? rmi_event_subscribe(sp, ev, who, cb, ctx, NULL, 0, NULL) : RMI_ERR_NOENT;
    rmi_space_unlock(sp, g);
    spin_unlock_irqrestore(&rmi_lock, f);
    rmi_space_unref(sp);
    return r > 0 ? r : rmi_set_error(r);
}

int rmi_event_unsubscribe(struct rmi_space *sp, const char *event, int id, rmi_principal_t who) {
    uint64_t f = spin_lock_irqsave(&rmi_lock);
    int r = RMI_ERR_NOENT;
    struct rmi_host *dead[16];
    int dead_cb[16];
    int ndead = 0;
    for (int i = 0; i < RMI_MAX_SUBS; i++) {
        struct rmi_subscription *s = &subs[i];
        if (!s->used || (sp && s->sp != sp)) continue;
        if (id > 0 && s->id != id) continue;
        if (event && *event && strcmp(s->event, event) != 0) continue;
        if (s->owner != who && who != RMI_PRINCIPAL_KERNEL) {
            r = RMI_ERR_PERM;
            continue;
        }
        ring_item_free(s->q_head);
        s->q_head = s->q_tail = NULL;
        s->used = 0;
        if (s->rt && s->cb > 0 && ndead < 16) {
            dead[ndead] = s->rt;
            dead_cb[ndead] = s->cb;
            ndead++;
        }
        s->rt = NULL;
        s->cb = 0;
        r = RMI_OK;
    }
    spin_unlock_irqrestore(&rmi_lock, f);
    for (int i = 0; i < ndead; i++) rmi_script_release(dead[i], dead_cb[i]);
    return r;
}

int rmi_subscribe_script(rmi_space_t h, const char *event, struct rmi_host *rt, int cb) {
    if (!event || !rt || cb <= 0) return rmi_set_error(RMI_ERR_INVAL);
    struct rmi_space *sp = rmi_space_ref(h);
    if (!sp) return rmi_set_error(RMI_ERR_NOENT);
    rmi_principal_t who = rmi_principal_current();
    uint64_t f = spin_lock_irqsave(&rmi_lock);
    uint64_t g = rmi_space_lock(sp);
    struct rmi_symbol *ev = event_of(sp, event, who);
    int r = ev ? rmi_event_subscribe(sp, ev, who, NULL, NULL, rt, cb, NULL) : RMI_ERR_NOENT;
    rmi_space_unlock(sp, g);
    spin_unlock_irqrestore(&rmi_lock, f);
    rmi_space_unref(sp);
    return r > 0 ? r : rmi_set_error(r);
}

int rmi_unsubscribe(rmi_space_t h, const char *event, int sub_id) {
    if (sub_id <= 0 && (!event || !event[0])) return rmi_set_error(RMI_ERR_INVAL);
    struct rmi_space *sp = rmi_space_ref(h);
    if (!sp) return rmi_set_error(RMI_ERR_NOENT);
    int r = rmi_event_unsubscribe(sp, event, sub_id, rmi_principal_current());
    rmi_space_unref(sp);
    return rmi_set_error(r);
}

void rmi_event_drop_host(struct rmi_host *h) {
    uint64_t f = spin_lock_irqsave(&rmi_lock);
    for (int i = 0; i < RMI_MAX_SUBS; i++) {
        struct rmi_subscription *s = &subs[i];
        if (s->used && s->rt == h) {
            ring_item_free(s->q_head);
            s->q_head = s->q_tail = NULL;
            s->used = 0;
        }
    }
    for (int i = 0; i < RMI_MAX_FUTURES; i++) {
        if (futures[i].used && futures[i].rt == h) futures[i].rt = NULL;
    }
    spin_unlock_irqrestore(&rmi_lock, f);
}

void rmi_event_drop_space(struct rmi_space *sp) {
    uint64_t f = spin_lock_irqsave(&rmi_lock);
    for (int i = 0; i < RMI_MAX_SUBS; i++) {
        struct rmi_subscription *s = &subs[i];
        if (s->used && s->sp == sp) {
            ring_item_free(s->q_head);
            s->q_head = s->q_tail = NULL;
            s->used = 0;
        }
    }
    spin_unlock_irqrestore(&rmi_lock, f);
}

void rmi_event_drop_process(struct process *p) {
    if (!p) return;
    uint64_t f = spin_lock_irqsave(&rmi_lock);
    for (int i = 0; i < RMI_MAX_SUBS; i++) {
        struct rmi_subscription *s = &subs[i];
        if (s->used && s->proc == p) {
            ring_item_free(s->q_head);
            s->q_head = s->q_tail = NULL;
            s->used = 0;
        }
    }
    spin_unlock_irqrestore(&rmi_lock, f);
}

static int deliver_event_id(int id, struct rmi_space *sp, const char *name, const rmi_value_t *args, int nargs) {
    uint64_t f = spin_lock_irqsave(&rmi_lock);
    struct rmi_subscription *s = sub_by_id(id);
    if (!s || s->sp != sp) {
        spin_unlock_irqrestore(&rmi_lock, f);
        return RMI_ERR_NOENT;
    }
    rmi_event_fn_t fn = s->fn;
    void *ctx = s->ctx;
    struct rmi_host *rt = s->rt;
    int cb = s->cb;
    struct process *proc = s->proc;
    int r = RMI_OK;
    if (proc) {
        r = ring_push(s, name, args, nargs);
        if (r == RMI_OK) {
            s->q_pending = 1;
            __atomic_store_n(&rmi_event_channel, 1, __ATOMIC_RELEASE);
        }
    }
    spin_unlock_irqrestore(&rmi_lock, f);
    if (r != RMI_OK) return r;
    if (proc) {
        scheduler_wake_all((void *)&s->q_pending);
        scheduler_wake_all((void *)&rmi_event_channel);
        return RMI_OK;
    }
    if (fn) {
        fn(ctx, args, nargs);
        return RMI_OK;
    }
    if (rt) return rmi_script_event(rt, cb, args, nargs, name, sp, NULL);
    return RMI_ERR_NOENT;
}

static int publish_as(rmi_space_t h, const char *event, rmi_principal_t who, const rmi_value_t *args, int nargs) {
    if (!event || nargs < 0 || nargs > RMI_MAX_ARGS || (!args && nargs > 0)) return rmi_set_error(RMI_ERR_INVAL);
    struct rmi_space *sp = rmi_space_ref(h);
    if (!sp) return rmi_set_error(RMI_ERR_NOENT);
    uint64_t f = spin_lock_irqsave(&rmi_lock);
    uint64_t g = rmi_space_lock(sp);
    struct rmi_symbol *ev = event_of(sp, event, who);
    int r = !ev ? RMI_ERR_NOENT : ev->kind != RMI_SYM_EVENT ? RMI_ERR_INVAL : rmi_access_check(ev, who, true);
    int ids[RMI_MAX_SUBS];
    int nids = 0;
    if (r == RMI_OK) {
        for (int i = 0; i < RMI_MAX_SUBS; i++)
            if (subs[i].used && subs[i].sp == sp && strcmp(subs[i].event, ev->name) == 0) ids[nids++] = subs[i].id;
    }
    rmi_space_unlock(sp, g);
    spin_unlock_irqrestore(&rmi_lock, f);
    if (r != RMI_OK) {
        rmi_space_unref(sp);
        return rmi_set_error(r);
    }
    int failed = 0;
    for (int i = 0; i < nids; i++) {
        int d = deliver_event_id(ids[i], sp, event, args, nargs);
        if (d != RMI_OK && d != RMI_ERR_NOENT) failed++;
    }
    rmi_space_unref(sp);
    return failed ? rmi_set_error(RMI_ERR_CALLBACK) : RMI_OK;
}

int rmi_publish(rmi_space_t h, const char *event, const rmi_value_t *args, int nargs) {
    return publish_as(h, event, rmi_principal_current(), args, nargs);
}

int rmi_publish_kernel(rmi_space_t h, const char *event, const rmi_value_t *args, int nargs) {
    return publish_as(h, event, RMI_PRINCIPAL_KERNEL, args, nargs);
}

static void future_free(struct rmi_future *fut) {
    kfree(fut->args);
    for (int i = 0; i < fut->nret; i++) rmi_value_free(&fut->ret[i]);
    fut->used = 0;
}

static void future_put(struct rmi_future *fut) {
    fut->refs--;
    if (fut->done && fut->refs == 0 && !fut->proc) future_free(fut);
}

void rmi_future_get(struct rmi_future *fut) {
    fut->refs++;
}

void rmi_future_put(struct rmi_future *fut) {
    uint64_t f = spin_lock_irqsave(&rmi_lock);
    future_put(fut);
    spin_unlock_irqrestore(&rmi_lock, f);
}

static void future_release(struct rmi_future *fut) {
    fut->abandoned = 1;
    fut->cancelled = 1;
    fut->proc = NULL;
    if (fut->done && fut->refs <= 1) {
        fut->refs = 0;
        future_free(fut);
    }
}

struct process *rmi_caller(void) {
    struct task *t = current_task();
    return t && t->rmi_caller ? (struct process *)t->rmi_caller : proc_current();
}

static void rmi_async_worker(void *arg) {
    struct rmi_future *fut = arg;
    while (!__atomic_load_n(&fut->ready, __ATOMIC_ACQUIRE)) scheduler_sleep_ms(1);
    uint64_t f = spin_lock_irqsave(&rmi_lock);
    int cancelled = fut->cancelled;
    struct process *proc = cancelled ? NULL : fut->proc;
    if (proc) __atomic_fetch_add(&proc->refs, 1, __ATOMIC_ACQ_REL);
    spin_unlock_irqrestore(&rmi_lock, f);
    struct task *t = current_task();
    t->rmi_caller = proc;

    rmi_value_t args[RMI_MAX_ARGS];
    int nargs = 0;
    memset(args, 0, sizeof(args));
    int r = RMI_ERR_NOENT;
    int nret = 0;
    if (!cancelled) {
        r = rmi_wire_decode(fut->args, fut->args_len, args, RMI_MAX_ARGS, &nargs);
        if (r != RMI_OK) nargs = 0;
        if (r == RMI_OK)
            r = rmi_call_as(fut->sp_handle, fut->fn, fut->caller, args, nargs, fut->ret, RMI_MAX_RET, &nret);
    }
    for (int i = 0; i < nargs; i++) rmi_value_free(&args[i]);

    t->rmi_caller = NULL;
    proc_put(proc);

    rmi_event_fn_t done_fn = fut->done_fn;
    void *ctx = fut->ctx;
    struct rmi_host *rt = fut->rt;
    int cb = fut->cb;
    struct rmi_space *sp = rmi_space_ref(fut->sp_handle);
    if (!__atomic_load_n(&fut->abandoned, __ATOMIC_ACQUIRE)) {
        if (done_fn) {
            done_fn(ctx, fut->ret, r == RMI_OK ? nret : r);
        } else if (rt && sp) {
            rmi_value_t cargs[RMI_MAX_RET + 1];
            int n = r == RMI_OK && nret < RMI_MAX_RET ? nret : r == RMI_OK ? RMI_MAX_RET : 0;
            memset(cargs, 0, sizeof(cargs));
            cargs[0].type = RMI_INT;
            cargs[0].u.i = r;
            for (int i = 0; i < n; i++) cargs[i + 1] = fut->ret[i];
            rmi_script_event(rt, cb, cargs, n + 1, fut->fn, sp, fut);
        }
    }
    if (sp) rmi_space_unref(sp);

    f = spin_lock_irqsave(&rmi_lock);
    fut->status = r;
    fut->nret = r == RMI_OK ? nret : 0;
    fut->done = 1;
    scheduler_wake_all((void *)&fut->done);
    spin_unlock_irqrestore(&rmi_lock, f);

    f = spin_lock_irqsave(&rmi_lock);
    future_put(fut);
    spin_unlock_irqrestore(&rmi_lock, f);
}

int64_t rmi_future_start(struct rmi_space *sp, const char *fn, rmi_principal_t caller, const rmi_value_t *args, int nargs,
                         rmi_event_fn_t done, void *ctx, struct rmi_host *rt, int cb, struct process *proc) {
    int size = rmi_wire_size(args, nargs);
    if (size < 0) return size;
    uint64_t f = spin_lock_irqsave(&rmi_lock);
    struct rmi_future *fut = NULL;
    for (int i = 0; i < RMI_MAX_FUTURES; i++) {
        if (!futures[i].used) {
            fut = &futures[i];
            break;
        }
    }
    if (!fut) {
        for (int i = 0; i < RMI_MAX_FUTURES; i++) {
            struct rmi_future *old = &futures[i];
            if (old->used && old->done && old->abandoned && old->proc) future_release(old);
        }
        for (int i = 0; i < RMI_MAX_FUTURES; i++) {
            if (!futures[i].used) {
                fut = &futures[i];
                break;
            }
        }
    }
    if (!fut) {
        spin_unlock_irqrestore(&rmi_lock, f);
        return RMI_ERR_NOSPACE;
    }
    memset(fut, 0, sizeof(*fut));
    fut->used = 1;
    fut->refs = 1;
    fut->id = 0;
    fut->caller = caller;
    fut->sp_handle = rmi_space_handle(sp);
    strncpy(fut->fn, fn, sizeof(fut->fn) - 1);
    fut->nargs = nargs;
    fut->done_fn = done;
    fut->ctx = ctx;
    fut->rt = rt;
    fut->cb = cb;
    fut->proc = proc;
    fut->args = kmalloc((size_t)size);
    if (fut->args) fut->args_len = (uint32_t)rmi_wire_encode(fut->args, (uint32_t)size, args, nargs);
    if (!fut->args) {
        fut->used = 0;
        spin_unlock_irqrestore(&rmi_lock, f);
        return RMI_ERR_NOMEM;
    }
    spin_unlock_irqrestore(&rmi_lock, f);
    int lr = rmi_ensure_loaded(sp);
    if (lr != RMI_OK) {
        f = spin_lock_irqsave(&rmi_lock);
        kfree(fut->args);
        fut->used = 0;
        spin_unlock_irqrestore(&rmi_lock, f);
        return lr;
    }
    struct task *t = task_create_ex("rmi_async", rmi_async_worker, fut, PRIO_DEFAULT, TASK_ANY_CORE, 64 * 1024);
    if (!t) {
        f = spin_lock_irqsave(&rmi_lock);
        kfree(fut->args);
        fut->used = 0;
        spin_unlock_irqrestore(&rmi_lock, f);
        return RMI_ERR_NOMEM;
    }
    f = spin_lock_irqsave(&rmi_lock);
    fut->id = next_future_id++;
    fut->ready = 1;
    spin_unlock_irqrestore(&rmi_lock, f);
    return fut->id;
}

int64_t rmi_call_async(rmi_space_t h, const char *fn, const rmi_value_t *args, int nargs, rmi_event_fn_t done, void *ctx) {
    if (!fn || !done) return rmi_set_error(RMI_ERR_INVAL);
    struct rmi_space *sp = rmi_space_ref(h);
    if (!sp) return rmi_set_error(RMI_ERR_NOENT);
    rmi_principal_t who = rmi_principal_current();
    uint64_t f = rmi_space_lock(sp);
    struct rmi_symbol *sym = rmi_sym_find_kind(sp, fn, RMI_SYM_FUNC);
    int r = !sym ? RMI_ERR_NOENT : sym->kind != RMI_SYM_FUNC ? RMI_ERR_INVAL : rmi_access_check(sym, who, false);
    rmi_space_unlock(sp, f);
    if (r != RMI_OK) {
        rmi_space_unref(sp);
        return rmi_set_error(r);
    }
    int64_t id = rmi_future_start(sp, fn, who, args, nargs, done, ctx, NULL, 0, NULL);
    rmi_space_unref(sp);
    return id > 0 ? id : rmi_set_error((int)id);
}

static struct rmi_future *future_by_id(int64_t id) {
    for (int i = 0; i < RMI_MAX_FUTURES; i++)
        if (futures[i].used && futures[i].ready && futures[i].id == id) return &futures[i];
    return NULL;
}

int rmi_future_wait_id(int64_t id, rmi_principal_t who, uint32_t timeout_ms, rmi_value_t *ret, int cap, int *nret) {
    if (nret) *nret = 0;
    uint64_t f = spin_lock_irqsave(&rmi_lock);
    struct rmi_future *fut = future_by_id(id);
    if (!fut || fut->cancelled || (fut->caller != who && who != RMI_PRINCIPAL_KERNEL)) {
        spin_unlock_irqrestore(&rmi_lock, f);
        return RMI_ERR_NOENT;
    }
    fut->refs++;
    spin_unlock_irqrestore(&rmi_lock, f);

    uint64_t waited = 0;
    while (!__atomic_load_n(&fut->done, __ATOMIC_ACQUIRE)) {
        struct task *t = current_task();
        if ((t && t->kill_pending) || (timeout_ms != RMI_WAIT_FOREVER && waited >= timeout_ms)) {
            f = spin_lock_irqsave(&rmi_lock);
            fut->abandoned = 1;
            fut->proc = NULL;
            future_put(fut);
            spin_unlock_irqrestore(&rmi_lock, f);
            return t && t->kill_pending ? RMI_ERR_INTR : RMI_ERR_TIMEOUT;
        }
        scheduler_wait((void *)&fut->done, &fut->done, 100);
        waited += 100;
    }

    f = spin_lock_irqsave(&rmi_lock);
    int status = fut->status;
    int n = fut->nret < cap ? fut->nret : cap;
    int copied = 0;
    int r = RMI_OK;
    for (int i = 0; i < n && r == RMI_OK; i++) {
        r = rmi_value_dup(&fut->ret[i], &ret[i]);
        if (r == RMI_OK) copied++;
    }
    if (r != RMI_OK) {
        for (int i = 0; i < copied; i++) rmi_value_free(&ret[i]);
        n = 0;
        status = r;
    }
    fut->proc = NULL;
    future_put(fut);
    spin_unlock_irqrestore(&rmi_lock, f);
    if (nret) *nret = n;
    return status;
}

int rmi_future_cancel_id(int64_t id, rmi_principal_t who) {
    uint64_t f = spin_lock_irqsave(&rmi_lock);
    struct rmi_future *fut = future_by_id(id);
    if (!fut || (fut->caller != who && who != RMI_PRINCIPAL_KERNEL)) {
        spin_unlock_irqrestore(&rmi_lock, f);
        return RMI_ERR_NOENT;
    }
    future_release(fut);
    spin_unlock_irqrestore(&rmi_lock, f);
    return RMI_OK;
}

int rmi_future_cancel(int64_t future) {
    return rmi_set_error(rmi_future_cancel_id(future, rmi_principal_current()));
}

int rmi_future_wait(int64_t future, uint32_t timeout_ms) {
    rmi_value_t ret[RMI_MAX_RET];
    int nret = 0;
    int r = rmi_future_wait_id(future, rmi_principal_current(), timeout_ms, ret, RMI_MAX_RET, &nret);
    for (int i = 0; i < nret; i++) rmi_value_free(&ret[i]);
    return rmi_set_error(r);
}

void rmi_future_drop_process(struct process *p) {
    if (!p) return;
    uint64_t f = spin_lock_irqsave(&rmi_lock);
    for (int i = 0; i < RMI_MAX_FUTURES; i++) {
        struct rmi_future *fut = &futures[i];
        if (!fut->used || fut->proc != p) continue;
        future_release(fut);
    }
    spin_unlock_irqrestore(&rmi_lock, f);
}

int rmi_poll(uint32_t timeout_ms) {
    int total = 0;
    uint64_t waited = 0;
    for (;;) {
        struct rmi_host *h = rmi_host_current();
        int n = h ? rmi_host_pump(h) : 0;
        total += n;
        if (n > 0) return total;
        if (waited >= timeout_ms) return total;
        scheduler_sleep_ms(10);
        waited += 10;
    }
}
