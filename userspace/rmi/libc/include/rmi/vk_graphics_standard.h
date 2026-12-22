/* SPDX-License-Identifier: MIT */
#ifndef LUOS_VK_GRAPHICS_STANDARD_H
#define LUOS_VK_GRAPHICS_STANDARD_H
#include <rmi/vk_pipeline_standard.h>

/* Managed surface render-pass accessor. It returns an owner/session token
 * and its fixed attachment extent, not the native driver handle. The
 * render pass is shared by the managed surface's graphics variants. */
static inline VkResult rmi_vk_managed_render_pass(VkDevice device,VkRenderPass *pass,VkExtent2D *extent) {
    rmi_vk_device_resources_t *d=rmi_vk_device_resources_from(device);if(!d)return VK_ERROR_DEVICE_LOST;
    if(pass)*pass=VK_NULL_HANDLE;
    int rc=!pass||!extent?RMI_ERR_INVAL:RMI_OK;
    if(!rc){
        rmi_value_t a=rmi_vk_draw_int(d->session),r[3]={{0}};int n=0;
        rc=rmi_call(rmi_import(RMI_NAMED,"gpu"),"vk_surface_renderpass",&a,1,r,3,&n);
        if(!rc){
            if(n!=3||r[0].type!=RMI_INT||r[1].type!=RMI_INT||r[2].type!=RMI_INT||r[0].u.i<=0||
                r[1].u.i<=0||r[2].u.i<=0||r[1].u.i>UINT32_MAX||r[2].u.i>UINT32_MAX)rc=RMI_ERR_PROTO;
            else {*pass=(VkRenderPass)(uintptr_t)r[0].u.i;extent->width=(uint32_t)r[1].u.i;extent->height=(uint32_t)r[2].u.i;}
        }
    }
    __atomic_store_n(&d->status,rc,__ATOMIC_RELEASE);return rmi_vk_device_resources_result(rc);
}
static VKAPI_ATTR inline VkResult VKAPI_CALL rmi_vk_standard_CreatePipelineLayout(VkDevice device,
    const VkPipelineLayoutCreateInfo *pCreateInfo,const VkAllocationCallbacks *pAllocator,VkPipelineLayout *pPipelineLayout) {
    rmi_vk_device_resources_t *d=rmi_vk_device_resources_from(device);if(!d)return VK_ERROR_DEVICE_LOST;
    const VkPipelineLayoutCreateInfo *i=pCreateInfo;int rc=RMI_ERR_INVAL;
    if(pPipelineLayout)*pPipelineLayout=VK_NULL_HANDLE;
    if(!i||!pPipelineLayout||i->sType!=VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO)goto done;
    rc=RMI_ERR_NOIMPL;
    if(pAllocator||i->pNext||i->flags||i->setLayoutCount>1||
       (i->setLayoutCount&&(!i->pSetLayouts||!i->pSetLayouts[0]))||
       i->pushConstantRangeCount!=1||!i->pPushConstantRanges||
       i->pPushConstantRanges[0].stageFlags!=VK_SHADER_STAGE_VERTEX_BIT||
       i->pPushConstantRanges[0].offset!=0||i->pPushConstantRanges[0].size!=64)goto done;
    {
        rmi_value_t a[]={rmi_vk_draw_int(d->session),rmi_vk_draw_int(0),
            rmi_vk_draw_int(i->setLayoutCount?(int64_t)(uintptr_t)i->pSetLayouts[0]:0)},r={0};
        int n=0;rc=rmi_call(rmi_import(RMI_NAMED,"gpu"),"vk_surface_public_layout",a,3,&r,1,&n);
        if(!rc){
            if(n!=1||r.type!=RMI_INT||r.u.i<=0)rc=RMI_ERR_PROTO;
            else *pPipelineLayout=(VkPipelineLayout)(uintptr_t)r.u.i;
        }
    }
done:
    __atomic_store_n(&d->status,rc,__ATOMIC_RELEASE);return rmi_vk_device_resources_result(rc);
}
static VKAPI_ATTR inline void VKAPI_CALL rmi_vk_standard_DestroyPipelineLayout(VkDevice device,VkPipelineLayout pipelineLayout,
    const VkAllocationCallbacks *pAllocator) {
    rmi_vk_device_resources_t *d=rmi_vk_device_resources_from(device);if(!d)return;
    int rc=pAllocator?RMI_ERR_NOIMPL:0;
    if(!rc&&pipelineLayout){
        rmi_value_t a[]={rmi_vk_draw_int(d->session),rmi_vk_draw_int(1),rmi_vk_draw_int((int64_t)(uintptr_t)pipelineLayout)};
        rc=rmi_vk_draw_call(rmi_import(RMI_NAMED,"gpu"),"vk_surface_public_layout",a,3);
    }
    __atomic_store_n(&d->status,rc,__ATOMIC_RELEASE);
}
/* The fixed vertex layout is binding 0, stride 24, two vec3 float
 * attributes (position/color) at offsets 0 and 12; inspect both entries
 * by location, independent of array ordering. */
static inline int rmi_vk_graphics_validate_input(const VkPipelineVertexInputStateCreateInfo *i) {
    if(!i||i->sType!=VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO||i->pNext||i->flags||
        i->vertexBindingDescriptionCount!=1||!i->pVertexBindingDescriptions||
        i->vertexAttributeDescriptionCount!=2||!i->pVertexAttributeDescriptions)return RMI_ERR_NOIMPL;
    const VkVertexInputBindingDescription *b=i->pVertexBindingDescriptions;
    if(b->binding||b->stride!=24||b->inputRate!=VK_VERTEX_INPUT_RATE_VERTEX)return RMI_ERR_NOIMPL;
    uint32_t mask=0;
    for(unsigned n=0;n<2;n++){
        const VkVertexInputAttributeDescription *a=&i->pVertexAttributeDescriptions[n];
        if(a->location>1||a->binding||a->format!=VK_FORMAT_R32G32B32_SFLOAT||a->offset!=12*a->location||
            (mask&(1u<<a->location)))return RMI_ERR_NOIMPL;
        mask|=1u<<a->location;
    }
    return mask==3?0:RMI_ERR_NOIMPL;
}
static inline int rmi_vk_graphics_validate_view(const VkPipelineViewportStateCreateInfo *v,VkExtent2D extent) {
    if(!v||v->sType!=VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO||v->pNext||v->flags||
        v->viewportCount!=1||!v->pViewports||v->scissorCount!=1||!v->pScissors)return RMI_ERR_NOIMPL;
    const VkViewport *p=v->pViewports;const VkRect2D *s=v->pScissors;
    return p->x==0&&p->y==0&&p->width==(float)extent.width&&p->height==(float)extent.height&&
        p->minDepth==0&&p->maxDepth==1&&!s->offset.x&&!s->offset.y&&
        s->extent.width==extent.width&&s->extent.height==extent.height?0:RMI_ERR_NOIMPL;
}
/* Real PFN_vkCreateGraphicsPipelines for the admitted managed render-pass
 * profile: a single graphics pipeline, no cache/derivatives/extensions,
 * vertex+fragment 'main', actual owned layout and managed render pass.
 * Unsupported fields are rejected, never silently replaced. */
static VKAPI_ATTR inline VkResult VKAPI_CALL rmi_vk_standard_CreateGraphicsPipelines(VkDevice device,VkPipelineCache pipelineCache,
    uint32_t createInfoCount,const VkGraphicsPipelineCreateInfo *pCreateInfos,const VkAllocationCallbacks *pAllocator,VkPipeline *pPipelines) {
    rmi_vk_device_resources_t *d=rmi_vk_device_resources_from(device);if(!d)return VK_ERROR_DEVICE_LOST;
    int rc=RMI_ERR_INVAL;const VkGraphicsPipelineCreateInfo *i=pCreateInfos;
    if(pPipelines&&createInfoCount==1)*pPipelines=VK_NULL_HANDLE;
    if(!i||!pPipelines||createInfoCount!=1||i->sType!=VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO)goto done;
    rc=RMI_ERR_NOIMPL;
    if(pAllocator||pipelineCache||i->pNext||i->flags||i->stageCount!=2||!i->pStages||!i->layout||!i->renderPass||i->subpass||
        i->pTessellationState||i->pDynamicState||i->basePipelineHandle||(i->basePipelineIndex!=-1&&i->basePipelineIndex!=0))goto done;
    {
        VkShaderModule vs=VK_NULL_HANDLE,fs=VK_NULL_HANDLE;
        for(unsigned n=0;n<2;n++){
            const VkPipelineShaderStageCreateInfo *s=&i->pStages[n];
            if(s->sType!=VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO||s->pNext||s->flags||!s->module||
                !s->pName||strcmp(s->pName,"main")||s->pSpecializationInfo)goto done;
            if(s->stage==VK_SHADER_STAGE_VERTEX_BIT&&!vs)vs=s->module;
            else if(s->stage==VK_SHADER_STAGE_FRAGMENT_BIT&&!fs)fs=s->module;
            else goto done;
        }
        if(!vs||!fs||rmi_vk_graphics_validate_input(i->pVertexInputState))goto done;
        VkRenderPass expected=VK_NULL_HANDLE;VkExtent2D extent={0,0};
        VkResult got=rmi_vk_managed_render_pass(device,&expected,&extent);
        if(got!=VK_SUCCESS){rc=rmi_vk_device_resources_status(d);goto done;}
        if(i->renderPass!=expected||rmi_vk_graphics_validate_view(i->pViewportState,extent))goto done;
        const VkPipelineMultisampleStateCreateInfo *m=i->pMultisampleState;
        if(!m||m->sType!=VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO||m->pNext||m->flags||
            m->rasterizationSamples!=VK_SAMPLE_COUNT_1_BIT||m->sampleShadingEnable||m->pSampleMask||
            m->alphaToCoverageEnable||m->alphaToOneEnable)goto done;
        rmi_vk_pipeline_state_t state;
        rc=rmi_vk_pipeline_state_from_vk(&state,i->pInputAssemblyState,i->pRasterizationState,i->pDepthStencilState,i->pColorBlendState);
        if(rc)goto done;
        rmi_value_t a[]={rmi_vk_draw_int(d->session),rmi_vk_draw_int((int64_t)(uintptr_t)i->renderPass),
            rmi_vk_draw_int((int64_t)(uintptr_t)i->layout),rmi_vk_draw_int((int64_t)(uintptr_t)vs),
            rmi_vk_draw_int((int64_t)(uintptr_t)fs),rmi_vk_draw_bytes(&state,sizeof(state))},r={0};
        int n=0;rc=rmi_call(rmi_import(RMI_NAMED,"gpu"),"vk_surface_public_pipeline",a,6,&r,1,&n);
        if(!rc){
            if(n!=1||r.type!=RMI_INT||r.u.i<=0)rc=RMI_ERR_PROTO;
            else *pPipelines=(VkPipeline)(uintptr_t)r.u.i;
        }
    }
done:
    __atomic_store_n(&d->status,rc,__ATOMIC_RELEASE);return rmi_vk_device_resources_result(rc);
}
static inline PFN_vkVoidFunction rmi_vk_graphics_get_proc(const char *name) {
    if(!name)return NULL;
    if(!strcmp(name,"vkCreatePipelineLayout")){PFN_vkCreatePipelineLayout f=rmi_vk_standard_CreatePipelineLayout;return (PFN_vkVoidFunction)f;}
    if(!strcmp(name,"vkDestroyPipelineLayout")){PFN_vkDestroyPipelineLayout f=rmi_vk_standard_DestroyPipelineLayout;return (PFN_vkVoidFunction)f;}
    if(!strcmp(name,"vkCreateGraphicsPipelines")){PFN_vkCreateGraphicsPipelines f=rmi_vk_standard_CreateGraphicsPipelines;return (PFN_vkVoidFunction)f;}
    return NULL;
}
#endif
