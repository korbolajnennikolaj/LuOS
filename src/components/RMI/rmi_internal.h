// SPDX-License-Identifier: MIT
// Copyright (c) 2026 korbolajnennikolaj

#ifndef LUOS_RMI_INTERNAL_H
#define LUOS_RMI_INTERNAL_H

#include "rmi.h"
#include "rmi_proto.h"

#include "kernel/scheduler/spinlock.h"

#include <stdbool.h>

#define RMI_MAX_SYMS 128
#define RMI_MAX_SUBS 128
#define RMI_MAX_FUTURES 64
#define RMI_MAX_HOSTS 16

#define RMI_CALL_TIMEOUT_MS 10000u
#define RMI_ATTACH_TIMEOUT_MS 4000u
#define RMI_BUSY_WAIT_MS 50u
#define RMI_SCRIPT_MAX (2u * 1024u * 1024u)

struct task;
struct process;
struct ufile;

#define RMI_PRINCIPAL_KERNEL 0ULL
#define RMI_PRINCIPAL_PID(pid) (0x8000000000000000ULL | (uint64_t)(pid))
#define RMI_PRINCIPAL_RT(id) (0x4000000000000000ULL | (uint64_t)(id))

struct rmi_host;

struct rmi_symbol {
    char name[RMI_NAME_MAX];
    char sig[RMI_SIG_MAX];
    uint8_t kind;
    uint8_t type;
    uint8_t host;
    uint8_t flags;
    int access;
    rmi_principal_t owner;
    rmi_fn_t fn;
    void *ctx;
    struct rmi_host *rt;
    int cb;
    rmi_value_t val;
    struct ufile *shm;
    uint32_t shm_size;
};

/* What a queued request asks the servant for: a function call, which a
 * binary servant fetches with RECV and answers with REPLY, or the load of
 * a script implementation, which only the script servant executes. */
#define RMI_REQ_CALL 0
#define RMI_REQ_LOAD 1
#define RMI_LOAD_FN "@load"

struct rmi_request {
    uint32_t seq;
    int kind;
    char fn[RMI_NAME_MAX];
    int nargs;
    uint8_t *args;
    uint32_t args_len;
    rmi_principal_t caller;
    volatile int served;
    volatile int replied;
    int status;
    uint8_t *rets;
    uint32_t rets_len;
    int nret;
    struct rmi_request *next;
};

struct rmi_servant {
    struct rmi_space *sp;
    struct process *proc;
    int spawned;
    volatile int attached;
    volatile int alive;
    volatile int stopping;
    volatile uint32_t seq;
    volatile int pending;
    struct rmi_request *head;
    struct rmi_request *tail;
};

struct rmi_space {
    int index;
    uint32_t gen;
    /* The lock of this space alone: it protects the symbol table, the load
     * state (rt, loaded, loading, loader) and the request queue of its
     * servant.  rmi_lock stays for what is global -- the space registry,
     * the host and servant tables, subscriptions and futures.  A thread may
     * hold rmi_lock and then sp->lock, never the other way round, so a call
     * into one space never blocks the symbol table of another. */
    spinlock_t lock;
    char name[RMI_NAME_MAX];
    char path[RMI_PATH_MAX];
    char dir[RMI_PATH_MAX];
    char impl[RMI_PATH_MAX];
    char imports[8][RMI_PATH_MAX];
    int nimports;
    int kind;
    int lang;
    int default_access;
    rmi_principal_t owner;
    struct rmi_symbol *syms;
    int nsyms;
    int cap;
    struct rmi_servant *srv;
    struct rmi_host *rt;
    int loaded;
    int loading;
    void *loader;
    volatile int refs;
    int dead;
};

struct rmi_subscription {
    int used;
    int id;
    struct rmi_space *sp;
    char event[RMI_NAME_MAX];
    rmi_principal_t owner;
    rmi_event_fn_t fn;
    void *ctx;
    struct rmi_host *rt;
    int cb;
    struct process *proc;
    struct rmi_ring_item *q_head;
    struct rmi_ring_item *q_tail;
    volatile int q_pending;
};

struct rmi_ring_item {
    char name[RMI_NAME_MAX];
    uint8_t *data;
    uint32_t len;
    int nargs;
    struct rmi_ring_item *next;
};

struct rmi_future {
    int used;
    volatile int refs;
    int64_t id;
    volatile int done;
    rmi_principal_t caller;
    rmi_space_t sp_handle;
    char fn[RMI_NAME_MAX];
    uint8_t *args;
    uint32_t args_len;
    int nargs;
    int status;
    rmi_value_t ret[RMI_MAX_RET];
    int nret;
    rmi_event_fn_t done_fn;
    void *ctx;
    struct rmi_host *rt;
    int cb;
    struct process *proc;
    int delivered;
};

struct rmi_queued {
    int is_event;
    struct rmi_host *rt;
    int cb;
    struct rmi_space *sp;
    char name[RMI_NAME_MAX];
    uint8_t *data;
    uint32_t len;
    int nargs;
    struct rmi_future *fut;
    struct rmi_queued *next;
};

struct rmi_host {
    int used;
    int id;
    int destroying;
    const struct rmi_runtime_ops *ops;
    void *state;
    rmi_principal_t principal;
    rmi_space_t self_space;
    /* The process whose script servant runs this interpreter: its callbacks
     * are queued for that process (rmi_script_serve) instead of running on
     * the thread of the caller.  NULL for an interpreter of the kernel
     * itself, e.g. a script started from the shell. */
    struct process *proc;
    struct task *exec_task;
    /* A task outside the script hosts that is using this interpreter right
     * now (a Python command of the shell in the one MicroPython runtime):
     * the servants leave the interpreter alone until that task is done. */
    struct task *ext_task;
    int depth;
    struct task *saved;
    int qdepth;
    struct rmi_queued *q_head;
    struct rmi_queued *q_tail;
};

struct rmi_runtime_ops {
    const char *name;
    int lang;
    int singleton;
    int (*call)(struct rmi_host *h, int cb, const rmi_value_t *args, int nargs, rmi_value_t *ret, int cap, int *nret);
    int (*event)(struct rmi_host *h, int cb, const rmi_value_t *args, int nargs);
    int (*load)(struct rmi_host *h, const char *path, const char *src, size_t len);
    void (*unload)(struct rmi_host *h);
    void (*release)(struct rmi_host *h, int cb);
    void (*idle)(struct rmi_host *h);
};

/* rmi_lock covers the registry (spaces[], generations, references) and the
 * host, servant, subscription and future tables; struct rmi_space.lock
 * covers everything that belongs to one space. */
extern spinlock_t rmi_lock;

static inline uint64_t rmi_space_lock(struct rmi_space *sp) {
    return spin_lock_irqsave(&sp->lock);
}

static inline void rmi_space_unlock(struct rmi_space *sp, uint64_t flags) {
    spin_unlock_irqrestore(&sp->lock, flags);
}

struct rmi_space *rmi_space_deref(rmi_space_t h);
/* Same as rmi_space_ref(), for callers that hold rmi_lock already. */
static inline struct rmi_space *rmi_space_ref_locked(rmi_space_t h) {
    struct rmi_space *sp = rmi_space_deref(h);
    if (sp) sp->refs++;
    return sp;
}
rmi_space_t rmi_space_handle(struct rmi_space *sp);
struct rmi_space *rmi_space_new(int kind, const char *name, rmi_principal_t owner);
int rmi_space_add(struct rmi_space *sp);
void rmi_space_release(struct rmi_space *sp);
void rmi_space_empty(struct rmi_space *sp);
struct rmi_space *rmi_space_ref(rmi_space_t h);
void rmi_space_unref(struct rmi_space *sp);
struct rmi_space *rmi_space_by_name(const char *name);
int rmi_host_space_users(struct rmi_host *h);
void rmi_spaces_detach_host(struct rmi_host *h);

struct rmi_symbol *rmi_sym_find(struct rmi_space *sp, const char *name);
struct rmi_symbol *rmi_sym_find_kind(struct rmi_space *sp, const char *name, int kind);
struct rmi_symbol *rmi_sym_add(struct rmi_space *sp, const char *name, int kind, int type, int access,
                               rmi_principal_t owner);
int rmi_sym_remove(struct rmi_space *sp, struct rmi_symbol *sym);
int rmi_coerce(const rmi_value_t *src, int type, rmi_value_t *out);

rmi_principal_t rmi_principal_current(void);
int rmi_access_check(const struct rmi_symbol *sym, rmi_principal_t who, bool write);
bool rmi_is_servant(struct rmi_space *sp, rmi_principal_t who);
int rmi_access_default_for(struct rmi_space *sp);

int rmi_dispatch_call(struct rmi_space *sp, const char *fname, rmi_principal_t caller, const rmi_value_t *args,
                      int nargs, rmi_value_t *ret, int cap, int *nret);
int rmi_ensure_loaded(struct rmi_space *sp);
int rmi_servant_spawning(struct rmi_space *sp);

int rmi_export_script(rmi_space_t h, const char *fn, struct rmi_host *rt, int cb, const char *sig);
int rmi_export_binary(rmi_space_t h, const char *fn, rmi_principal_t who, const char *sig);
int rmi_export_servant(rmi_space_t h, const char *fn, rmi_principal_t who, const char *sig);
int rmi_event_subscribers(const struct rmi_space *sp, const struct rmi_symbol *sym);

int rmi_set_error(int err);
const char *rmi_dir_of(const char *path, char *dir, size_t cap);
int rmi_resolve_path(const char *base, const char *path, char *out, size_t cap);
int rmi_read_file(const char *path, char **out, size_t *len);

int rmi_runtime_register(const struct rmi_runtime_ops *ops);
const struct rmi_runtime_ops *rmi_runtime_for_lang(int lang);
struct rmi_host *rmi_host_create(const char *lang);
void rmi_host_destroy(struct rmi_host *h);
void rmi_runtime_host_destroy(const char *lang);
struct rmi_host *rmi_host_for_task(struct task *t);
struct rmi_host *rmi_host_current(void);
void rmi_host_enter(struct rmi_host *h);
void rmi_host_leave(struct rmi_host *h);
void rmi_host_quiesce(struct rmi_host *h);
void rmi_host_unquiesce(struct rmi_host *h);
int rmi_script_call(struct rmi_host *h, int cb, const rmi_value_t *args, int nargs, rmi_value_t *ret, int cap, int *nret);
int rmi_script_event(struct rmi_host *h, int cb, const rmi_value_t *args, int nargs, const char *name,
                     struct rmi_space *sp, struct rmi_future *fut);
int rmi_host_pump(struct rmi_host *h);
int rmi_script_load_space(struct rmi_space *sp, const char *path);
int rmi_script_load_into(struct rmi_space *sp, const struct rmi_runtime_ops *ops, struct rmi_host *h,
                         const char *path);
void rmi_script_release(struct rmi_host *rt, int cb);
/* True when the interpreter of h is not being run by another task. */
bool rmi_host_runnable(struct rmi_host *h);
/* Lends the one interpreter of the runtime `lang` to the calling task (a
 * Python command of the shell): waits while a script servant or another
 * caller is in it and keeps them out until rmi_script_runtime_leave(). */
int rmi_script_runtime_enter(const char *lang);
void rmi_script_runtime_leave(const char *lang);
int rmi_hosts_of_process(struct process *p, struct rmi_host **out, int max);
/* The interpreters of the script servant process p go with it. */
void rmi_hosts_drop_process(struct process *p);
/* Wakes the script servants waiting for work. */
void rmi_servant_wake(void);

/* Script servants (rmi_scriptproc.c): a Lua or Python implementation of a
 * space runs in a process of its own, started from this image, which
 * attaches to the space and serves the queued requests from its thread. */
#define RMI_SCRIPT_SERVANT "/rmi-script-servant"
/* True for the languages whose spaces are run by a script servant process. */
bool rmi_script_lang(int lang);
int rmi_script_servant_start(struct rmi_space *sp);
int rmi_script_attach(struct rmi_space *sp, struct process *proc);
int rmi_script_serve(struct process *proc, uint32_t timeout_ms);

int rmi_event_subscribers(const struct rmi_space *sp, const struct rmi_symbol *sym);
int rmi_event_subscribe(struct rmi_space *sp, struct rmi_symbol *ev, rmi_principal_t who, rmi_event_fn_t fn, void *ctx,
                        struct rmi_host *rt, int cb, struct process *proc);
int rmi_event_unsubscribe(struct rmi_space *sp, const char *event, int id, rmi_principal_t who);
int rmi_subscribe_script(rmi_space_t h, const char *event, struct rmi_host *rt, int cb);
void rmi_event_drop_host(struct rmi_host *h);
void rmi_event_drop_space(struct rmi_space *sp);
void rmi_event_drop_process(struct process *p);
int rmi_ring_pop(struct rmi_subscription *sub, char *name, uint8_t **data, uint32_t *len, int *nargs);
int rmi_event_poll(int id, rmi_principal_t who, uint32_t timeout_ms, char *name, uint8_t **data, uint32_t *len,
                   int *nargs, int *out_id);
int64_t rmi_future_start(struct rmi_space *sp, const char *fn, rmi_principal_t caller, const rmi_value_t *args, int nargs,
                         rmi_event_fn_t done, void *ctx, struct rmi_host *rt, int cb, struct process *proc);
int rmi_future_wait_id(int64_t id, rmi_principal_t who, uint32_t timeout_ms, rmi_value_t *ret, int cap, int *nret);
void rmi_future_drop_process(struct process *p);
void rmi_future_get(struct rmi_future *fut);
void rmi_future_put(struct rmi_future *fut);
int rmi_call_as(rmi_space_t h, const char *fn, rmi_principal_t who, const rmi_value_t *args, int nargs, rmi_value_t *ret,
                int cap, int *nret);

int rmi_servant_call(struct rmi_space *sp, const char *fn, rmi_principal_t caller, const rmi_value_t *args,
                     int nargs, rmi_value_t *ret, int cap, int *nret);
int rmi_servant_start(struct rmi_space *sp);
/* Same as rmi_servant_start(), but starts `exe` (the script servant image)
 * instead of the implementation of the space. */
int rmi_servant_start_image(struct rmi_space *sp, const char *exe);
/* Asks the servant of sp to load the script implementation of the space
 * and waits for the result. */
int rmi_servant_load(struct rmi_space *sp);
/* Live spaces whose servant is the process p (a registered space with a
 * servant is never freed, so the pointers stay valid). */
int rmi_servants_of(struct process *p, struct rmi_space **out, int max);
/* The pid of the servant process of the space, 0 when it has none. */
int rmi_servant_pid(rmi_space_t h);
struct rmi_servant *rmi_servant_attach(struct rmi_space *sp, struct process *proc);
void rmi_servant_detach(struct rmi_servant *srv);
int rmi_servant_recv(struct rmi_servant *srv, uint32_t timeout_ms, struct rmi_msg *msg, uint8_t *buf, uint32_t cap);
int rmi_servant_reply(struct rmi_servant *srv, uint32_t seq, int status, const uint8_t *buf, uint32_t len);
void rmi_servant_stop(struct rmi_space *sp);
void rmi_servant_release(struct rmi_space *sp);
void rmi_proc_exit_hook(struct process *p);
/* Process space: keeps the exit status of a child collectable and drops the
 * uncollected children of the exiting process. */
void rmi_space_process_on_exit(struct process *p);

int rmi_shm_create(struct rmi_symbol *sym, uint32_t size);
void rmi_shm_destroy(struct rmi_symbol *sym);
int rmi_shm_read(struct rmi_symbol *sym, void *buf, uint32_t n, uint64_t off);
int rmi_shm_read_ufile(struct ufile *f, void *buf, uint32_t n, uint64_t off);
int rmi_shm_write_ufile(struct ufile *f, const void *buf, uint32_t n, uint64_t off);
int rmi_shm_write(struct rmi_symbol *sym, const void *buf, uint32_t n, uint64_t off);
void *rmi_shm_kernel_ptr(struct rmi_symbol *sym, uint32_t index);
int rmi_shm_map_fd(struct rmi_symbol *sym, struct process *proc);

int rmi_format_build(struct rmi_space *sp, const char *text);
const char *rmi_access_name(int access, char *buf, size_t cap);
int rmi_access_from_name(const char *name);
const char *rmi_lang_name(int lang);

#endif
