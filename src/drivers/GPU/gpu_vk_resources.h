/* SPDX-License-Identifier: MIT */
#ifndef LUOS_GPU_VK_RESOURCES_H
#define LUOS_GPU_VK_RESOURCES_H
#include <stdint.h>
#include <stdbool.h>
#include "drivers/GPU/gpu_vk_session.h"
#define GPU_VK_RESOURCE_MAX (64ULL*1024*1024)
#define GPU_VK_RESOURCE_CHUNK (4u*1024u)
struct gpu_vk_resource_requirements {uint64_t size,alignment;uint32_t memory_type_bits,prefers_dedicated,requires_dedicated;};
struct gpu_vk_sampler_spec {uint32_t mag,min,mip,u,v,w,compare,op,border,min_lod,max_lod;};
int gpu_vk_resource_sampler_create(int,int64_t,const struct gpu_vk_sampler_spec *,int64_t *);
int gpu_vk_resource_sampler_destroy(int,int64_t,int64_t);
struct gpu_vk_image_spec {uint32_t format,w,h,levels,layers,usage;};
struct gpu_vk_image_view_spec {uint32_t type,format,aspect,level,levels,layer,layers;};
struct gpu_vk_image_state {struct gpu_vk_image_spec spec;uint64_t native;uint32_t layout,aspect,bytes;int64_t acquisition;};
int gpu_vk_resources_resolve_view_locked(const struct gpu_vk_session_view *,int64_t,uint64_t *,uint32_t *,uint32_t *,uint32_t *,uint32_t *);
int gpu_vk_resource_view_ref_locked(const struct gpu_vk_session_view *,int64_t,int64_t *);
void gpu_vk_resource_view_unref_locked(const struct gpu_vk_session_view *,int64_t);
int gpu_vk_resource_image_info_locked(const struct gpu_vk_session_view *,int64_t,struct gpu_vk_image_state *,bool);
void gpu_vk_resource_image_unref_locked(const struct gpu_vk_session_view *,int64_t);
void gpu_vk_resource_image_commit_locked(const struct gpu_vk_session_view *,int64_t,uint32_t);
int gpu_vk_resource_format_query(int,int64_t,uint32_t,uint32_t,bool,int64_t out[7]);
int gpu_vk_resource_sample_ref_locked(const struct gpu_vk_session_view *,int64_t,int64_t,uint32_t,uint64_t *,uint64_t *);
int gpu_vk_resource_sample_shape_locked(const struct gpu_vk_session_view *,int64_t,int64_t,uint32_t,int64_t *,uint32_t *,uint32_t *);
void gpu_vk_resource_sample_unref_locked(const struct gpu_vk_session_view *,int64_t,int64_t);
int gpu_vk_resource_descriptor_buffer_ref_locked(const struct gpu_vk_session_view *,int64_t,uint32_t,uint64_t,uint64_t,uint64_t,uint64_t *,uint64_t *);
int gpu_vk_resource_create_image(int,int64_t,const struct gpu_vk_image_spec *,int64_t *);
int gpu_vk_resource_image_requirements(int,int64_t,int64_t,struct gpu_vk_resource_requirements *);
int gpu_vk_resource_bind_image(int,int64_t,int64_t,int64_t,uint64_t);
int gpu_vk_resource_destroy_image(int,int64_t,int64_t);
int gpu_vk_resource_view_create(int,int64_t,int64_t,const struct gpu_vk_image_view_spec *,int64_t *);
int gpu_vk_resource_view_destroy(int,int64_t,int64_t);
int gpu_vk_resource_create_buffer(int owner,int64_t session,uint64_t size,uint32_t usage,int64_t *token);
int gpu_vk_resource_destroy_buffer(int owner,int64_t session,int64_t token);
int gpu_vk_resource_requirements(int owner,int64_t session,int64_t token,struct gpu_vk_resource_requirements *out);
int gpu_vk_resource_allocate_dedicated(int owner,int64_t session,uint64_t size,uint32_t type,int64_t object,bool image,int64_t *token);
int gpu_vk_resource_allocate(int owner,int64_t session,uint64_t size,uint32_t type,int64_t *token);
int gpu_vk_resource_mapped_range(int owner,int64_t session,int64_t memory,uint64_t offset,uint64_t size,bool invalidate);
int gpu_vk_resource_allocate_shared(int owner,int64_t session,uint64_t size,uint32_t type,int64_t *token);
int gpu_vk_resource_map_shared(int owner,int64_t session,int64_t token,uint64_t offset,uint64_t size,uint64_t *address);
int gpu_vk_resource_unmap_shared(int owner,int64_t session,int64_t token);
int gpu_vk_resource_free(int owner,int64_t session,int64_t token);
int gpu_vk_resource_bind(int owner,int64_t session,int64_t buffer,int64_t memory,uint64_t offset);
int gpu_vk_resource_write(int owner,int64_t session,int64_t memory,uint64_t offset,const void *data,uint32_t len);
int gpu_vk_resource_read(int owner,int64_t session,int64_t memory,uint64_t offset,void *data,uint32_t len);
/* Trusted command recorder only, under entered session guard. Each ref
 * must be paired with an unref after reset/free, before resource cleanup.
 * A size of UINT64_MAX denotes the remainder of the buffer. */
int gpu_vk_resource_buffer_ref_locked(const struct gpu_vk_session_view *v,int64_t token,uint32_t required_usage,uint64_t offset,uint64_t size,uint64_t *native);
int gpu_vk_resource_index_read_locked(const struct gpu_vk_session_view *,int64_t,uint32_t,uint64_t,void *,uint32_t,bool *);
void gpu_vk_resource_buffer_unref_locked(const struct gpu_vk_session_view *v,int64_t token);
bool gpu_vk_resources_drop(int owner,int64_t session,bool host_alive);
#endif
