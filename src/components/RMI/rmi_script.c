// SPDX-License-Identifier: MIT
// Copyright (c) 2026 korbolajnennikolaj

#include "rmi_internal.h"
#include "components/Memory/heap.h"
#include "components/logger.h"
#include "kernel/scheduler/scheduler.h"

#include <string.h>

#define RMI_MAX_RUNTIMES 4

static struct rmi_host hosts[RMI_MAX_HOSTS];
static const struct rmi_runtime_ops *runtimes[RMI_MAX_RUNTIMES];
static int next_host_id = 1;

static const struct rmi_runtime_ops *runtime_for(const char *lang) {
    for (int i = 0; i < RMI_MAX_RUNTIMES; i++) {
        const struct rmi_runtime_ops *ops = runtimes[i];
        if (!ops) continue;
        if (strcmp(ops->name, lang) == 0) return ops;
        if (strcmp(lang, "python") == 0 && ops->lang == RMI_LANG_PYTHON) return ops;
        if (strcmp(lang, "micropython") == 0 && ops->lang == RMI_LANG_PYTHON) return ops;
    }
    return NULL;
}

static const struct rmi_runtime_ops *runtime_for_lang(int lang) {
    for (int i = 0; i < RMI_MAX_RUNTIMES; i++)
        if (runtimes[i] && runtimes[i]->lang == lang) return runtimes[i];
    return NULL;
}

int rmi_runtime_register(const struct rmi_runtime_ops *ops) {
    if (!ops || !ops->name || !ops->call || !ops->event || !ops->load) return RMI_ERR_INVAL;
    uint64_t f = spin_lock_irqsave(&rmi_lock);
    int slot = -1;
    for (int i = 0; i < RMI_MAX_RUNTIMES; i++) {
        if (runtimes[i] == ops || (runtimes[i] && runtimes[i]->lang == ops->lang)) {
            slot = i;
            break;
        }
        if (slot < 0 && !runtimes[i]) slot = i;
    }
    if (slot < 0) {
        spin_unlock_irqrestore(&rmi_lock, f);
        return RMI_ERR_NOSPACE;
    }
    runtimes[slot] = ops;
    spin_unlock_irqrestore(&rmi_lock, f);
    return RMI_OK;
}

struct rmi_host *rmi_host_create(const char *lang) {
    const struct rmi_runtime_ops *ops = runtime_for(lang);
    if (!ops) return NULL;
    uint64_t f = spin_lock_irqsave(&rmi_lock);
    if (ops->singleton) {
        for (int i = 0; i < RMI_MAX_HOSTS; i++) {
            if (hosts[i].used && hosts[i].ops == ops && !hosts[i].destroying) {
                spin_unlock_irqrestore(&rmi_lock, f);
                return &hosts[i];
            }
        }
    }
    struct rmi_host *h = NULL;
    for (int i = 0; i < RMI_MAX_HOSTS; i++) {
        if (!hosts[i].used) {
            h = &hosts[i];
            break;
        }
    }
    if (!h) {
        spin_unlock_irqrestore(&rmi_lock, f);
        return NULL;
    }
    memset(h, 0, sizeof(*h));
    h->used = 1;
    h->id = next_host_id++;
    h->ops = ops;
    h->principal = RMI_PRINCIPAL_RT(h->id);
    spin_unlock_irqrestore(&rmi_lock, f);
    return h;
}

static void host_wait_idle(struct rmi_host *h) {
    for (;;) {
        uint64_t f = spin_lock_irqsave(&rmi_lock);
        int busy = h->exec_task != NULL && h->exec_task != current_task();
        spin_unlock_irqrestore(&rmi_lock, f);
        if (!busy) return;
        scheduler_sleep_ms(1);
    }
}

void rmi_host_destroy(struct rmi_host *h) {
    if (!h) return;
    uint64_t f = spin_lock_irqsave(&rmi_lock);
    if (!h->used || h->destroying) {
        spin_unlock_irqrestore(&rmi_lock, f);
        return;
    }
    h->destroying = 1;
    spin_unlock_irqrestore(&rmi_lock, f);
    rmi_event_drop_host(h);
    host_wait_idle(h);
    const struct rmi_runtime_ops *ops = h->ops;
    if (ops->unload) ops->unload(h);
    f = spin_lock_irqsave(&rmi_lock);
    struct rmi_queued *q = h->q_head;
    h->q_head = h->q_tail = NULL;
    h->used = 0;
    h->destroying = 0;
    spin_unlock_irqrestore(&rmi_lock, f);
    while (q) {
        struct rmi_queued *next = q->next;
        if (q->fut) rmi_future_put(q->fut);
        kfree(q->data);
        kfree(q);
        q = next;
    }
}

static struct { struct task *t; struct rmi_host *h; } nest[RMI_MAX_HOSTS * 2];
static int nest_n;

static void nest_push(struct rmi_host *h) {
    if (nest_n < (int)(sizeof(nest) / sizeof(nest[0]))) {
        nest[nest_n].t = current_task();
        nest[nest_n].h = h;
        nest_n++;
    }
}

static void nest_pop(struct rmi_host *h) {
    for (int i = nest_n - 1; i >= 0; i--) {
        if (nest[i].h == h) {
            nest[i] = nest[nest_n - 1];
            nest_n--;
            return;
        }
    }
}

struct rmi_host *rmi_host_for_task(struct task *t) {
    if (!t) return NULL;
    for (int i = nest_n - 1; i >= 0; i--)
        if (nest[i].t == t) return nest[i].h;
    for (int i = 0; i < RMI_MAX_HOSTS; i++)
        if (hosts[i].used && hosts[i].exec_task == t) return &hosts[i];
    return NULL;
}

struct rmi_host *rmi_host_current(void) {
    uint64_t f = spin_lock_irqsave(&rmi_lock);
    struct rmi_host *h = rmi_host_for_task(current_task());
    spin_unlock_irqrestore(&rmi_lock, f);
    return h;
}

void rmi_host_enter(struct rmi_host *h) {
    if (!h) return;
    uint64_t f = spin_lock_irqsave(&rmi_lock);
    if (h->depth++ == 0) nest_push(h);
    h->exec_task = current_task();
    spin_unlock_irqrestore(&rmi_lock, f);
}

void rmi_host_leave(struct rmi_host *h) {
    if (!h) return;
    struct task *t = current_task();
    uint64_t f = spin_lock_irqsave(&rmi_lock);
    if (--h->depth <= 0) {
        h->depth = 0;
        h->exec_task = NULL;
        nest_pop(h);
    } else if (t != h->saved && h->qdepth > 0) {
        h->exec_task = NULL;
    }
    spin_unlock_irqrestore(&rmi_lock, f);
}

void rmi_host_quiesce(struct rmi_host *h) {
    if (!h) return;
    uint64_t f = spin_lock_irqsave(&rmi_lock);
    if (h->qdepth++ == 0) {
        h->saved = h->exec_task;
        h->exec_task = NULL;
    }
    spin_unlock_irqrestore(&rmi_lock, f);
}

void rmi_host_unquiesce(struct rmi_host *h) {
    if (!h) return;
    uint64_t f = spin_lock_irqsave(&rmi_lock);
    if (h->qdepth > 0) h->qdepth--;
    if (h->qdepth == 0) {
        while (h->exec_task != NULL && h->exec_task != current_task()) {
            spin_unlock_irqrestore(&rmi_lock, f);
            scheduler_sleep_ms(1);
            f = spin_lock_irqsave(&rmi_lock);
        }
        h->exec_task = h->saved;
    }
    spin_unlock_irqrestore(&rmi_lock, f);
}

static bool host_may_run(struct rmi_host *h) {
    struct task *t = current_task();
    return h->used && !h->destroying && (!h->exec_task || h->exec_task == t);
}

static int queue_for_host(struct rmi_host *h, int is_event, int cb, const char *name, const rmi_value_t *args, int nargs,
                          struct rmi_future *fut) {
    int size = rmi_wire_size(args, nargs);
    if (size < 0) return size;
    struct rmi_queued *q = kmalloc(sizeof(*q));
    if (!q) return RMI_ERR_NOMEM;
    memset(q, 0, sizeof(*q));
    q->data = kmalloc((size_t)size);
    if (!q->data) {
        kfree(q);
        return RMI_ERR_NOMEM;
    }
    q->len = (uint32_t)rmi_wire_encode(q->data, (uint32_t)size, args, nargs);
    q->nargs = nargs;
    q->is_event = is_event;
    q->cb = cb;
    q->rt = h;
    q->fut = fut;
    if (name) strncpy(q->name, name, sizeof(q->name) - 1);
    uint64_t f = spin_lock_irqsave(&rmi_lock);
    if (fut) rmi_future_get(fut);
    if (h->q_tail) h->q_tail->next = q;
    else h->q_head = q;
    h->q_tail = q;
    spin_unlock_irqrestore(&rmi_lock, f);
    return RMI_OK;
}

int rmi_script_call(struct rmi_host *h, int cb, const rmi_value_t *args, int nargs, rmi_value_t *ret, int cap, int *nret) {
    if (!h) return RMI_ERR_NOIMPL;
    uint64_t waited = 0;
    for (;;) {
        uint64_t f = spin_lock_irqsave(&rmi_lock);
        bool ok = host_may_run(h);
        if (ok) {
            if (h->depth++ == 0) nest_push(h);
            h->exec_task = current_task();
        }
        spin_unlock_irqrestore(&rmi_lock, f);
        if (ok) break;
        if (!h->used || h->destroying) return RMI_ERR_NOIMPL;
        if (waited >= RMI_BUSY_WAIT_MS) return RMI_ERR_BUSY;
        scheduler_sleep_ms(2);
        waited += 2;
    }
    int r = h->ops->call(h, cb, args, nargs, ret, cap, nret);
    rmi_host_leave(h);
    return r < 0 ? r : RMI_OK;
}

int rmi_script_event(struct rmi_host *h, int cb, const rmi_value_t *args, int nargs, const char *name,
                     struct rmi_space *sp, struct rmi_future *fut) {
    if (!h || !h->used) return RMI_ERR_NOENT;
    uint64_t f = spin_lock_irqsave(&rmi_lock);
    bool ok = host_may_run(h);
    if (ok) {
        if (h->depth++ == 0) nest_push(h);
        h->exec_task = current_task();
    }
    spin_unlock_irqrestore(&rmi_lock, f);
    if (!ok) return queue_for_host(h, name != NULL, cb, name, args, nargs, fut);
    int r = h->ops->event(h, cb, args, nargs);
    if (fut) rmi_future_put(fut);
    rmi_host_leave(h);
    (void)sp;
    return r;
}

int rmi_host_pump(struct rmi_host *h) {
    int n = 0;
    for (;;) {
        uint64_t f = spin_lock_irqsave(&rmi_lock);
        if (!h->used || !h->q_head || !host_may_run(h)) {
            spin_unlock_irqrestore(&rmi_lock, f);
            return n;
        }
        struct rmi_queued *q = h->q_head;
        h->q_head = q->next;
        if (!h->q_head) h->q_tail = NULL;
        if (h->depth++ == 0) nest_push(h);
        h->exec_task = current_task();
        spin_unlock_irqrestore(&rmi_lock, f);

        rmi_value_t vals[RMI_MAX_ARGS];
        int count = 0;
        memset(vals, 0, sizeof(vals));
        int r = rmi_wire_decode(q->data, q->len, vals, RMI_MAX_ARGS, &count);
        if (r == RMI_OK) r = h->ops->event(h, q->cb, vals, count);
        for (int i = 0; i < count; i++) rmi_value_free(&vals[i]);
        if (r != RMI_OK) LOG_DEBUG("rmi: queued %s callback failed (%s)", q->is_event ? "event" : "completion", rmi_strerror(r));
        if (q->fut) rmi_future_put(q->fut);
        kfree(q->data);
        kfree(q);
        rmi_host_leave(h);
        n++;
    }
}

int rmi_script_load_space(struct rmi_space *sp, const char *path) {
    const struct rmi_runtime_ops *ops = runtime_for_lang(sp->lang);
    if (!ops) {
        LOG_WARNING("rmi: no %s runtime registered for '%s'", sp->lang == RMI_LANG_LUA ? "Lua" : "MicroPython", sp->impl);
        return RMI_ERR_NOTLOADED;
    }
    char *src = NULL;
    size_t len = 0;
    int r = rmi_read_file(path, &src, &len);
    if (r != RMI_OK) return r;
    struct rmi_host *h = rmi_host_create(ops->name);
    if (!h) {
        kfree(src);
        return RMI_ERR_NOMEM;
    }
    rmi_space_t prev_self = h->self_space;
    h->self_space = rmi_space_handle(sp);
    uint64_t f = spin_lock_irqsave(&rmi_lock);
    sp->rt = h;
    spin_unlock_irqrestore(&rmi_lock, f);
    rmi_host_enter(h);
    r = ops->load(h, path, src, len);
    rmi_host_leave(h);
    if (ops->singleton) h->self_space = prev_self;
    kfree(src);
    if (r != RMI_OK) {
        f = spin_lock_irqsave(&rmi_lock);
        sp->rt = NULL;
        spin_unlock_irqrestore(&rmi_lock, f);
        if (!ops->singleton || rmi_host_space_users(h) == 0) rmi_host_destroy(h);
    }
    return r;
}

void rmi_script_release(struct rmi_host *rt, int cb) {
    if (!rt || !rt->ops || !rt->ops->release || cb <= 0) return;
    rt->ops->release(rt, cb);
}
