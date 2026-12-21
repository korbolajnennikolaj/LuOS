/* Compile-time substitute only in the host test. */
#ifndef LUOS_RMI_SYS_H
#define LUOS_RMI_SYS_H
#include "rmi_proto.h"
static inline void rmi_msg_init(struct rmi_msg *m, uint32_t op) {
    *m = (struct rmi_msg){ .ver = RMI_MSG_VERSION, .op = op };
}
int rmi_doorbell(struct rmi_msg *);
#define RMI_DOORBELL_NR_LONG 0x4C554F53L
long rmi_syscall3(long, long, long, long);
int rmi_vm_unmap(void *, uint64_t);
void rmi_sleep_ms(uint32_t);
#endif
