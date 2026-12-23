// SPDX-License-Identifier: MIT
#ifndef RMI_VK_DYNAMIC_H
#define RMI_VK_DYNAMIC_H
#include <rmi/vk_transfer_standard.h>
#include <rmi/vk_dynamic_wire.h>
#include <stddef.h>
#include <string.h>

#ifdef __cplusplus
static_assert(sizeof(VkRenderingAttachmentInfo)==72&&offsetof(VkRenderingAttachmentInfo,clearValue)==52,"VkRenderingAttachmentInfo LP64 layout");
static_assert(sizeof(VkRenderingInfo)==72,"VkRenderingInfo LP64 layout");
#else
_Static_assert(sizeof(VkRenderingAttachmentInfo)==72&&offsetof(VkRenderingAttachmentInfo,clearValue)==52,"VkRenderingAttachmentInfo LP64 layout");
_Static_assert(sizeof(VkRenderingInfo)==72,"VkRenderingInfo LP64 layout");
#endif

/* Bounded standard-signature command adapter. Actual native device feature,
 * command recording phase, layout and retained ordinary image views are
 * checked again in the protected kernel provider. No resolve/multiview or
 * pNext; WSI targets must belong to the current acquisition and
 * be fully initialized before presentation. */
static inline int rmi_vk_dynamic_pack(const VkRenderingAttachmentInfo *a,struct rmi_vk_dynamic_attachment *w){
    if(!a||!w||a->sType!=VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO)return RMI_ERR_INVAL;
    if(a->pNext||a->resolveMode!=VK_RESOLVE_MODE_NONE||a->resolveImageView)return RMI_ERR_NOIMPL;
    uintptr_t token=(uintptr_t)a->imageView;if(token>INT64_MAX)return RMI_ERR_INVAL;
    w->view=token;w->layout=a->imageLayout;w->load_op=a->loadOp;w->store_op=a->storeOp;w->reserved=0;
    memcpy(w->clear,&a->clearValue,sizeof(w->clear));return RMI_OK;
}
static inline int rmi_vk_dynamic_call(rmi_vk_transfer_command_t *c,const char *name,const struct rmi_vk_dynamic_render *w){
    if(!c||!c->state||!c->state->device)return RMI_ERR_INVAL;
    rmi_space_t space=rmi_import(RMI_NAMED,"gpu_vk_dynamic");if(!space)return RMI_ERR_NOENT;
    rmi_value_t a[]={rmi_vk_device_resource_int(c->state->device->session),rmi_vk_device_resource_int(c->token),rmi_vk_device_resource_bytes(w,w?sizeof(*w):0)},out={0};
    int n=0,r=rmi_call(space,name,a,w?3:2,&out,1,&n);
    if(!r&&(n!=1||out.type!=RMI_INT||out.u.i!=0))r=RMI_ERR_PROTO;return r;
}
static inline void rmi_vk_dynamic_status(rmi_vk_transfer_command_t *c,int r){if(c){c->status=r;if(c->state&&c->state->device)__atomic_store_n(&c->state->device->status,r,__ATOMIC_RELEASE);}}
static VKAPI_ATTR inline void VKAPI_CALL rmi_vk_dynamic_CmdBeginRendering(VkCommandBuffer commandBuffer,const VkRenderingInfo *i){
    rmi_vk_transfer_command_t *c=rmi_vk_transfer_cmd(commandBuffer);if(!c||c->status)return;
    if(!i||i->sType!=VK_STRUCTURE_TYPE_RENDERING_INFO||i->renderArea.offset.x<0||i->renderArea.offset.y<0||!i->renderArea.extent.width||!i->renderArea.extent.height||!i->layerCount){rmi_vk_dynamic_status(c,RMI_ERR_INVAL);return;}
    if(i->pNext||i->flags||i->viewMask||i->colorAttachmentCount>RMI_VK_DYNAMIC_COLORS||(i->colorAttachmentCount&&!i->pColorAttachments)){rmi_vk_dynamic_status(c,RMI_ERR_NOIMPL);return;}
    struct rmi_vk_dynamic_render w;memset(&w,0,sizeof(w));w.version=RMI_VK_DYNAMIC_VERSION;
    w.x=(uint32_t)i->renderArea.offset.x;w.y=(uint32_t)i->renderArea.offset.y;w.width=i->renderArea.extent.width;w.height=i->renderArea.extent.height;w.layers=i->layerCount;w.color_count=i->colorAttachmentCount;
    int r=RMI_OK;for(uint32_t k=0;k<w.color_count&&!r;k++)r=rmi_vk_dynamic_pack(i->pColorAttachments+k,&w.color[k]);
    if(!r&&i->pDepthAttachment){w.depth_present=1;r=rmi_vk_dynamic_pack(i->pDepthAttachment,&w.depth);}
    if(!r&&i->pStencilAttachment){w.stencil_present=1;r=rmi_vk_dynamic_pack(i->pStencilAttachment,&w.stencil);}
    if(!r)r=rmi_vk_dynamic_call(c,"begin",&w);rmi_vk_dynamic_status(c,r);
}
static VKAPI_ATTR inline void VKAPI_CALL rmi_vk_dynamic_CmdEndRendering(VkCommandBuffer commandBuffer){
    rmi_vk_transfer_command_t *c=rmi_vk_transfer_cmd(commandBuffer);if(!c||c->status)return;rmi_vk_dynamic_status(c,rmi_vk_dynamic_call(c,"end",NULL));
}
static inline PFN_vkVoidFunction rmi_vk_dynamic_get_proc(const char *name){
    if(!name)return NULL;
    if(!strcmp(name,"vkCmdBeginRendering")||!strcmp(name,"vkCmdBeginRenderingKHR")){PFN_vkCmdBeginRendering f=rmi_vk_dynamic_CmdBeginRendering;return (PFN_vkVoidFunction)f;}
    if(!strcmp(name,"vkCmdEndRendering")||!strcmp(name,"vkCmdEndRenderingKHR")){PFN_vkCmdEndRendering f=rmi_vk_dynamic_CmdEndRendering;return (PFN_vkVoidFunction)f;}
    return NULL;
}
#endif
