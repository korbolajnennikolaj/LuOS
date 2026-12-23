// SPDX-License-Identifier: MIT
// Copyright (c) 2026 korbolajnennikolaj

#ifndef LUOS_RMI_THREAD_STATE_H
#define LUOS_RMI_THREAD_STATE_H

#include "rmi_sys.h"
#include "include/time.h"

#define RMI_ARENA_SIZE (64u * 1024u)

struct rmi_once_call;

/* The native C thread trampoline installs a private zero-initialized
 * allocation as its FS base. A zero FS base denotes the initial thread.
 * A fixed-address GNU C++ executable can also place its PT_TLS image
 * immediately before FS, following the x86-64 variant-II layout. */
struct rmi_thread_state {
    /* The compiler may obtain a thread-local object's address from FS:0. */
    void *self;
    unsigned char tcb_reserved[56];
    unsigned int is_initial;
    unsigned char arena[RMI_ARENA_SIZE] __attribute__((aligned(16)));
    unsigned int arena_pos;
    int rmi_error;
    int c_error;
    uint8_t io_buf[RMI_MSG_BUF_MAX] __attribute__((aligned(16)));
    uint32_t io_len;
    uint64_t io_aux[4];
    struct rmi_msg io_msg;
    char *strtok_next;
    struct tm tm_buf;
    struct rmi_once_call *once_calls;
    struct rmi_gl_context *gl_current;
    uint32_t egl_error, egl_api;
    uintptr_t egl_context, egl_surface;
    unsigned char cxx_eh_globals[16] __attribute__((aligned(16)));
};

struct rmi_thread_state *rmi_thread_state_current(void);
int rmi_initial_thread_state(const struct rmi_thread_state *state);
void *rmi_cxx_eh_globals(void);

/* A short user-space lock used by runtime internals. Yield under
 * contention; the owner may be in a doorbell on another CPU. */
static inline void rmi_runtime_lock(unsigned int *word) {
    while (__atomic_exchange_n(word, 1, __ATOMIC_ACQUIRE)) {
        while (__atomic_load_n(word, __ATOMIC_RELAXED)) rmi_yield();
    }
}

static inline void rmi_runtime_unlock(unsigned int *word) {
    __atomic_store_n(word, 0, __ATOMIC_RELEASE);
}

#endif
