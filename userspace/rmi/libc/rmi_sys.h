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

static inline long rmi_syscall3(long nr, long a1, long a2, long a3) {
    long ret;
    __asm__ volatile("syscall"
                     : "=a"(ret)
                     : "a"(nr), "D"(a1), "S"(a2), "d"(a3)
                     : "rcx", "r11", "memory");
    return ret;
}

static inline int rmi_doorbell(struct rmi_msg *m) {
    m->ver = RMI_MSG_VERSION;
    return (int)rmi_syscall3(RMI_DOORBELL_NR_LONG, (long)m, 0, 0);
}

static inline void rmi_msg_init(struct rmi_msg *m, uint32_t op) {
    m->op = op;
    m->ver = RMI_MSG_VERSION;
    m->space = 0;
    m->buf = 0;
    m->buf_len = 0;
    m->buf_cap = 0;
    m->status = 0;
    m->timeout_ms = 0;
    for (int i = 0; i < RMI_PROTO_NAME_MAX; i++) m->name[i] = 0;
    for (int i = 0; i < RMI_PROTO_PATH_MAX; i++) m->path[i] = 0;
    for (int i = 0; i < 4; i++) m->aux[i] = 0;
}

static inline void __attribute__((noreturn)) rmi_exit(int code) {
    struct rmi_msg m;
    rmi_msg_init(&m, RMI_OP_EXIT);
    m.aux[0] = (uint64_t)code;
    for (;;) rmi_doorbell(&m);
}

static inline void rmi_yield(void) {
    struct rmi_msg m;
    rmi_msg_init(&m, RMI_OP_YIELD);
    rmi_doorbell(&m);
}

static inline void rmi_sleep_ms(uint32_t ms) {
    struct rmi_msg m;
    rmi_msg_init(&m, RMI_OP_SLEEP);
    m.aux[0] = ms;
    rmi_doorbell(&m);
}

static inline void *rmi_vm_map(uint64_t len) {
    struct rmi_msg m;
    rmi_msg_init(&m, RMI_OP_VM_MAP);
    m.aux[0] = len;
    if (rmi_doorbell(&m) != RMI_OK) return (void *)0;
    return (void *)(uintptr_t)m.aux[0];
}

static inline int rmi_vm_unmap(void *addr, uint64_t len) {
    struct rmi_msg m;
    rmi_msg_init(&m, RMI_OP_VM_UNMAP);
    m.aux[0] = (uint64_t)(uintptr_t)addr;
    m.aux[1] = len;
    return rmi_doorbell(&m);
}

#ifdef __cplusplus
}
#endif

#endif
