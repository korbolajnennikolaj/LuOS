/* SPDX-License-Identifier: MIT */
#ifndef LUOS_GPU_VK_SESSION_H
#define LUOS_GPU_VK_SESSION_H
#include <stdint.h>
#include <stdbool.h>

/* Kernel-only trusted view, valid exclusively between enter/leave. No host
 * Vulkan values are returned by the public RMI functions. */
struct gpu_vk_session_view {
    int client, owner;
    int64_t session;
    uint32_t epoch, family;
    uint64_t physical, device, queue;
};
int gpu_vk_session_enter(int owner,int64_t session,struct gpu_vk_session_view *out);
void gpu_vk_session_leave(void);
void gpu_vk_session_poison(void); /* entered trusted session; leave will revoke */
/* Trusted mapped-buffer producer under the same entered guard. Resolves only
 * the current acquired scanout image, before any command buffer recording.
 * On successful GPU copy, transition to GENERAL, release ownership to
 * FOREIGN and wait a native fence before complete_locked. On uncertainty,
 * poison the session instead. Nothing in this view is exported to RMI. */
struct gpu_vk_upload_target {
    uint64_t image;
    uint32_t width,height,old_layout,old_family,queue_family;
};
int gpu_vk_upload_target_locked(int owner,int64_t session,int64_t image_token,struct gpu_vk_upload_target *out);
int gpu_vk_upload_target_complete_locked(int64_t image_token);

void gpu_vk_scanout_drop(int owner); /* 0 = all; process exit/stack reset */

int gpu_vk_surface_open(int owner,int dev,int mon,int64_t *session,int *w,int *h);
int gpu_vk_surface_acquire(int owner,int64_t session,int64_t *image,int *index);
int gpu_vk_image_create(int owner,int64_t session,int64_t *image);
int gpu_vk_cmd_begin(int owner,int64_t session,int64_t *cmd);
int gpu_vk_cmd_clear(int owner,int64_t session,int64_t cmd,int64_t image,uint32_t rgba);
int gpu_vk_cmd_copy(int owner,int64_t session,int64_t cmd,int64_t src,int64_t dst);
/* Known bounded graphics pipeline: vertex position+RGB, push matrix, depth.
 * Arbitrary SPIR-V is NOT admitted by this API. */
#define GPU_VK_SURFACE_MAX_VERTICES 512u
int gpu_vk_pipeline_create(int owner,int64_t session,int program,int64_t *pipeline);
/* Typed straight-line VFR1 fragment expression, never raw SPIR-V. */
int gpu_vk_pipeline_create_ir(int owner,int64_t session,const void *ir,uint32_t len,int64_t *pipeline);
int gpu_vk_cmd_upload_vertices(int owner,int64_t session,int64_t cmd,const void *data,uint32_t len);
int gpu_vk_cmd_render_begin(int owner,int64_t session,int64_t cmd,int64_t pipeline,uint32_t clear_rgba);
int gpu_vk_cmd_draw(int owner,int64_t session,int64_t cmd,int64_t pipeline,uint32_t first,uint32_t count,const void *matrix,uint32_t len);
int gpu_vk_cmd_render_end(int owner,int64_t session,int64_t cmd);
int gpu_vk_cmd_end(int owner,int64_t session,int64_t cmd);
int gpu_vk_queue_submit(int owner,int64_t session,int64_t cmd);
int gpu_vk_surface_present(int owner,int64_t session,int64_t image,int64_t *serial);
int gpu_vk_surface_wait(int owner,int64_t session,int64_t serial);
int gpu_vk_surface_close(int owner,int64_t session);
#endif
