// SPDX-License-Identifier: MIT
#ifndef LUOS_RMI_SHARED_H
#define LUOS_RMI_SHARED_H

#include "rmi_sys.h"

/* The creator and peers agree on a whole-page length out of band. Only
 * the creating global space's owner may create the private buffer.
 * Map grants cannot be recalled: ACL changes affect future admissions.
 * No global fd or address is transferred. Coordinate concurrent access. */
static inline long rmi_shared_request(rmi_space_t sp, const char *name, uint32_t size, unsigned mode) {
    struct rmi_msg msg;
    if (!name) return RMI_ERR_INVAL;
    rmi_msg_init(&msg, RMI_OP_SHARED_VIEW);
    unsigned i = 0;
    for (; i < sizeof(msg.name) && name[i]; i++) msg.name[i] = name[i];
    if (i == sizeof(msg.name)) return RMI_ERR_INVAL;
    msg.space = sp;
    msg.aux[0] = mode;
    msg.aux[1] = size;
    /* rmi_doorbell() is int-sized; a local VA must be returned as long. */
    return rmi_syscall3(RMI_DOORBELL_NR_LONG, (long)&msg, 0, 0);
}

static inline int rmi_shared_create(rmi_space_t sp, const char *name, uint32_t size) {
    return (int)rmi_shared_request(sp, name, size, RMI_SHARED_CREATE);
}

static inline int rmi_shared_map(rmi_space_t sp, const char *name, uint32_t size, unsigned access, void **out) {
    if (!out) return RMI_ERR_INVAL;
    *out = 0;
    if (access != RMI_SHARED_RO && access != RMI_SHARED_RW) return RMI_ERR_INVAL;
    long address = rmi_shared_request(sp, name, size, access);
    if (address <= 0) return address < 0 ? (int)address : RMI_ERR_PROTO;
    *out = (void *)(uintptr_t)address;
    return RMI_OK;
}

static inline int rmi_shared_unmap(void *address, uint32_t size) {
    return rmi_vm_unmap(address, size);
}

#endif
