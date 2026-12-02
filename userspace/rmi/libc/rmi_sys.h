// SPDX-License-Identifier: MIT
// Copyright (c) 2026 korbolajnennikolaj

// rmi_sys.h — the ring-3 side of the RMI doorbell.
//
// RMI does not use the Linux ABI (which LuOS keeps only for the GPU
// stack): it has one private syscall number, "LUOS" spelled in hex,
// whose single argument is a struct rmi_msg. This header is shared by
// the C servant library (userspace/rmi/libc) and can be included by
// any freestanding C/C++ program.

#ifndef LUOS_RMI_SYS_H
#define LUOS_RMI_SYS_H

#include "rmi_proto.h"

#ifdef __cplusplus
extern "C" {
#endif

#define RMI_DOORBELL_NR_LONG 0x4C554F53L /* "LUOS" */
#define RMI_EXIT_NR 60                   /* Linux-style exit(2) */

/* Minimal syscall wrapper: nr in rax, up to three arguments. */
static inline long rmi_syscall3(long nr, long a1, long a2, long a3) {
    long ret;
    __asm__ volatile("syscall"
                     : "=a"(ret)
                     : "a"(nr), "D"(a1), "S"(a2), "d"(a3)
                     : "rcx", "r11", "memory");
    return ret;
}

/* Runs one doorbell exchange; returns m->status (RMI_OK or a negative
 * RMI_ERR_*). The kernel fills m->aux[], m->buf_len and m->status and
 * copies the payload back into (void *)m->buf. */
static inline int rmi_doorbell(struct rmi_msg *m) {
    m->ver = RMI_MSG_VERSION;
    return (int)rmi_syscall3(RMI_DOORBELL_NR_LONG, (long)m, 0, 0);
}

static inline void rmi_exit(int code) {
    for (;;) rmi_syscall3(RMI_EXIT_NR, code, 0, 0);
}

/* Current task / process helpers built on the same ABI as the kernel
 * side: a servant that only serves does not need them. */
static inline void rmi_yield(void) {
    rmi_syscall3(24 /* sched_yield */, 0, 0, 0);
}

#ifdef __cplusplus
}
#endif

#endif
