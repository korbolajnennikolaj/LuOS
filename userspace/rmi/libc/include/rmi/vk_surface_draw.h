/* SPDX-License-Identifier: MIT */
#ifndef LUOS_RMI_VK_SURFACE_DRAW_H
#define LUOS_RMI_VK_SURFACE_DRAW_H
#include "rmi.h"
#include <stdint.h>

/* Managed surface draw bindings; these do not declare a Vulkan ABI.
 * Index type values match VkIndexType; data is copied into the current
 * recording. Every draw retains the session's admitted pipeline layout. */
#define RMI_VK_INDEX_UINT16 0u
#define RMI_VK_INDEX_UINT32 1u
#define RMI_VK_MAX_INDICES 3072u
#define RMI_VK_MAX_INSTANCES 1024u
static inline rmi_value_t rmi_vk_draw_int(int64_t v) {
    rmi_value_t a={0};a.type=RMI_INT;a.u.i=v;return a;
}
static inline rmi_value_t rmi_vk_draw_bytes(const void *p,uint32_t len) {
    rmi_value_t a={0};a.type=RMI_BYTES;a.u.b.data=(uint8_t*)p;a.u.b.len=len;return a;
}
static inline int rmi_vk_draw_call(rmi_space_t gpu,const char *name,rmi_value_t *a,int count) {
    if(!gpu)return RMI_ERR_INVAL;
    rmi_value_t r={0};int n=0,rc=rmi_call(gpu,name,a,count,&r,1,&n);
    return rc?rc:n==1&&r.type==RMI_INT&&r.u.i==0?RMI_OK:RMI_ERR_PROTO;
}
/* Texture shader samples interpolated vertex R,G as UV. Input image is
 * tightly packed RGBA8 UNORM, size 1..64 in each dimension. */
static inline int rmi_vk_pipeline_texture(rmi_space_t gpu,int64_t session,uint32_t width,uint32_t height,int64_t *pipeline) {
    if(!gpu||session<=0||!pipeline||!width||!height||width>64||height>64)return RMI_ERR_INVAL;
    rmi_value_t a[]={rmi_vk_draw_int(session),rmi_vk_draw_int(width),rmi_vk_draw_int(height)},r={0};
    int n=0,rc=rmi_call(gpu,"vk_surface_pipeline_create_texture",a,3,&r,1,&n);
    if(rc)return rc;
    if(n!=1||r.type!=RMI_INT||r.u.i<=0)return RMI_ERR_PROTO;
    *pipeline=r.u.i;return RMI_OK;
}
static inline int rmi_vk_upload_texture(rmi_space_t gpu,int64_t session,int64_t cmd,const void *rgba,uint32_t width,uint32_t height) {
    if(!rgba||!width||!height||width>64||height>64)return RMI_ERR_INVAL;
    rmi_value_t a[]={rmi_vk_draw_int(session),rmi_vk_draw_int(cmd),rmi_vk_draw_bytes(rgba,width*height*4)};
    return rmi_vk_draw_call(gpu,"vk_surface_cmd_upload_texture",a,3);
}
static inline int rmi_vk_upload_indices(rmi_space_t gpu,int64_t session,int64_t cmd,uint32_t type,const void *indices,uint32_t count) {
    if(type>RMI_VK_INDEX_UINT32||!indices||!count||count>RMI_VK_MAX_INDICES)return RMI_ERR_INVAL;
    rmi_value_t a[]={rmi_vk_draw_int(session),rmi_vk_draw_int(cmd),rmi_vk_draw_int(type),rmi_vk_draw_bytes(indices,count*(type==RMI_VK_INDEX_UINT16?2:4))};
    return rmi_vk_draw_call(gpu,"vk_surface_cmd_upload_indices",a,4);
}
static inline int rmi_vk_draw_indexed(rmi_space_t gpu,int64_t session,int64_t cmd,int64_t pipeline,uint32_t index_count,uint32_t instance_count,uint32_t first_index,int32_t vertex_offset,uint32_t first_instance,const float matrix[16]) {
    if(!matrix)return RMI_ERR_INVAL;
    rmi_value_t a[]={rmi_vk_draw_int(session),rmi_vk_draw_int(cmd),rmi_vk_draw_int(pipeline),rmi_vk_draw_int(first_index),rmi_vk_draw_int(index_count),rmi_vk_draw_int(vertex_offset),rmi_vk_draw_int(instance_count),rmi_vk_draw_int(first_instance),rmi_vk_draw_bytes(matrix,64)};
    return rmi_vk_draw_call(gpu,"vk_surface_cmd_draw_indexed",a,9);
}
static inline int rmi_vk_draw_instanced(rmi_space_t gpu,int64_t session,int64_t cmd,int64_t pipeline,uint32_t vertex_count,uint32_t instance_count,uint32_t first_vertex,uint32_t first_instance,const float matrix[16]) {
    if(!matrix)return RMI_ERR_INVAL;
    rmi_value_t a[]={rmi_vk_draw_int(session),rmi_vk_draw_int(cmd),rmi_vk_draw_int(pipeline),rmi_vk_draw_int(first_vertex),rmi_vk_draw_int(vertex_count),rmi_vk_draw_int(instance_count),rmi_vk_draw_int(first_instance),rmi_vk_draw_bytes(matrix,64)};
    return rmi_vk_draw_call(gpu,"vk_surface_cmd_draw_instanced",a,8);
}
#endif
