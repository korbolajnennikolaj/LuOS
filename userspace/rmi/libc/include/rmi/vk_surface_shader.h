/* SPDX-License-Identifier: MIT */
#ifndef LUOS_RMI_VK_SURFACE_SHADER_H
#define LUOS_RMI_VK_SURFACE_SHADER_H
#include "vk_surface_draw.h"
/* Supply standard Vulkan/SPIR-V 1.0 modules for a managed graphics
 * pipeline. Each byte count is VkShaderModuleCreateInfo.codeSize. */
static inline int rmi_vk_surface_create_shader_pipeline(rmi_space_t gpu,int64_t session,
    const void *vert,uint32_t vert_bytes,const void *frag,uint32_t frag_bytes,
    uint32_t tex_width,uint32_t tex_height,int64_t *pipeline) {
    if(!gpu || session<=0 || !pipeline || !vert || !frag || vert_bytes<20 || frag_bytes<20 ||
       ((vert_bytes|frag_bytes)&3) || vert_bytes>4096 || frag_bytes>4096 || (!tex_width!=!tex_height) ||
       tex_width>64 || tex_height>64) return RMI_ERR_INVAL;
    rmi_value_t a[]={rmi_vk_draw_int(session),rmi_vk_draw_bytes(vert,vert_bytes),rmi_vk_draw_bytes(frag,frag_bytes),
        rmi_vk_draw_int(tex_width),rmi_vk_draw_int(tex_height)},r={0};
    int n=0,status=rmi_call(gpu,"vk_surface_pipeline_create_spirv",a,5,&r,1,&n);
    if(status)return status;
    if(n!=1 || r.type!=RMI_INT || r.u.i<=0)return RMI_ERR_PROTO;
    *pipeline=r.u.i;return RMI_OK;
}
#endif
