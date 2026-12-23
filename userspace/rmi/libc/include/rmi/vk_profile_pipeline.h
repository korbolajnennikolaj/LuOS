/* SPDX-License-Identifier: MIT */
#ifndef RMI_VK_PROFILE_PIPELINE_H
#define RMI_VK_PROFILE_PIPELINE_H
#include <rmi/vk_bounded_shader.h>
#include <rmi/vk_profile_pipeline_wire.h>
/* Only state with a corresponding typed implementation may be encoded.
 * Dynamic viewport/scissor replaces any static values in those slots. */
static inline int rmi_vk_profile_encode(const VkGraphicsPipelineCreateInfo *i,
                                        struct rmi_vk_profile_pipeline *w) {
    if (!i || i->sType != VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO || !i->layout || (!i->stageCount || i->stageCount > 2) ||
        !i->pStages)
        return RMI_ERR_INVAL;
    if (i->flags || i->renderPass || i->subpass || i->basePipelineHandle || i->pTessellationState)
        return RMI_ERR_NOIMPL;
    const VkPipelineRenderingCreateInfo *r = (const VkPipelineRenderingCreateInfo *)i->pNext;
    if (!r || r->sType != VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO || r->pNext || r->viewMask ||
        r->stencilAttachmentFormat || (!r->colorAttachmentCount && !r->depthAttachmentFormat) ||
        r->colorAttachmentCount > RMI_VK_PROFILE_COLORS || (r->colorAttachmentCount && !r->pColorAttachmentFormats))
        return RMI_ERR_NOIMPL;
    w->version = 2;
    w->layout = (uintptr_t)i->layout;
    w->colors = r->colorAttachmentCount;
    w->depth_format = r->depthAttachmentFormat;
    for (unsigned j = 0; j < i->stageCount; j++) {
        const VkPipelineShaderStageCreateInfo *s = i->pStages + j;
        if (s->sType != VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO || !s->module || !s->pName)
            return RMI_ERR_INVAL;
        if (s->pNext || s->flags || s->pSpecializationInfo || strcmp(s->pName, "main"))
            return RMI_ERR_NOIMPL;
        if (s->stage == VK_SHADER_STAGE_VERTEX_BIT && !w->vertex)
            w->vertex = (uintptr_t)s->module;
        else if (s->stage == VK_SHADER_STAGE_FRAGMENT_BIT && !w->fragment)
            w->fragment = (uintptr_t)s->module;
        else
            return RMI_ERR_INVAL;
    }
    if (!w->vertex || (!w->fragment && w->colors))return RMI_ERR_NOIMPL;
#define STATE(ptr, tag) ((ptr) && (ptr)->sType == (tag) && !(ptr)->flags && !(ptr)->pNext)
    const VkPipelineVertexInputStateCreateInfo *vi = i->pVertexInputState;
    if (!STATE(vi, VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO) ||
        vi->vertexBindingDescriptionCount > RMI_VK_PROFILE_BINDINGS ||
        vi->vertexAttributeDescriptionCount > RMI_VK_PROFILE_ATTRS)
        return RMI_ERR_NOIMPL;
    if ((vi->vertexBindingDescriptionCount && !vi->pVertexBindingDescriptions) ||
        (vi->vertexAttributeDescriptionCount && !vi->pVertexAttributeDescriptions))
        return RMI_ERR_INVAL;
    w->bindings = vi->vertexBindingDescriptionCount;
    w->attrs = vi->vertexAttributeDescriptionCount;
    for (unsigned j = 0; j < w->bindings; j++) {
        const VkVertexInputBindingDescription *b = vi->pVertexBindingDescriptions + j;
        w->binding[j] = (struct rmi_vk_profile_binding){b->binding, b->stride, b->inputRate};
    }
    for (unsigned j = 0; j < w->attrs; j++) {
        const VkVertexInputAttributeDescription *a = vi->pVertexAttributeDescriptions + j;
        w->attr[j] = (struct rmi_vk_profile_attr){a->location, a->binding, a->format, a->offset};
    }
    const VkPipelineInputAssemblyStateCreateInfo *ia = i->pInputAssemblyState;
    const VkPipelineViewportStateCreateInfo *vp = i->pViewportState;
    const VkPipelineRasterizationStateCreateInfo *rs = i->pRasterizationState;
    const VkPipelineMultisampleStateCreateInfo *ms = i->pMultisampleState;
    const VkPipelineDepthStencilStateCreateInfo *ds = i->pDepthStencilState;
    const VkPipelineColorBlendStateCreateInfo *cb = i->pColorBlendState;
    const VkPipelineDynamicStateCreateInfo *dy = i->pDynamicState;
    if (!STATE(ia, VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO) || ia->primitiveRestartEnable ||
        !STATE(vp, VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO) || vp->viewportCount != 1 ||
        vp->scissorCount != 1 || !STATE(rs, VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO) ||
        rs->depthClampEnable || rs->rasterizerDiscardEnable || (rs->depthBiasEnable && rs->depthBiasClamp != 0.f) ||
        rs->polygonMode != VK_POLYGON_MODE_FILL || rs->lineWidth != 1.f ||
        !STATE(ms, VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO) ||
        ms->rasterizationSamples != VK_SAMPLE_COUNT_1_BIT || ms->sampleShadingEnable ||
        ms->alphaToCoverageEnable || ms->alphaToOneEnable || (ms->pSampleMask && !(ms->pSampleMask[0] & 1)) ||
        (ds && (!STATE(ds, VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO) ||
                ds->depthBoundsTestEnable || ds->stencilTestEnable)) ||
        !STATE(cb, VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO) || cb->logicOpEnable ||
        cb->attachmentCount != w->colors || (w->colors && !cb->pAttachments) ||
        !STATE(dy, VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO) || dy->dynamicStateCount != 2 ||
        !dy->pDynamicStates)
        return RMI_ERR_NOIMPL;
#undef STATE
    if (!((dy->pDynamicStates[0] == VK_DYNAMIC_STATE_VIEWPORT &&
           dy->pDynamicStates[1] == VK_DYNAMIC_STATE_SCISSOR) ||
          (dy->pDynamicStates[1] == VK_DYNAMIC_STATE_VIEWPORT &&
           dy->pDynamicStates[0] == VK_DYNAMIC_STATE_SCISSOR)))
        return RMI_ERR_NOIMPL;
    w->topology = ia->topology;
    w->bias_enable=rs->depthBiasEnable;
    if(w->bias_enable){memcpy(&w->bias_constant,&rs->depthBiasConstantFactor,4);memcpy(&w->bias_slope,&rs->depthBiasSlopeFactor,4);}
    w->cull = rs->cullMode;
    w->front = rs->frontFace;
    if (ds) {
        w->depth_test = ds->depthTestEnable;
        w->depth_write = ds->depthWriteEnable;
        w->depth_compare = ds->depthCompareOp;
    }
    for (unsigned j = 0; j < w->colors; j++) {
        const VkPipelineColorBlendAttachmentState *b = cb->pAttachments + j;
        w->color_format[j] = r->pColorAttachmentFormats[j];
        w->blend[j] = (struct rmi_vk_profile_blend){
            b->blendEnable,         b->srcColorBlendFactor, b->dstColorBlendFactor, b->colorBlendOp,
            b->srcAlphaBlendFactor, b->dstAlphaBlendFactor, b->alphaBlendOp,        b->colorWriteMask};
    }
    return RMI_OK;
}
static VKAPI_ATTR inline VkResult VKAPI_CALL rmi_vk_profile_CreateGraphicsPipelines(
    VkDevice h, VkPipelineCache cache, uint32_t n, const VkGraphicsPipelineCreateInfo *infos,
    const VkAllocationCallbacks *alloc, VkPipeline *out) {
    rmi_vk_device_resources_t *d = rmi_vk_device_resources_from(h);
    if (!d)
        return VK_ERROR_DEVICE_LOST;
    if (!out || !n || !infos)
        return rmi_vk_device_resources_result(d->status = RMI_ERR_INVAL);
    for (uint32_t j = 0; j < n; j++)
        out[j] = VK_NULL_HANDLE;
    if (n > 64 || cache || alloc)
        return rmi_vk_device_resources_result(d->status = RMI_ERR_NOIMPL);
    rmi_space_t space = rmi_import(RMI_NAMED, "gpu_vk_descriptors");
    int rc = space ? RMI_OK : RMI_ERR_NOENT;
    for (unsigned j = 0; j < n && !rc; j++) {
        struct rmi_vk_profile_pipeline w = {0};
        rc = rmi_vk_profile_encode(infos + j, &w);
        if (rc)
            break;
        rmi_value_t args[] = {rmi_vk_device_resource_int(d->session),
                              rmi_vk_device_resource_bytes(&w, sizeof(w))},
                    ret = {0};
        int nr = 0;
        rc = rmi_call(space, "profile_pipeline", args, 2, &ret, 1, &nr);
        if (!rc && (nr != 1 || ret.type != RMI_INT || ret.u.i <= 0))
            rc = RMI_ERR_PROTO;
        if (!rc)
            out[j] = (VkPipeline)(uintptr_t)ret.u.i;
    }
    __atomic_store_n(&d->status, rc, __ATOMIC_RELEASE);
    return rmi_vk_device_resources_result(rc);
}
static VKAPI_ATTR inline void VKAPI_CALL rmi_vk_profile_DestroyPipeline(VkDevice h, VkPipeline p,
                                                                        const VkAllocationCallbacks *a) {
    rmi_vk_device_resources_t *d = rmi_vk_device_resources_from(h);
    if (!d || !p)
        return;
    if (a) {
        __atomic_store_n(&d->status, RMI_ERR_NOIMPL, __ATOMIC_RELEASE);
        return;
    }
    rmi_space_t space = rmi_import(RMI_NAMED, "gpu_vk_descriptors");
    rmi_value_t args[] = {rmi_vk_device_resource_int(d->session),
                          rmi_vk_device_resource_int((int64_t)(uintptr_t)p)},
                ret = {0};
    int n = 0, rc = space ? rmi_call(space, "profile_drop_pipeline", args, 2, &ret, 1, &n) : RMI_ERR_NOENT;
    if (!rc && (n != 1 || ret.type != RMI_INT || ret.u.i))
        rc = RMI_ERR_PROTO;
    __atomic_store_n(&d->status, rc, __ATOMIC_RELEASE);
}
static inline PFN_vkVoidFunction rmi_vk_profile_pipeline_get_proc(const char *n) {
    if (n && !strcmp(n, "vkCreateGraphicsPipelines")) {
        PFN_vkCreateGraphicsPipelines f = rmi_vk_profile_CreateGraphicsPipelines;
        return (PFN_vkVoidFunction)f;
    }
    if (n && !strcmp(n, "vkDestroyPipeline")) {
        PFN_vkDestroyPipeline f = rmi_vk_profile_DestroyPipeline;
        return (PFN_vkVoidFunction)f;
    }
    return NULL;
}
#endif
