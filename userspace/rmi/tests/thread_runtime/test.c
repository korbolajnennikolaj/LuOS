// SPDX-License-Identifier: MIT
#include "transport.h"

#include <assert.h>
#include <pthread.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <linux/futex.h>
#include <unistd.h>
#include <errno.h>

enum { THREADS = 4, ITERATIONS = 1000 };
static _Thread_local void *tls;
static pthread_barrier_t barrier;
size_t state_size(void);
size_t guest_test_control_size(void);
int guest_pthread_once(unsigned int *, void (*)(void));
void guest_rmi_thread_exit(void *) __attribute__((noreturn));
void *rmi_cxx_eh_globals(void);
static unsigned int once_control, abandoned_once, init_count;

void *guest_malloc(size_t n);
void *guest_realloc(void *ptr, size_t n);
void *guest_calloc(size_t n, size_t size);
void guest_free(void *ptr);
int *guest___errno_location(void);
extern int guest_errno;

static void sync_threads(void) {
    int r = pthread_barrier_wait(&barrier);
    assert(r == 0 || r == PTHREAD_BARRIER_SERIAL_THREAD);
}

long rmi_syscall3(long nr, long ptr, long b, long c) {
    (void)b;
    (void)c;
    assert(nr == RMI_DOORBELL_NR_LONG);
    struct rmi_msg *m = (struct rmi_msg *)ptr;
    switch (m->op) {
        case RMI_OP_THREAD_TLS: return (long)tls;
        case RMI_OP_FUTEX_WAIT: {
            long r = syscall(SYS_futex, (void *)(uintptr_t)m->aux[0],
                             FUTEX_WAIT_PRIVATE, (uint32_t)m->aux[1], NULL, NULL, 0);
            if (r >= 0) return RMI_OK;
            if (errno == EAGAIN) return RMI_ERR_AGAIN;
            if (errno == EINTR) return RMI_ERR_INTR;
            return RMI_ERR_INVAL;
        }
        case RMI_OP_FUTEX_WAKE:
            return syscall(SYS_futex, (void *)(uintptr_t)m->aux[0],
                           FUTEX_WAKE_PRIVATE, (uint32_t)m->aux[1], NULL, NULL, 0);
        case RMI_OP_THREAD_EXIT:
            free(tls);
            pthread_exit(NULL);
        default: assert(0);
    }
    return RMI_ERR_INVAL;
}

void rmi_yield(void) {
    sched_yield();
}

void *rmi_vm_map(uint64_t len) {
    void *p = mmap(NULL, (size_t)len, PROT_READ | PROT_WRITE,
                   MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    return p == MAP_FAILED ? NULL : p;
}

int rmi_vm_unmap(void *p, uint64_t len) {
    return munmap(p, (size_t)len) == 0 ? RMI_OK : RMI_ERR_INVAL;
}

void rmi_exit(int code) {
    exit(code);
}

int rmi_doorbell(struct rmi_msg *m) {
    if (m->op == RMI_OP_CALL) {
        sync_threads();
        m->aux[1] = 1;
        return RMI_OK;
    }
    if (m->op == RMI_OP_IMPORT) {
        m->space = strtoul(m->name, NULL, 10);
        return RMI_OK;
    }
    return RMI_ERR_PERM;
}

static void init(void) {
    ++init_count;
    usleep(1000);
}

static void abandon(void) {
    guest_rmi_thread_exit(NULL);
}
static void *abandon_worker(void *arg) {
    (void)arg;
    tls = calloc(1, guest_test_control_size());
    assert(tls);
    (void)guest_pthread_once(&abandoned_once, abandon);
    assert(0);
    return NULL;
}
static void *worker(void *arg) {
    unsigned id = (unsigned)(uintptr_t)arg;
    tls = calloc(1, state_size());
    assert(tls);
    unsigned char *eh = rmi_cxx_eh_globals();
    assert(eh && *eh == 0);
    *eh = (unsigned char)id + 1;
    sync_threads();
    assert(guest_pthread_once(&once_control, init) == 0 && init_count == 1);
    assert(*eh == id + 1);
    char str[64], name[16];
    snprintf(name, sizeof(name), "%u", id + 1);
    assert(rmi_import(RMI_NAMED, name) == id + 1);
    for (unsigned i = 0; i < ITERATIONS; ++i) {
        rmi_value_t in, out;
        snprintf(str, sizeof(str), "%u:%u", id, i);
        rmi_arena_reset();
        assert(rmi_value_set_str(&in, str) == RMI_OK);
        sync_threads();
        assert(strcmp(in.u.s, str) == 0);
        int n = 0;
        assert(rmi_call(1, "echo", &in, 1, &out, 1, &n) == RMI_OK);
        sync_threads();
        assert(n == 1 && out.type == RMI_STR && strcmp(out.u.s, str) == 0);
        if (id == 0) assert(rmi_unload(1) == RMI_ERR_PERM);
        sync_threads();
        assert(rmi_errno() == (id == 0 ? RMI_ERR_PERM : 0));
        *guest___errno_location() = (int)id + 17;
        size_t bytes = 1 + (i * 43 + id * 67) % 2048;
        unsigned char *mem = guest_malloc(bytes);
        assert(mem);
        memset(mem, (int)id + 1, bytes);
        unsigned char *zero = guest_calloc(11, 37);
        assert(zero);
        for (size_t j = 0; j < 11 * 37; j++) assert(zero[j] == 0);
        sync_threads();
        mem = guest_realloc(mem, bytes + 2120);
        assert(mem);
        for (size_t j = 0; j < bytes; j++) assert(mem[j] == id + 1);
        assert(*guest___errno_location() == (int)id + 17);
        guest_free(mem);
        guest_free(zero);
        sync_threads();
    }
    free(tls);
    return NULL;
}

int main(void) {
    rmi_value_t v;
    guest_errno = 133;
    assert(guest___errno_location() == &guest_errno);
    assert(rmi_value_set_str(&v, "initial thread") == RMI_OK);
    assert(pthread_barrier_init(&barrier, NULL, THREADS) == 0);
    pthread_t abandoned;
    assert(pthread_create(&abandoned, NULL, abandon_worker, NULL) == 0);
    assert(pthread_join(abandoned, NULL) == 0);
    assert(abandoned_once == 0 && init_count == 0);
    assert(guest_pthread_once(&abandoned_once, init) == 0 && init_count == 1);
    init_count = 0;
    pthread_t t[THREADS];
    for (unsigned i = 0; i < THREADS; ++i)
        assert(pthread_create(&t[i], NULL, worker, (void *)(uintptr_t)i) == 0);
    for (unsigned i = 0; i < THREADS; ++i)
        assert(pthread_join(t[i], NULL) == 0);
    assert(pthread_barrier_destroy(&barrier) == 0);
    assert(strcmp(v.u.s, "initial thread") == 0 && rmi_errno() == 0);
    assert(*guest___errno_location() == 133);
    assert(*(unsigned char *)rmi_cxx_eh_globals() == 0);
    assert(init_count == 1);
    puts("PASS: concurrent RMI buffers, errno, allocator, EH TLS and pthread_once (including exited initializer; host transport)");
    return 0;
}
