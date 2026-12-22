/* SPDX-License-Identifier: MIT */
#ifndef LUOS_GPU_VK_BUFFERS_H
#define LUOS_GPU_VK_BUFFERS_H
#include <stdint.h>
#include <stdbool.h>

#define GPU_VK_BUFFER_MAX_BYTES (64ULL*1024*1024)
/* Create a new dedicated host-visible external buffer in the entered owner's
 * managed Vulkan device. Return only non-reused object and DMA-view tokens;
 * neither a host descriptor nor a host Vulkan handle crosses RMI. */
int gpu_vk_buffer_acquire(int owner,int64_t session,uint64_t size,uint32_t usage,int64_t *buffer,int64_t *view);
int gpu_vk_buffer_release(int owner,int64_t session,int64_t buffer);
/* Full-frame BGRA8888 copy to current acquired swapchain image. Source
 * row_bytes may include padding, offset is bytes. Synchronous fence success
 * leaves image ready for the normal owner surface_present call. */
int gpu_vk_buffer_upload_image(int owner,int64_t session,int64_t buffer,int64_t image,
                               uint64_t offset,uint32_t width,uint32_t height,uint32_t row_bytes);
/* Invoked with the session lock held before device teardown. False means
 * uncertain GPU/CPU cleanup: caller must retire the pinned host. */
bool gpu_vk_buffers_drop(int owner,int64_t session,bool host_alive);
#endif
