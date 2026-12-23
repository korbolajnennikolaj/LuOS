// SPDX-License-Identifier: MIT
// Copyright (c) 2026 korbolajnennikolaj

#define _GNU_SOURCE
#include <dlfcn.h>
#include <elf.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <pthread.h>
#include <sched.h>
#include <sys/sysinfo.h>
#include <time.h>
#include <stddef.h>
#include <limits.h>
#include "rmi_sys.h"
#include "include/rmi/scheduler.h"

#if !defined(__GLIBC__) || !defined(__x86_64__) || __GNUC__ != 14
#error This profile requires x86-64 glibc headers and GCC 14 libstdc++
#endif
_Static_assert(sizeof(pthread_t) == sizeof(void *), "pthread handle ABI");
_Static_assert(offsetof(pthread_mutex_t, __data.__lock) == 0, "mutex lock word ABI");
_Static_assert(sizeof(pthread_mutex_t)==40&&offsetof(pthread_mutex_t,__data.__kind)==16,"GNU mutex kind layout");
_Static_assert(offsetof(pthread_cond_t, __data.__wseq) == 0, "condition sequence ABI");


extern const Elf64_Ehdr __ehdr_start;
extern char **environ;

/* LuOS native processes neither change identity nor gain exec privileges. */
char *secure_getenv(const char *name) { return getenv(name); }
char *gettext(const char *msgid) { return (char *)msgid; }
/* The symbol is intentionally always zero: the archive must use atomic
 * operations before as well as after the first native thread creation. */
char __libc_single_threaded = 0;

int get_nprocs(void) {
    int cores = rmi_scheduler_cores();
    return cores > 0 ? cores : 1;
}

int sched_yield(void) {
    rmi_yield();
    return 0;
}

int nanosleep(const struct timespec *req, struct timespec *remaining) {
    if (!req || req->tv_sec < 0 || req->tv_nsec < 0 || req->tv_nsec >= 1000000000L) {
        errno = EINVAL;
        return -1;
    }
    uint64_t sec = (uint64_t)req->tv_sec;
    while (sec > UINT32_MAX / 1000u) {
        rmi_sleep_ms((UINT32_MAX / 1000u) * 1000u);
        sec -= UINT32_MAX / 1000u;
    }
    uint64_t ms = sec * 1000u + ((uint64_t)req->tv_nsec + 999999u) / 1000000u;
    while (ms > UINT32_MAX) {
        rmi_sleep_ms(UINT32_MAX);
        ms -= UINT32_MAX;
    }
    rmi_sleep_ms((uint32_t)ms);
    if (remaining) *remaining = (struct timespec){0, 0};
    return 0;
}

int _dl_find_object(void *address, struct dl_find_object *out) {
    uintptr_t target = (uintptr_t)address;
    const Elf64_Ehdr *eh = &__ehdr_start;
    const Elf64_Phdr *ph = (const Elf64_Phdr *)((const char *)eh + eh->e_phoff);
    uintptr_t base = UINTPTR_MAX, end = 0;
    void *unwind = NULL;
    int found = 0;
    for (unsigned i = 0; i < eh->e_phnum; ++i) {
        if (ph[i].p_type == PT_LOAD) {
            uintptr_t lo = ph[i].p_vaddr;
            uintptr_t hi = lo + ph[i].p_memsz;
            if (lo < base) base = lo;
            if (hi > end) end = hi;
            if (lo <= target && target < hi) found = 1;
        } else if (ph[i].p_type == PT_GNU_EH_FRAME) {
            unwind = (void *)(uintptr_t)ph[i].p_vaddr;
        }
    }
    if (!found || !unwind) return -1;
    memset(out, 0, sizeof(*out));
    out->dlfo_map_start = (void *)base;
    out->dlfo_map_end = (void *)end;
    out->dlfo_eh_frame = unwind;
    return 0;
}

/* Itanium C++ ABI exception state. The Linux archive's definition uses
 * ELF TLS; this static profile uses the native SDK's per-thread state. */
extern void *rmi_cxx_eh_globals(void);
void *__cxa_get_globals(void) { return rmi_cxx_eh_globals(); }
void *__cxa_get_globals_fast(void) { return rmi_cxx_eh_globals(); }

void *__dso_handle = &__dso_handle;

struct fini_record {
    void (*fn)(void *);
    void *arg;
    void *dso;
    struct fini_record *next;
};
static struct fini_record *fini_head;
static unsigned fini_lock;

static void acquire(void) {
    while (__atomic_exchange_n(&fini_lock, 1, __ATOMIC_ACQUIRE)) rmi_yield();
}
static void release(void) { __atomic_store_n(&fini_lock, 0, __ATOMIC_RELEASE); }

int __cxa_atexit(void (*fn)(void *), void *arg, void *dso) {
    struct fini_record *rec = malloc(sizeof(*rec));
    if (!rec) return -1;
    rec->fn = fn; rec->arg = arg; rec->dso = dso;
    acquire();
    rec->next = fini_head;
    fini_head = rec;
    release();
    return 0;
}

void __cxa_finalize(void *dso) {
    for (;;) {
        acquire();
        struct fini_record **at = &fini_head;
        while (*at && dso && (*at)->dso != dso) at = &(*at)->next;
        struct fini_record *rec = *at;
        if (rec) *at = rec->next;
        release();
        if (!rec) break;
        rec->fn(rec->arg);
        free(rec);
    }
}

extern void (*__init_array_start[])(void), (*__init_array_end[])(void);
extern void (*__fini_array_start[])(void), (*__fini_array_end[])(void);
extern int main(int, char **);

/* Local-exec TLS in a fixed-address static executable: initialize from
 * its mapped PT_TLS template, never load a DSO or use a Linux syscall. */
extern int rmi_static_tls_init(const void *, size_t, size_t, size_t);
static int setup_tls(void) {
    const Elf64_Ehdr *eh = &__ehdr_start;
    if (eh->e_type != ET_EXEC || eh->e_phentsize != sizeof(Elf64_Phdr)) return -1;
    const Elf64_Phdr *ph = (const Elf64_Phdr *)((const char *)eh + eh->e_phoff);
    const Elf64_Phdr *tls = NULL;
    for (unsigned i = 0; i < eh->e_phnum; ++i) {
        if (ph[i].p_type != PT_TLS) continue;
        if (tls) return -1;
        tls = &ph[i];
    }
    if (!tls) return 0;
    if (tls->p_filesz) {
        unsigned i;
        for (i = 0; i < eh->e_phnum; ++i) {
            if (ph[i].p_type != PT_LOAD || !(ph[i].p_flags & PF_R) ||
                ph[i].p_vaddr > tls->p_vaddr) continue;
            uint64_t off = tls->p_vaddr - ph[i].p_vaddr;
            if (off <= ph[i].p_filesz && tls->p_filesz <= ph[i].p_filesz - off) break;
        }
        if (i == eh->e_phnum) return -1;
    }
    return rmi_static_tls_init((void *)(uintptr_t)tls->p_vaddr, tls->p_filesz,
                               tls->p_memsz, tls->p_align);
}

/* The Itanium guard's first byte is the initialized flag tested inline
 * by GCC. Keep the pending flag in the next byte and wait on the whole
 * aligned word, so a failed initializer can wake peers to retry. */
extern int rmi_futex_wait(uint32_t *, uint32_t, uint32_t);
extern int rmi_futex_wake(uint32_t *, int);
int __cxa_guard_acquire(void *guard) {
    uint32_t *word = guard;
    for (;;) {
        uint32_t state = __atomic_load_n(word, __ATOMIC_ACQUIRE);
        if (state == 1) return 0;
        if (!state && __atomic_compare_exchange_n(word, &state, 0x100u, 0,
                                                  __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
            return 1;
        if (state != 0x100u) continue;
        int rc = rmi_futex_wait(word, state, 0);
        if (rc && rc != EINTR && rc != EAGAIN) abort();
    }
}

static void guard_finish(void *guard, uint32_t state) {
    uint32_t *word = guard;
    __atomic_store_n(word, state, __ATOMIC_RELEASE);
    (void)rmi_futex_wake(word, INT_MAX);
}
void __cxa_guard_release(void *guard) { guard_finish(guard, 1); }
void __cxa_guard_abort(void *guard) { guard_finish(guard, 0); }

static _Thread_local struct fini_record *thread_fini;
int __cxa_thread_atexit(void (*fn)(void *), void *arg, void *dso) {
    if (!fn) return -1;
    struct fini_record *rec = malloc(sizeof(*rec));
    if (!rec) return -1;
    *rec = (struct fini_record){fn, arg, dso, thread_fini};
    thread_fini = rec;
    return 0;
}

int __cxa_thread_atexit_impl(void (*fn)(void *),void *arg,void *dso) { return __cxa_thread_atexit(fn,arg,dso); }

void rmi_cxx_thread_finalize(void) {
    while (thread_fini) {
        struct fini_record *rec = thread_fini;
        thread_fini = rec->next;
        rec->fn(rec->arg);
        free(rec);
    }
}

extern void rmi_gnu_pthread_profile_enable(void);
__attribute__((noreturn)) void rmi_std_start(int argc, char **argv) {
    if (setup_tls()) rmi_exit(127);
    rmi_gnu_pthread_profile_enable();
    environ = argv + argc + 1;
    for (void (**p)(void) = __init_array_start; p != __init_array_end; ++p) (*p)();
    int status = main(argc, argv);
    rmi_cxx_thread_finalize();
    __cxa_finalize(NULL);
    for (void (**p)(void) = __fini_array_end; p != __fini_array_start;) (*--p)();
    rmi_exit(status);
}

__attribute__((naked)) void _start(void) {
    __asm__ volatile ("xor %rbp,%rbp\nmov (%rsp),%rdi\nlea 8(%rsp),%rsi\nand $-16,%rsp\ncall rmi_std_start\n");
}
