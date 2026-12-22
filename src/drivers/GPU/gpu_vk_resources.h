/* SPDX-License-Identifier: MIT */
#ifndef LUOS_GPU_VK_RESOURCES_H
#define LUOS_GPU_VK_RESOURCES_H
#include <stdint.h>
#include <stdbool.h>
#include "drivers/GPU/gpu_vk_session.h"
#define GPU_VK_RESOURCE_MAX (64ULL*1024*1024)
#define GPU_VK_RESOURCE_CHUNK (4u*1024u)
struct gpu_vk_resource_requirements {uint64_t size,alignment;uint32_t memory_type_bits;};
int gpu_vk_resource_create_buffer(int owner,int64_t session,uint64_t size,uint32_t usage,int64_t *token);
int gpu_vk_resource_destroy_buffer(int owner,int64_t session,int64_t token);
int gpu_vk_resource_requirements(int owner,int64_t session,int64_t token,struct gpu_vk_resource_requirements *out);
int gpu_vk_resource_allocate(int owner,int64_t session,uint64_t size,uint32_t type,int64_t *token);
int gpu_vk_resource_free(int owner,int64_t session,int64_t token);
int gpu_vk_resource_bind(int owner,int64_t session,int64_t buffer,int64_t memory,uint64_t offset);
int gpu_vk_resource_write(int owner,int64_t session,int64_t memory,uint64_t offset,const void *data,uint32_t len);
int gpu_vk_resource_read(int owner,int64_t session,int64_t memory,uint64_t offset,void *data,uint32_t len);
/* Trusted command recorder only, under entered session guard. Each ref
 * must be paired with an unref after reset/free, before resource cleanup.
 * A size of UINT64_MAX denotes the remainder of the buffer. */
int gpu_vk_resource_buffer_ref_locked(const struct gpu_vk_session_view *v,int64_t token,uint32_t required_usage,uint64_t offset,uint64_t size,uint64_t *native);
void gpu_vk_resource_buffer_unref_locked(const struct gpu_vk_session_view *v,int64_t token);
bool gpu_vk_resources_drop(int owner,int64_t session,bool host_alive);
#endif
