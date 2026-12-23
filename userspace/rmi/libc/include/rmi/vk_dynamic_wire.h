// SPDX-License-Identifier: MIT
#ifndef RMI_VK_DYNAMIC_WIRE_H
#define RMI_VK_DYNAMIC_WIRE_H
#include <stdint.h>
#define RMI_VK_DYNAMIC_VERSION 1u
#define RMI_VK_DYNAMIC_COLORS 8u
struct rmi_vk_dynamic_attachment {
    uint64_t view;
    uint32_t layout,load_op,store_op,reserved;
    uint32_t clear[4];
};
struct rmi_vk_dynamic_render {
    uint32_t version,x,y,width,height,layers,color_count,depth_present,stencil_present,reserved;
    struct rmi_vk_dynamic_attachment color[RMI_VK_DYNAMIC_COLORS],depth,stencil;
};
#endif
