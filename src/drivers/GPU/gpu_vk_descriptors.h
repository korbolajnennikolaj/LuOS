/* SPDX-License-Identifier: MIT */
#ifndef LUOS_GPU_VK_DESCRIPTORS_H
#define LUOS_GPU_VK_DESCRIPTORS_H
#include "drivers/GPU/gpu_vk_session.h"
#include "../../../userspace/rmi/libc/include/rmi/vk_descriptor_wire.h"
int gpu_vk_descriptor_layout_create(int owner,int64_t session,uint32_t vertex,uint32_t fragment,int64_t *token);
int gpu_vk_descriptor_layout_destroy(int owner,int64_t session,int64_t token);
int gpu_vk_descriptor_pool_create(int owner,int64_t session,uint32_t max_sets,uint32_t descriptors,uint32_t flags,int64_t *token);
int gpu_vk_descriptor_pool_destroy(int owner,int64_t session,int64_t token);
int gpu_vk_descriptor_sets_allocate(int owner,int64_t session,int64_t pool,const int64_t *layouts,uint32_t n,int64_t *tokens);
int gpu_vk_descriptor_sets_free(int owner,int64_t session,int64_t pool,const int64_t *tokens,uint32_t n);
int gpu_vk_descriptor_update(int owner,int64_t session,const struct rmi_vk_descriptor_write *writes,uint32_t n);
/* Trusted pipeline/recording interfaces, require entered session guard.
 * Every successful ref must be released before session resource cleanup.
 * Layout ref returns the native handle and precise binding/stage masks.
 * Set ref requires exact owner layout and every binding initialized. */
int gpu_vk_descriptor_layout_ref_locked(const struct gpu_vk_session_view *v,int64_t token,uint64_t *native,uint32_t *mask,uint32_t *vertex,uint32_t *fragment);
void gpu_vk_descriptor_layout_unref_locked(const struct gpu_vk_session_view *v,int64_t token);
int gpu_vk_descriptor_set_ref_locked(const struct gpu_vk_session_view *v,int64_t token,int64_t layout,uint64_t *native,uint32_t *bound_mask);
void gpu_vk_descriptor_set_unref_locked(const struct gpu_vk_session_view *v,int64_t token);
bool gpu_vk_descriptors_drop(int owner,int64_t session,bool host_alive);
#endif
