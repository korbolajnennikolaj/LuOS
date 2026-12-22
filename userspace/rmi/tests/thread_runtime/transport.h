// SPDX-License-Identifier: MIT
#ifndef LUOS_RMI_SYS_H
#define LUOS_RMI_SYS_H
#include "rmi_proto.h"
static inline void rmi_msg_init(struct rmi_msg *m, uint32_t op) {
    *m = (struct rmi_msg){ .ver = RMI_MSG_VERSION, .op = op };
}
#define RMI_DOORBELL_NR_LONG 0x4C554F53L
long rmi_syscall3(long, long, long, long);
int rmi_doorbell(struct rmi_msg *);
void rmi_yield(void);
void *rmi_vm_map(uint64_t len);
int rmi_vm_unmap(void *p, uint64_t len);
void rmi_exit(int code) __attribute__((noreturn));
#endif
