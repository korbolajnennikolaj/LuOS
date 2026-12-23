/* SPDX-License-Identifier: MIT */
#ifndef LUOS_GPU_VK_DESCRIPTORS_H
#define LUOS_GPU_VK_DESCRIPTORS_H
#include "drivers/GPU/gpu_vk_session.h"
#include "../../../userspace/rmi/libc/include/rmi/vk_descriptor_wire.h"
#include "../../../userspace/rmi/libc/include/rmi/vk_mixed_wire.h"
int gpu_vk_mixed_pipeline_ref_locked(const struct gpu_vk_session_view *,int64_t,uint32_t,uint32_t,uint32_t,bool,uint64_t *);
int gpu_vk_mixed_set_ref_locked(const struct gpu_vk_session_view *,int64_t,uint32_t,int64_t,bool,uint64_t *);
void gpu_vk_mixed_pipeline_unref_locked(const struct gpu_vk_session_view *,int64_t);
void gpu_vk_mixed_set_unref_locked(const struct gpu_vk_session_view *,int64_t);
#include "../../../userspace/rmi/libc/include/rmi/vk_profile_pipeline_wire.h"
int gpu_vk_profile_pipeline_create(int owner,int64_t session,const struct rmi_vk_profile_pipeline *,int64_t *);
struct gpu_vk_draw_interface {
    uint64_t native;int64_t layout;uint32_t colors,color[4],depth;
    uint32_t stride[4],footprint[4],rate[4],push[2],samples;
    struct {int64_t image;uint32_t layout;} sample[32];
};
int gpu_vk_profile_pipeline_ref_locked(const struct gpu_vk_session_view *,int64_t,bool,uint64_t *,uint32_t *);
void gpu_vk_profile_pipeline_unref_locked(const struct gpu_vk_session_view *,int64_t);
int gpu_vk_profile_draw_interface_locked(const struct gpu_vk_session_view *,int64_t,int64_t,const int64_t *,struct gpu_vk_draw_interface *,bool *);
int gpu_vk_profile_pipeline_destroy(int owner,int64_t session,int64_t);
int gpu_vk_profile_module_create(int owner,int64_t session,const void *,uint32_t,int64_t *);
int gpu_vk_profile_module_destroy(int owner,int64_t session,int64_t);
int gpu_vk_mixed_dispatch(int owner,int64_t session,const struct rmi_vk_mixed_request *q,int64_t out[8],unsigned *count);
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
