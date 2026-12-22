/* SPDX-License-Identifier: MIT */
#ifndef LUOS_VK_PIPELINE_STATE_WIRE_H
#define LUOS_VK_PIPELINE_STATE_WIRE_H
#include <stdint.h>
/* V1 wire description; all scalar enum/flag values match Vulkan core.
 * The layout, render pass, vertex input, samples, viewport and scissor
 * are owned by the managed surface. No pointer or handle is embedded. */
#define RMI_VK_PIPELINE_STATE_VERSION 1u
#define RMI_VK_PIPELINE_STATE_BYTES 64u
#define RMI_VK_PIPELINE_MAX_VARIANTS 8u
typedef struct rmi_vk_pipeline_state {
    uint32_t version,topology,depth_test,depth_write,compare_op,cull_mode,front_face;
    uint32_t blend_enable,src_color,dst_color,color_op,src_alpha,dst_alpha,alpha_op,write_mask,reserved;
} rmi_vk_pipeline_state_t;
#endif
