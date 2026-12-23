// SPDX-License-Identifier: MIT

#include "rmi_sys.h"
#include "rmi_thread_state.h"
#include <errno.h>
#include <pthread.h>
#include <stddef.h>
#include <string.h>
#include <stdlib.h>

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
    void *allocation;
    size_t allocation_size;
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

/* Set once during ELF startup, before constructors or worker creation. */
static const unsigned char *tls_image;
static size_t tls_filesz, tls_span;

/* AMD64 TLSGD can occur in archive members built as PIC. All native
 * executables have one static TLS module; DSOs are not loadable. */
struct rmi_tls_index { uintptr_t module, offset; };
void *__tls_get_addr(const struct rmi_tls_index *index) {
    if (!index || index->module != 1 || index->offset >= tls_span)
        return NULL;
    uintptr_t tp;
    __asm__ volatile ("movq %%fs:0,%0" : "=r"(tp));
    return (void *)(tp - tls_span + index->offset);
}

static struct control *allocate_control(size_t stack_bytes) {
    size_t prefix = (tls_span + PAGE - 1) & ~(PAGE - 1);
    size_t control_bytes = (sizeof(struct control) + PAGE - 1) & ~(PAGE - 1);
    size_t total = prefix + control_bytes + stack_bytes;
    unsigned char *base = rmi_vm_map(total);
    if (!base) return NULL;
    struct control *ctrl = (struct control *)(base + prefix);
    ctrl->state.self = ctrl;
    ctrl->allocation = base;
    ctrl->allocation_size = total;
    /* Anonymous mappings start zeroed, supplying both .tbss and all
     * per-thread SDK state. Only .tdata comes from the executable. */
    if (tls_filesz) memcpy((unsigned char *)ctrl - tls_span, tls_image, tls_filesz);
    return ctrl;
}

int rmi_static_tls_init(const void *image, size_t filesz, size_t memsz, size_t align) {
    if (!align) align = 1;
    if (filesz > memsz || (filesz && !image) || memsz > (64u << 20) ||
        (align & (align - 1)) || align > PAGE || ((uintptr_t)image & (align - 1)))
        return EINVAL;
    if (tls_span) return EBUSY;
    if (!memsz) return 0;
    tls_image = image;
    tls_filesz = filesz;
    tls_span = (memsz + align - 1) & ~(align - 1);
    struct control *ctrl = allocate_control(0);
    if (!ctrl) return ENOMEM;
    ctrl->state.is_initial = 1;
    long r = request(RMI_OP_THREAD_INIT_TLS, (uintptr_t)ctrl, 0, 0, 0, 0);
    if (r != RMI_OK) {
        (void)rmi_vm_unmap(ctrl->allocation, ctrl->allocation_size);
        return err(r);
    }
    return 0;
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
extern void rmi_cxx_thread_finalize(void) __attribute__((weak));

void rmi_thread_exit(void *result) {
    if (rmi_cxx_thread_finalize) rmi_cxx_thread_finalize();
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
    struct control *ctrl = allocate_control(STACK);
    if (!ctrl) return ENOMEM;
    ctrl->entry = fn;
    ctrl->arg = arg;
    uintptr_t sp = (uintptr_t)ctrl->allocation + ctrl->allocation_size - 8;
    long tid = request(RMI_OP_THREAD_CREATE, (uintptr_t)start, sp, (uintptr_t)ctrl, (uintptr_t)ctrl, 0);
    if (tid < 0) {
        rmi_vm_unmap(ctrl->allocation, ctrl->allocation_size);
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
    (void)rmi_vm_unmap(ctrl->allocation, ctrl->allocation_size);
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
/* Keep the existing four-byte, zero-initialized RMI mutex ABI. Recursive
 * and error-checking POSIX mutexes are explicit (init with attributes) and
 * record full thread identities in process-local metadata. A tagged futex
 * word retains the normal 0/1/2 lock protocol in its low bits. */
#define MUTEX_TAG 0x80000000u
struct mutex_extra {
    struct mutex_extra *next;
    pthread_mutex_t *mutex;
    uintptr_t owner;
    unsigned depth;
    int type;
};
static struct mutex_extra *mutex_extras;
static unsigned mutex_extra_gate;
static int gnu_pthread_profile;
void rmi_gnu_pthread_profile_enable(void){gnu_pthread_profile=1;}
static void mutex_extra_enter(void) {
    while(__atomic_exchange_n(&mutex_extra_gate,1,__ATOMIC_ACQUIRE))rmi_yield();
}
static void mutex_extra_leave(void){__atomic_store_n(&mutex_extra_gate,0,__ATOMIC_RELEASE);}
static struct mutex_extra *mutex_extra_find(pthread_mutex_t *m){
    struct mutex_extra *e;mutex_extra_enter();
    for(e=mutex_extras;e&&e->mutex!=m;e=e->next) { }
    mutex_extra_leave();return e;
}
int pthread_mutexattr_init(pthread_mutexattr_t *a){if(!a)return EINVAL;a->type=PTHREAD_MUTEX_NORMAL;return 0;}
int pthread_mutexattr_destroy(pthread_mutexattr_t *a){return a?0:EINVAL;}
int pthread_mutexattr_settype(pthread_mutexattr_t *a,int type){
    if(!a||type<PTHREAD_MUTEX_NORMAL||type>PTHREAD_MUTEX_ERRORCHECK)return EINVAL;
    a->type=type;return 0;
}
int pthread_mutexattr_gettype(const pthread_mutexattr_t *a,int *type){if(!a||!type)return EINVAL;*type=a->type;return 0;}
int pthread_mutex_init(pthread_mutex_t *m,const pthread_mutexattr_t *attr){
    if(!m)return EINVAL;
    int type=attr?attr->type:PTHREAD_MUTEX_NORMAL;
    if(type!=PTHREAD_MUTEX_NORMAL&&type!=PTHREAD_MUTEX_RECURSIVE&&type!=PTHREAD_MUTEX_ERRORCHECK)return EINVAL;
    if(gnu_pthread_profile)m->kind=type;
    if(type==PTHREAD_MUTEX_NORMAL){m->word=0;return 0;}
    struct mutex_extra *e=calloc(1,sizeof(*e));if(!e)return ENOMEM;
    e->mutex=m;e->type=type;
    mutex_extra_enter();e->next=mutex_extras;mutex_extras=e;mutex_extra_leave();
    __atomic_store_n(&m->word,MUTEX_TAG,__ATOMIC_RELEASE);return 0;
}
int pthread_mutex_destroy(pthread_mutex_t *m){
    if(!m)return EINVAL;
    uint32_t word=__atomic_load_n(&m->word,__ATOMIC_ACQUIRE);
    if(!(word&MUTEX_TAG))return word?EBUSY:0;
    if(word!=MUTEX_TAG)return EBUSY;
    mutex_extra_enter();struct mutex_extra **p=&mutex_extras;
    while(*p&&(*p)->mutex!=m)p=&(*p)->next;
    struct mutex_extra *e=*p;if(e)*p=e->next;mutex_extra_leave();
    if(!e)return EINVAL;
    free(e);m->word=0;return 0;
}
/* GNU std::recursive_mutex uses a constant initializer whose kind field
 * is outside the compact legacy mutex. Read that field only in the
 * explicit GNU profile, where every pthread object uses 40-byte storage. */
static int pthread_gnu_static_mutex(pthread_mutex_t *m){
    if(!gnu_pthread_profile)return 0;
    uint32_t word=__atomic_load_n(&m->word,__ATOMIC_ACQUIRE);
    if(word&MUTEX_TAG||m->kind==PTHREAD_MUTEX_NORMAL)return 0;
    if(m->kind!=PTHREAD_MUTEX_RECURSIVE&&m->kind!=PTHREAD_MUTEX_ERRORCHECK)return EOPNOTSUPP;
    mutex_extra_enter();word=__atomic_load_n(&m->word,__ATOMIC_ACQUIRE);
    if(!(word&MUTEX_TAG)){
        if(word){mutex_extra_leave();return EINVAL;}
        struct mutex_extra *e=calloc(1,sizeof(*e));if(!e){mutex_extra_leave();return ENOMEM;}
        e->mutex=m;e->type=m->kind;e->next=mutex_extras;mutex_extras=e;
        __atomic_store_n(&m->word,MUTEX_TAG,__ATOMIC_RELEASE);
    }
    mutex_extra_leave();return 0;
}
static int pthread_mutex_acquire(pthread_mutex_t *m,int tryonly){
    if(!m)return EINVAL;
    int g=pthread_gnu_static_mutex(m);if(g)return g;
    if(!(__atomic_load_n(&m->word,__ATOMIC_ACQUIRE)&MUTEX_TAG))return tryonly?rmi_mutex_trylock((struct rmi_mutex*)m):rmi_mutex_lock((struct rmi_mutex*)m);
    struct mutex_extra *e=mutex_extra_find(m);if(!e)return EINVAL;
    uintptr_t self=(uintptr_t)rmi_thread_self();if(!self)return EINVAL;
    if(__atomic_load_n(&e->owner,__ATOMIC_ACQUIRE)==self){
        if(e->type!=PTHREAD_MUTEX_RECURSIVE)return tryonly?EBUSY:EDEADLK;
        if(e->depth==~0u)return EAGAIN;
        ++e->depth;return 0;
    }
    uint32_t want=MUTEX_TAG;
    if(!__atomic_compare_exchange_n(&m->word,&want,MUTEX_TAG|1u,0,__ATOMIC_ACQUIRE,__ATOMIC_RELAXED)){
        if(tryonly)return EBUSY;
        while(__atomic_exchange_n(&m->word,MUTEX_TAG|2u,__ATOMIC_ACQUIRE)!=MUTEX_TAG){
            int r=rmi_futex_wait(&m->word,MUTEX_TAG|2u,0);if(r&&r!=EAGAIN&&r!=EINTR)return r;
        }
    }
    e->depth=1;__atomic_store_n(&e->owner,self,__ATOMIC_RELEASE);return 0;
}
int pthread_mutex_lock(pthread_mutex_t *m){return pthread_mutex_acquire(m,0);}
int pthread_mutex_trylock(pthread_mutex_t *m){return pthread_mutex_acquire(m,1);}
int pthread_mutex_unlock(pthread_mutex_t *m){
    if(!m)return EINVAL;
    if(!(__atomic_load_n(&m->word,__ATOMIC_ACQUIRE)&MUTEX_TAG))return rmi_mutex_unlock((struct rmi_mutex*)m);
    struct mutex_extra *e=mutex_extra_find(m);if(!e)return EINVAL;
    if(__atomic_load_n(&e->owner,__ATOMIC_ACQUIRE)!=(uintptr_t)rmi_thread_self()||!e->depth)return EPERM;
    if(--e->depth)return 0;
    __atomic_store_n(&e->owner,0,__ATOMIC_RELEASE);
    uint32_t previous=__atomic_exchange_n(&m->word,MUTEX_TAG,__ATOMIC_RELEASE);
    if(previous==(MUTEX_TAG|2u)){int r=rmi_futex_wake(&m->word,1);if(r<0)return -r;}return 0;
}
int pthread_cancel(pthread_t t){return rmi_thread_cancel(t);}
void pthread_testcancel(void){rmi_thread_testcancel();}
int pthread_cond_init(pthread_cond_t *c, const pthread_condattr_t *attr) {
    if (!c || attr) return attr ? EOPNOTSUPP : EINVAL;
    c->sequence = 0;
    return 0;
}
int pthread_cond_destroy(pthread_cond_t *c) { return c ? 0 : EINVAL; }
int pthread_cond_wait(pthread_cond_t *c,pthread_mutex_t *m){
    if(!c||!m)return EINVAL;
    uint32_t seq=__atomic_load_n(&c->sequence,__ATOMIC_ACQUIRE);
    int r=pthread_mutex_unlock(m);if(r)return r;
    r=rmi_futex_wait(&c->sequence,seq,0);
    int acquired=pthread_mutex_lock(m);return acquired?acquired:(r==EAGAIN||r==EINTR?0:r);
}
int pthread_cond_signal(pthread_cond_t *c) { return rmi_cond_signal(c); }
int pthread_cond_broadcast(pthread_cond_t *c) { return rmi_cond_broadcast(c); }
