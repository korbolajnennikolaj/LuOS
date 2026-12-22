// SPDX-License-Identifier: MIT

#include "rmi_sys.h"
#include "rmi_thread_state.h"
#include <errno.h>
#include <pthread.h>
#include <stddef.h>

#define PAGE 4096ul
#define STACK (1024ul * 1024ul)
struct key_values {
    struct { pthread_key_t key; void *value; } slot[PTHREAD_KEYS_MAX];
};
struct control {
    struct rmi_thread_state state;
    void *(*entry)(void *);
    void *arg;
    void *result;
    struct key_values values;
};

static long request(unsigned op, uintptr_t a, uintptr_t b, uintptr_t c, uintptr_t d, unsigned ms) {
    struct rmi_msg m;
    rmi_msg_init(&m, op);
    m.aux[0] = a;
    m.aux[1] = b;
    m.aux[2] = c;
    m.aux[3] = d;
    m.timeout_ms = ms;
    return rmi_syscall3(RMI_DOORBELL_NR_LONG, (long)&m, 0, 0);
}

static int err(long r) {
    switch (r) {
        case RMI_ERR_AGAIN: return EAGAIN;
        case RMI_ERR_INTR: return EINTR;
        case RMI_ERR_TIMEOUT: return ETIMEDOUT;
        case RMI_ERR_LOOP: return EDEADLK;
        case RMI_ERR_BUSY: return EBUSY;
        case RMI_ERR_NOENT: return ESRCH;
        case RMI_ERR_NOMEM: return ENOMEM;
        case RMI_ERR_NOSYS: return ENOSYS;
        default: return EINVAL;
    }
}

static size_t mapping_size(void) {
    return ((sizeof(struct control) + PAGE - 1) & ~(PAGE - 1)) + STACK;
}

/* Key generations prevent a deleted slot from exposing its former value
 * after reuse. Values themselves belong to the calling thread only. */
static struct {
    pthread_key_t key;
    void (*destructor)(void *);
} keys[PTHREAD_KEYS_MAX];
static unsigned keys_lock;
static pthread_key_t next_key = PTHREAD_KEYS_MAX;
static struct key_values main_values;

static struct key_values *current_values(void) {
    long base = request(RMI_OP_THREAD_TLS, 0, 0, 0, 0, 0);
    return base > 0 ? &((struct control *)base)->values : &main_values;
}

int pthread_key_create(pthread_key_t *out, void (*destructor)(void *)) {
    if (!out) return EINVAL;
    int r = EAGAIN;
    rmi_runtime_lock(&keys_lock);
    for (unsigned i = 0; i < PTHREAD_KEYS_MAX && next_key <= UINT32_MAX - PTHREAD_KEYS_MAX; ++i) {
        if (keys[i].key) continue;
        keys[i].key = next_key + i;
        next_key += PTHREAD_KEYS_MAX;
        keys[i].destructor = destructor;
        *out = keys[i].key;
        r = 0;
        break;
    }
    rmi_runtime_unlock(&keys_lock);
    return r;
}

int pthread_key_delete(pthread_key_t key) {
    unsigned i = key % PTHREAD_KEYS_MAX;
    rmi_runtime_lock(&keys_lock);
    int valid = key && keys[i].key == key;
    if (valid) { keys[i].key = 0; keys[i].destructor = NULL; }
    rmi_runtime_unlock(&keys_lock);
    return valid ? 0 : EINVAL;
}

int pthread_setspecific(pthread_key_t key, const void *value) {
    unsigned i = key % PTHREAD_KEYS_MAX;
    struct key_values *v = current_values();
    rmi_runtime_lock(&keys_lock);
    int valid = key && keys[i].key == key;
    if (valid) { v->slot[i].key = key; v->slot[i].value = (void *)value; }
    rmi_runtime_unlock(&keys_lock);
    return valid ? 0 : EINVAL;
}

void *pthread_getspecific(pthread_key_t key) {
    unsigned i = key % PTHREAD_KEYS_MAX;
    struct key_values *v = current_values();
    rmi_runtime_lock(&keys_lock);
    void *value = key && keys[i].key == key && v->slot[i].key == key ? v->slot[i].value : NULL;
    rmi_runtime_unlock(&keys_lock);
    return value;
}

static void destroy_values(struct key_values *v) {
    for (unsigned pass = 0; pass < PTHREAD_DESTRUCTOR_ITERATIONS; ++pass) {
        int invoked = 0;
        for (unsigned i = 0; i < PTHREAD_KEYS_MAX; ++i) {
            void *value = v->slot[i].value;
            if (!value) continue;
            v->slot[i].value = NULL;
            rmi_runtime_lock(&keys_lock);
            void (*destroy)(void *) = keys[i].key == v->slot[i].key ? keys[i].destructor : NULL;
            rmi_runtime_unlock(&keys_lock);
            if (destroy) { destroy(value); invoked = 1; }
        }
        if (!invoked) break;
    }
}

struct rmi_once_call {
    pthread_once_t *control;
    struct rmi_once_call *previous;
};

int pthread_once(pthread_once_t *control, void (*init)(void)) {
    if (!control || !init) return EINVAL;
    for (;;) {
        unsigned int value = __atomic_load_n(control, __ATOMIC_ACQUIRE);
        if (value == 2) return 0;
        if (value == 0) {
            if (!__atomic_compare_exchange_n(control, &value, 1, 0,
                                             __ATOMIC_ACQUIRE, __ATOMIC_RELAXED))
                continue;
            struct rmi_thread_state *state = rmi_thread_state_current();
            struct rmi_once_call call = {control, state->once_calls};
            state->once_calls = &call;
            init();
            state->once_calls = call.previous;
            __atomic_store_n(control, 2, __ATOMIC_RELEASE);
            rmi_futex_wake(control, 0x7fffffff);
            return 0;
        }
        if (value != 1) return EINVAL;
        int r = rmi_futex_wait(control, 1, 0);
        if (r && r != EAGAIN && r != EINTR) return r;
    }
}

static void reset_once_calls(void) {
    struct rmi_thread_state *state = rmi_thread_state_current();
    while (state->once_calls) {
        struct rmi_once_call *call = state->once_calls;
        state->once_calls = call->previous;
        __atomic_store_n(call->control, 0, __ATOMIC_RELEASE);
        rmi_futex_wake(call->control, 0x7fffffff);
    }
}

extern void rmi_egl_thread_release(void) __attribute__((weak));

void rmi_thread_exit(void *result) {
    if (rmi_egl_thread_release) rmi_egl_thread_release();
    reset_once_calls();
    long base = request(RMI_OP_THREAD_TLS, 0, 0, 0, 0, 0);
    destroy_values(base > 0 ? &((struct control *)base)->values : &main_values);
    if (base > 0) ((struct control *)base)->result = result;
    (void)request(RMI_OP_THREAD_EXIT, 0, 0, 0, 0, 0);
    __builtin_trap();
}

static void start(void *ptr) {
    struct control *c = ptr;
    rmi_thread_exit(c->entry(c->arg));
}

int rmi_thread_create(rmi_thread_t *out, void *(*fn)(void *), void *arg) {
    if (!out || !fn) return EINVAL;
    size_t size = mapping_size();
    struct control *ctrl = rmi_vm_map(size);
    if (!ctrl) return ENOMEM;
    ctrl->entry = fn;
    ctrl->arg = arg;
    uintptr_t sp = (uintptr_t)ctrl + size - 8;
    long tid = request(RMI_OP_THREAD_CREATE, (uintptr_t)start, sp, (uintptr_t)ctrl, (uintptr_t)ctrl, 0);
    if (tid < 0) {
        rmi_vm_unmap(ctrl, size);
        return err(tid);
    }
    *out = (rmi_thread_t)(uintptr_t)tid;
    return 0;
}

int rmi_thread_join(rmi_thread_t thread, void **result) {
    long value = request(RMI_OP_THREAD_JOIN, (uintptr_t)thread, 0, 0, 0, 0);
    if (value < 0) return err(value);
    struct control *ctrl = (struct control *)value;
    if (result) *result = ctrl->result;
    /* The kernel has consumed the join. It must not be reported as
     * retryable even if a damaged process has already altered its VMA. */
    (void)rmi_vm_unmap(ctrl, mapping_size());
    return 0;
}

rmi_thread_t rmi_thread_self(void) {
    long tid = request(RMI_OP_THREAD_SELF, 0, 0, 0, 0, 0);
    return tid > 0 ? (rmi_thread_t)(uintptr_t)tid : NULL;
}

int rmi_thread_cancel(rmi_thread_t thread) {
    long r = request(RMI_OP_THREAD_CANCEL, (uintptr_t)thread, 0, 0, 0, 0);
    return r < 0 ? err(r) : 0;
}

void rmi_thread_testcancel(void) {
    if (request(RMI_OP_THREAD_CANCELLED, 0, 0, 0, 0, 0) == 1) rmi_thread_exit(RMI_THREAD_CANCELED);
}

int rmi_futex_wait(uint32_t *p, uint32_t expected, uint32_t timeout_ms) {
    long r = request(RMI_OP_FUTEX_WAIT, (uintptr_t)p, expected, 0, 0, timeout_ms);
    return r < 0 ? err(r) : 0;
}

int rmi_futex_wake(uint32_t *p, int count) {
    if (count < 0) return -EINVAL;
    long r = request(RMI_OP_FUTEX_WAKE, (uintptr_t)p, (unsigned)count, 0, 0, 0);
    return r < 0 ? -err(r) : (int)r;
}

int rmi_mutex_trylock(struct rmi_mutex *m) {
    uint32_t want = 0;
    return !m ? EINVAL : __atomic_compare_exchange_n(&m->word, &want, 1, 0, __ATOMIC_ACQUIRE,
                                                       __ATOMIC_RELAXED) ? 0 : EBUSY;
}

int rmi_mutex_lock(struct rmi_mutex *m) {
    int r = rmi_mutex_trylock(m);
    if (r != EBUSY) return r;
    while (__atomic_exchange_n(&m->word, 2, __ATOMIC_ACQUIRE) != 0) {
        r = rmi_futex_wait(&m->word, 2, 0);
        if (r && r != EAGAIN && r != EINTR) return r;
    }
    return 0;
}

int rmi_mutex_unlock(struct rmi_mutex *m) {
    if (!m) return EINVAL;
    uint32_t prev = __atomic_exchange_n(&m->word, 0, __ATOMIC_RELEASE);
    if (prev == 2) {
        int n = rmi_futex_wake(&m->word, 1);
        if (n < 0) return -n;
    }
    return prev ? 0 : EPERM;
}

int rmi_cond_wait(struct rmi_cond *c, struct rmi_mutex *m) {
    if (!c || !m) return EINVAL;
    uint32_t seq = __atomic_load_n(&c->sequence, __ATOMIC_ACQUIRE);
    int r = rmi_mutex_unlock(m);
    if (r) return r;
    r = rmi_futex_wait(&c->sequence, seq, 0);
    int acquired = rmi_mutex_lock(m);
    return acquired ? acquired : r == EAGAIN || r == EINTR ? 0 : r;
}

static int notify(struct rmi_cond *c, int n) {
    if (!c) return EINVAL;
    __atomic_add_fetch(&c->sequence, 1, __ATOMIC_RELEASE);
    int r = rmi_futex_wake(&c->sequence, n);
    return r < 0 ? -r : 0;
}

int rmi_cond_signal(struct rmi_cond *c) { return notify(c, 1); }
int rmi_cond_broadcast(struct rmi_cond *c) { return notify(c, 0x7fffffff); }

int pthread_create(pthread_t *t, const pthread_attr_t *attr, void *(*fn)(void *), void *p) {
    return attr ? EOPNOTSUPP : rmi_thread_create(t, fn, p);
}
int pthread_join(pthread_t t, void **p) { return rmi_thread_join(t, p); }
pthread_t pthread_self(void) { return rmi_thread_self(); }
int pthread_equal(pthread_t a, pthread_t b) { return a == b; }
void pthread_exit(void *result) { rmi_thread_exit(result); }
int pthread_mutex_init(pthread_mutex_t *m, const pthread_mutexattr_t *attr) {
    if (!m || attr) return attr ? EOPNOTSUPP : EINVAL;
    m->word = 0;
    return 0;
}
int pthread_mutex_destroy(pthread_mutex_t *m) {
    return !m ? EINVAL : __atomic_load_n(&m->word, __ATOMIC_RELAXED) ? EBUSY : 0;
}
int pthread_mutex_lock(pthread_mutex_t *m) { return rmi_mutex_lock(m); }
int pthread_mutex_trylock(pthread_mutex_t *m) { return rmi_mutex_trylock(m); }
int pthread_mutex_unlock(pthread_mutex_t *m) { return rmi_mutex_unlock(m); }
int pthread_cond_init(pthread_cond_t *c, const pthread_condattr_t *attr) {
    if (!c || attr) return attr ? EOPNOTSUPP : EINVAL;
    c->sequence = 0;
    return 0;
}
int pthread_cond_destroy(pthread_cond_t *c) { return c ? 0 : EINVAL; }
int pthread_cond_wait(pthread_cond_t *c, pthread_mutex_t *m) { return rmi_cond_wait(c, m); }
int pthread_cond_signal(pthread_cond_t *c) { return rmi_cond_signal(c); }
int pthread_cond_broadcast(pthread_cond_t *c) { return rmi_cond_broadcast(c); }
