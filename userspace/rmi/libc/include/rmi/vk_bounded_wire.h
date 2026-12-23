/* SPDX-License-Identifier: MIT */
#ifndef RMI_VK_BOUNDED_WIRE_H
#define RMI_VK_BOUNDED_WIRE_H
#include <stdint.h>
#define LUOS_BOUNDED_IO 16u
#define LUOS_BOUNDED_RES 16u
#define LUOS_SHADER_ROBUST_IMAGE 1u
#define LUOS_SHADER_READONLY_BUFFER 2u
#define LUOS_SHADER_PROVEN_LOOPS 4u
#define LUOS_BOUNDED_BLOCKS 384u
/* Fits one 52 KiB Mesa payload, with space for small result metadata.
 * CFG, expanded instructions, ID and local memory quotas are independent. */
#define LUOS_BOUNDED_WORDS 12288u
/* Robust-access instrumentation can expand a valid input without increasing
 * the client payload ceiling. Only canonical bytes reach the native driver. */
#define LUOS_BOUNDED_CANON_WORDS 12800u
/* Metadata generated from the validated canonical binary, never supplied by
 * an application. IO: scalar (1 float, 2 signed, 3 unsigned), component count
 * in bits 4..7, flat interpolation in bit 8. */
struct luos_shader_resource {uint32_t set,binding,type,shape,min_size;};
struct luos_shader_info {
    uint32_t version,stage,input[LUOS_BOUNDED_IO],output[LUOS_BOUNDED_IO];
    uint32_t resources,push_bytes,words,blocks;
    struct luos_shader_resource resource[LUOS_BOUNDED_RES];
};
struct luos_shader_result {uint64_t module;struct luos_shader_info info;};
#endif
