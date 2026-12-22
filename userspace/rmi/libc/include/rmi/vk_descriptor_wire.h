/* SPDX-License-Identifier: MIT */
#ifndef LUOS_VK_DESCRIPTOR_WIRE_H
#define LUOS_VK_DESCRIPTOR_WIRE_H
#include <stdint.h>
#define RMI_VK_DESC_MAX_BINDINGS 4u
#define RMI_VK_DESC_MAX_SETS 8u
#define RMI_VK_DESC_MAX_WRITES 16u
#define RMI_VK_DESC_RANGE 16u
/* All data are scalars and managed opaque owner tokens, never host addresses.
 * A uniform buffer write describes one vec4 at an aligned buffer offset. */
struct rmi_vk_descriptor_write {
    int64_t set,buffer;
    uint64_t offset;
    uint32_t binding,reserved;
};
#endif
