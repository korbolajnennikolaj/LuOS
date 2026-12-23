/* SPDX-License-Identifier: MIT */
#ifndef LUOS_GPU_VK_TRANSFER_H
#define LUOS_GPU_VK_TRANSFER_H
#include <stdint.h>
#include <stdbool.h>
/* Called under the entered session guard, before buffer/memory cleanup. */
bool gpu_vk_transfer_drop(int owner,int64_t session,bool host_alive);
struct gpu_vk_session_view;
int gpu_vk_transfer_render_layout_locked(const struct gpu_vk_session_view *,int64_t,int64_t,uint32_t *);
int gpu_vk_transfer_render_begin_locked(const struct gpu_vk_session_view *,int64_t,const int64_t *,unsigned,uint64_t *);
int gpu_vk_transfer_render_end_locked(const struct gpu_vk_session_view *,int64_t,uint64_t *);
int gpu_vk_transfer_wsi_signal_locked(const struct gpu_vk_session_view *,uint64_t semaphore,uint64_t fence);
int gpu_vk_transfer_wsi_wait_locked(const struct gpu_vk_session_view *,const uint64_t *semaphores,unsigned count);
#endif
