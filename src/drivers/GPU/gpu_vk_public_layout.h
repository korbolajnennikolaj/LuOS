/* SPDX-License-Identifier: MIT */
#ifndef LUOS_GPU_VK_PUBLIC_LAYOUT_H
#define LUOS_GPU_VK_PUBLIC_LAYOUT_H
#include <stdint.h>
int gpu_vk_public_layout_create(int owner,int64_t session,int64_t descriptor_layout,int64_t *layout);
int gpu_vk_public_layout_destroy(int owner,int64_t session,int64_t layout);
int gpu_vk_public_renderpass(int owner,int64_t session,int64_t *pass,uint32_t *width,uint32_t *height);
int gpu_vk_public_pipeline_create(int owner,int64_t session,int64_t pass,int64_t layout,
    int64_t vs,int64_t fs,const void *state,uint32_t len,int64_t *pipeline);
#endif
