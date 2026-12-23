/* SPDX-License-Identifier: MIT */
#ifndef RMI_VK_MIXED_WIRE_H
#define RMI_VK_MIXED_WIRE_H
#include <stdint.h>
/* All object references are numeric owner/session tokens. The wire never
 * contains pointers or native driver handles. Fixed bounds apply per call. */
#define RMI_VK_MIXED_ITEMS 16u
#define RMI_VK_MIXED_SETS 8u
#define RMI_VK_MIXED_SLOTS 64u
enum rmi_vk_mixed_op {
    RVM_LAYOUT = 1,
    RVM_DROP_LAYOUT,
    RVM_POOL,
    RVM_DROP_POOL,
    RVM_RESET_POOL,
    RVM_ALLOC,
    RVM_FREE,
    RVM_WRITE,
    RVM_PIPE_LAYOUT,
    RVM_DROP_PIPE_LAYOUT
};
struct rmi_vk_mixed_item {
    uint32_t binding, type, count, stages; /* layout/pool entries */
    uint32_t element, image_layout;        /* descriptor writes or push-constant offset/size */
    uint64_t set, resource, sampler, offset, range;
};
struct rmi_vk_mixed_request {
    uint32_t version, op, count, flags;
    uint32_t capacity, ranges, reserved[2];
    uint64_t object;
    struct rmi_vk_mixed_item item[RMI_VK_MIXED_ITEMS];
};
#endif
