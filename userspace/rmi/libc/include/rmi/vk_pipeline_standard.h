/* SPDX-License-Identifier: MIT */
#ifndef LUOS_VK_PIPELINE_STANDARD_H
#define LUOS_VK_PIPELINE_STANDARD_H
#include <rmi/vk_device_resources.h>
#include <rmi/vk_surface_draw.h>
#include <rmi/vk_pipeline_state_wire.h>

/* Managed creation accepts the standard Vulkan fixed-state descriptions.
 * The private render pass, descriptor layout, vertex input, single sample,
 * viewport and scissor remain session-owned. Unsupported fields are
 * rejected, not silently stripped from a VkGraphicsPipelineCreateInfo. */
static inline int rmi_vk_pipeline_state_from_vk(rmi_vk_pipeline_state_t *out,
    const VkPipelineInputAssemblyStateCreateInfo *ia,const VkPipelineRasterizationStateCreateInfo *rs,
    const VkPipelineDepthStencilStateCreateInfo *ds,const VkPipelineColorBlendStateCreateInfo *cb) {
    if(!out||!ia||!rs||!ds||!cb||cb->attachmentCount!=1||!cb->pAttachments||
        ia->sType!=VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO||
        rs->sType!=VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO||
        ds->sType!=VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO||
        cb->sType!=VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO)return RMI_ERR_INVAL;
    if(ia->pNext||rs->pNext||ds->pNext||cb->pNext||ia->flags||rs->flags||ds->flags||cb->flags||
        ia->primitiveRestartEnable||rs->depthClampEnable||rs->rasterizerDiscardEnable||
        rs->polygonMode!=VK_POLYGON_MODE_FILL||rs->depthBiasEnable||rs->lineWidth!=1.0f||
        ds->depthBoundsTestEnable||ds->stencilTestEnable||cb->logicOpEnable)return RMI_ERR_NOIMPL;
    const VkPipelineColorBlendAttachmentState *a=cb->pAttachments;
    *out=(rmi_vk_pipeline_state_t){RMI_VK_PIPELINE_STATE_VERSION,(uint32_t)ia->topology,
        ds->depthTestEnable,ds->depthWriteEnable,(uint32_t)ds->depthCompareOp,rs->cullMode,(uint32_t)rs->frontFace,
        a->blendEnable,(uint32_t)a->srcColorBlendFactor,(uint32_t)a->dstColorBlendFactor,(uint32_t)a->colorBlendOp,
        (uint32_t)a->srcAlphaBlendFactor,(uint32_t)a->dstAlphaBlendFactor,(uint32_t)a->alphaBlendOp,a->colorWriteMask,0};
    return RMI_OK;
}
static inline VkResult rmi_vk_create_managed_graphics_pipeline(VkDevice device,VkShaderModule vertex,VkShaderModule fragment,
    VkExtent2D texture,const VkPipelineInputAssemblyStateCreateInfo *ia,const VkPipelineRasterizationStateCreateInfo *rs,
    const VkPipelineDepthStencilStateCreateInfo *ds,const VkPipelineColorBlendStateCreateInfo *cb,VkPipeline *pipeline) {
    rmi_vk_device_resources_t *d=rmi_vk_device_resources_from(device);
    if(!d)return VK_ERROR_DEVICE_LOST;
    if(pipeline)*pipeline=VK_NULL_HANDLE;
    rmi_vk_pipeline_state_t state;
    int rc=!pipeline||!vertex||!fragment||(!texture.width!=!texture.height)||texture.width>64||texture.height>64?
        RMI_ERR_INVAL:rmi_vk_pipeline_state_from_vk(&state,ia,rs,ds,cb);
    if(!rc){
        rmi_value_t a[]={rmi_vk_draw_int(d->session),rmi_vk_draw_int((int64_t)(uintptr_t)vertex),
            rmi_vk_draw_int((int64_t)(uintptr_t)fragment),rmi_vk_draw_int(texture.width),rmi_vk_draw_int(texture.height),
            rmi_vk_draw_bytes(&state,sizeof(state))},r={0};
        int n=0;rc=rmi_call(rmi_import(RMI_NAMED,"gpu"),"vk_surface_pipeline_state",a,6,&r,1,&n);
        if(!rc){
            if(n!=1||r.type!=RMI_INT||r.u.i<=0)rc=RMI_ERR_PROTO;
            else *pipeline=(VkPipeline)(uintptr_t)r.u.i;
        }
    }
    __atomic_store_n(&d->status,rc,__ATOMIC_RELEASE);
    return rc?rmi_vk_device_resources_result(rc):VK_SUCCESS;
}
static VKAPI_ATTR inline void VKAPI_CALL rmi_vk_standard_DestroyPipeline(VkDevice device,VkPipeline pipeline,const VkAllocationCallbacks *pAllocator) {
    rmi_vk_device_resources_t *d=rmi_vk_device_resources_from(device);if(!d)return;
    int rc=pAllocator?RMI_ERR_NOIMPL:RMI_OK;
    if(!rc&&pipeline){
        rmi_value_t a[]={rmi_vk_draw_int(d->session),rmi_vk_draw_int((int64_t)(uintptr_t)pipeline)};
        rc=rmi_vk_draw_call(rmi_import(RMI_NAMED,"gpu"),"vk_surface_pipeline_destroy",a,2);
    }
    __atomic_store_n(&d->status,rc,__ATOMIC_RELEASE);
}
static inline int rmi_vk_bind_managed_pipeline(rmi_space_t gpu,int64_t session,int64_t command,VkPipeline pipeline) {
    rmi_value_t a[]={rmi_vk_draw_int(session),rmi_vk_draw_int(command),rmi_vk_draw_int((int64_t)(uintptr_t)pipeline)};
    return rmi_vk_draw_call(gpu,"vk_surface_cmd_bind_pipeline",a,3);
}
static inline PFN_vkVoidFunction rmi_vk_pipeline_get_proc(const char *name) {
    if(name&&!strcmp(name,"vkDestroyPipeline")){PFN_vkDestroyPipeline f=rmi_vk_standard_DestroyPipeline;return (PFN_vkVoidFunction)f;}
    return NULL;
}
#endif
