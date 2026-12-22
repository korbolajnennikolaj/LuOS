/* SPDX-License-Identifier: MIT */
#include "gpu_vk_spirv_policy.h"
#include "drivers/GPU/gpu_vk_frag_ir.h"
#include "drivers/GPU/gpu_vk_sampled_frag.h"
static const rmi_vk_pipeline_state_t vks_default_state={
    .version=RMI_VK_PIPELINE_STATE_VERSION,.topology=VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
    .depth_test=1,.depth_write=1,.compare_op=VK_COMPARE_OP_LESS,
    .cull_mode=VK_CULL_MODE_NONE,.front_face=VK_FRONT_FACE_COUNTER_CLOCKWISE,
    .src_color=VK_BLEND_FACTOR_ONE,.dst_color=VK_BLEND_FACTOR_ZERO,.color_op=VK_BLEND_OP_ADD,
    .src_alpha=VK_BLEND_FACTOR_ONE,.dst_alpha=VK_BLEND_FACTOR_ZERO,.alpha_op=VK_BLEND_OP_ADD,.write_mask=15,
};
static bool vks_pipeline_state_valid(const rmi_vk_pipeline_state_t *s) {
    return s->version==RMI_VK_PIPELINE_STATE_VERSION && !s->reserved &&
        s->topology>=VK_PRIMITIVE_TOPOLOGY_LINE_LIST && s->topology<=VK_PRIMITIVE_TOPOLOGY_TRIANGLE_FAN &&
        s->depth_test<=1 && s->depth_write<=1 && s->compare_op<=VK_COMPARE_OP_ALWAYS &&
        s->cull_mode<=VK_CULL_MODE_FRONT_AND_BACK && s->front_face<=VK_FRONT_FACE_CLOCKWISE &&
        s->blend_enable<=1 && s->src_color<=VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA &&
        s->dst_color<=VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA && s->src_alpha<=VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA &&
        s->dst_alpha<=VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA && s->color_op<=VK_BLEND_OP_MAX &&
        s->alpha_op<=VK_BLEND_OP_MAX && s->write_mask<=15;
}
static struct vks_pipeline_variant *vks_pipeline_find(int64_t token) {
    if(token<=0)return NULL;
    for(unsigned i=0;i<RMI_VK_PIPELINE_MAX_VARIANTS;++i)
        if(vk_session.variants[i].token==token)return &vk_session.variants[i];
    return NULL;
}
static struct vks_pipeline_variant *vks_pipeline_slot(void) {
    for(unsigned i=0;i<RMI_VK_PIPELINE_MAX_VARIANTS;++i)
        if(!vk_session.variants[i].token)return &vk_session.variants[i];
    return NULL;
}
static int vks_graphics_pipeline_modules(struct vks *v,struct vkres *r,uint64_t pass,uint32_t width,uint32_t height,
    const uint32_t *vertex,uint32_t vertex_bytes,const uint32_t *fragment,uint32_t fragment_bytes,
    const rmi_vk_pipeline_state_t *state) {
    bool supplied=r->vsmod && r->fsmod;
    if(!supplied && (!vertex||!vertex_bytes||!fragment||!fragment_bytes||fragment_bytes%4||
        fragment_bytes>GPU_VK_FRAG_SPV_MAX_WORDS*4u))return GPU_ERR_PARAM;
    if(!vks_pipeline_state_valid(state))return GPU_ERR_PARAM;
    int rc=0;uint8_t *pkbuf=kmalloc(GPU_BATCH_PAYLOAD);struct vkp pk;
    if(!pkbuf)return GPU_ERR_NOMEM;
    if (!rc && !supplied) {
        vkp_init(&pk, pkbuf, GPU_BATCH_PAYLOAD);
        uint32_t smci_off;
        VkShaderModuleCreateInfo *smci = vkp_alloc(&pk, VK_S_VKSHADERMODULECREATEINFO,
                                                      sizeof(VkShaderModuleCreateInfo), &smci_off);
        smci->sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
        smci->codeSize = vertex_bytes;
        smci->pCode = (const void *)(uint64_t)vkp_put(&pk,vertex,vertex_bytes);
        uint32_t slen = vkp_finish(&pk);
        if (vks_one(v, GPU_CMD_VK_CREATE_SHADER_MODULE, 3, (uint64_t[]){r->dev, smci_off, 0xFFFE}, pkbuf, slen, 16))
            rc = 1;
        else
            { int32_t result=-1;memcpy(&result,v->rbuf+8,4);
              r->vsmod=vks_r64(v);if(v->rlen!=16 || result || !r->vsmod)rc=1; }
    }
    if (!rc && !supplied) {
        vkp_init(&pk, pkbuf, GPU_BATCH_PAYLOAD);
        uint32_t smci_off;
        VkShaderModuleCreateInfo *smci = vkp_alloc(&pk, VK_S_VKSHADERMODULECREATEINFO,
                                                      sizeof(VkShaderModuleCreateInfo), &smci_off);
        smci->sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
        smci->codeSize = fragment_bytes;
        smci->pCode = (const void *)(uint64_t)vkp_put(&pk, fragment, fragment_bytes);
        uint32_t slen = vkp_finish(&pk);
        if (vks_one(v, GPU_CMD_VK_CREATE_SHADER_MODULE, 3, (uint64_t[]){r->dev, smci_off, 0xFFFE}, pkbuf, slen, 16))
            rc = 1;
        else
            { int32_t result=-1;memcpy(&result,v->rbuf+8,4);
              r->fsmod=vks_r64(v);if(v->rlen!=16 || result || !r->fsmod)rc=1; }
    }
    if ((!rc) && (!r->vsmod || !r->fsmod)) { snprintf(v->err, sizeof(v->err), "shader modules failed"); rc = 1; }

    if (!rc) {
        vkp_init(&pk, pkbuf, GPU_BATCH_PAYLOAD);
        uint32_t pcr_off;
        VkPushConstantRange *pcr = vkp_alloc(&pk, VK_S_VKPUSHCONSTANTRANGE,
                                             sizeof(VkPushConstantRange), &pcr_off);
        pcr->stageFlags = VK_SHADER_STAGE_VERTEX_BIT;
        pcr->offset = 0;
        pcr->size = 64;
        uint32_t plci_off;
        VkPipelineLayoutCreateInfo *plci = vkp_alloc(&pk, VK_S_VKPIPELINELAYOUTCREATEINFO,
                                                      sizeof(VkPipelineLayoutCreateInfo), &plci_off);
        plci->sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
        if(r->texlayout){
            plci->setLayoutCount=1;
            plci->pSetLayouts=(void*)(uint64_t)vkp_put(&pk,&r->texlayout,sizeof(r->texlayout));
        }
        plci->pushConstantRangeCount = 1;
        plci->pPushConstantRanges = (const void *)(uint64_t)pcr_off;
        uint32_t plen = vkp_finish(&pk);
        if (vks_one(v, GPU_CMD_VK_CREATE_PIPELINE_LAYOUT, 3, (uint64_t[]){r->dev, plci_off, 0xFFFE}, pkbuf,
                    plen, 16))
            rc = 1;
        else
            { int32_t result=-1;memcpy(&result,v->rbuf+8,4);
              r->layout=vks_r64(v);if(v->rlen!=16 || result || !r->layout)rc=1; }
    }

    if (!rc && !r->layout) rc=1;
    if (!rc) {
        vkp_init(&pk, pkbuf, GPU_BATCH_PAYLOAD);
        uint32_t vs_off, fs_off;
        VkPipelineShaderStageCreateInfo *vss = vkp_alloc(
            &pk, VK_S_VKPIPELINESHADERSTAGECREATEINFO, sizeof(VkPipelineShaderStageCreateInfo), &vs_off);
        vss->sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        vss->stage = VK_SHADER_STAGE_VERTEX_BIT;
        vss->module = r->vsmod;
        VkPipelineShaderStageCreateInfo *fss = vkp_alloc(
            &pk, VK_S_VKPIPELINESHADERSTAGECREATEINFO, sizeof(VkPipelineShaderStageCreateInfo), &fs_off);
        fss->sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        fss->stage = VK_SHADER_STAGE_FRAGMENT_BIT;
        fss->module = r->fsmod;
        uint32_t name_off = vkp_str(&pk, "main");
        vss->pName = (const void *)(uint64_t)name_off;
        fss->pName = (const void *)(uint64_t)name_off;

        uint32_t vbind_off, vattr0_off, vattr1_off;
        VkVertexInputBindingDescription *vbind = vkp_alloc(
            &pk, VK_S_VKVERTEXINPUTBINDINGDESCRIPTION, sizeof(VkVertexInputBindingDescription),
            &vbind_off);
        vbind->binding = 0;
        vbind->stride = 24;
        vbind->inputRate = VK_VERTEX_INPUT_RATE_VERTEX;
        VkVertexInputAttributeDescription *va0 = vkp_alloc(
            &pk, VK_S_VKVERTEXINPUTATTRIBUTEDESCRIPTION, sizeof(VkVertexInputAttributeDescription),
            &vattr0_off);
        va0->location = 0;
        va0->binding = 0;
        va0->format = VK_FORMAT_R32G32B32_SFLOAT;
        va0->offset = 0;
        VkVertexInputAttributeDescription *va1 = vkp_alloc(
            &pk, VK_S_VKVERTEXINPUTATTRIBUTEDESCRIPTION, sizeof(VkVertexInputAttributeDescription),
            &vattr1_off);
        va1->location = 1;
        va1->binding = 0;
        va1->format = VK_FORMAT_R32G32B32_SFLOAT;
        va1->offset = 12;

        uint32_t vi_off;
        VkPipelineVertexInputStateCreateInfo *vis = vkp_alloc(
            &pk, VK_S_VKPIPELINEVERTEXINPUTSTATECREATEINFO,
            sizeof(VkPipelineVertexInputStateCreateInfo), &vi_off);
        vis->sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
        vis->vertexBindingDescriptionCount = 1;
        vis->pVertexBindingDescriptions = (const void *)(uint64_t)vbind_off;
        vis->vertexAttributeDescriptionCount = 2;
        vis->pVertexAttributeDescriptions = (const void *)(uint64_t)vattr0_off;

        uint32_t ia_off;
        VkPipelineInputAssemblyStateCreateInfo *ias = vkp_alloc(
            &pk, VK_S_VKPIPELINEINPUTASSEMBLYSTATECREATEINFO,
            sizeof(VkPipelineInputAssemblyStateCreateInfo), &ia_off);
        ias->sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
        ias->topology = state->topology;

        uint32_t vp_off, sc_off, vs_off2;
        VkViewport *vport = vkp_alloc(&pk, VK_S_VKVIEWPORT, sizeof(VkViewport), &vp_off);
        vport->x = 0;
        vport->y = 0;
        vport->width = (float)width;
        vport->height = (float)height;
        vport->minDepth = 0.0f;
        vport->maxDepth = 1.0f;
        VkRect2D *scis = vkp_alloc(&pk, VK_S_VKRECT2D, sizeof(VkRect2D), &sc_off);
        scis->offset.x = 0;
        scis->offset.y = 0;
        scis->extent.width = width;
        scis->extent.height = height;
        VkPipelineViewportStateCreateInfo *vps = vkp_alloc(
            &pk, VK_S_VKPIPELINEVIEWPORTSTATECREATEINFO,
            sizeof(VkPipelineViewportStateCreateInfo), &vs_off2);
        vps->sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
        vps->viewportCount = 1;
        vps->pViewports = (const void *)(uint64_t)vp_off;
        vps->scissorCount = 1;
        vps->pScissors = (const void *)(uint64_t)sc_off;

        uint32_t rs_off;
        VkPipelineRasterizationStateCreateInfo *rss = vkp_alloc(
            &pk, VK_S_VKPIPELINERASTERIZATIONSTATECREATEINFO,
            sizeof(VkPipelineRasterizationStateCreateInfo), &rs_off);
        rss->sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
        rss->polygonMode = VK_POLYGON_MODE_FILL;
        rss->cullMode = state->cull_mode;
        rss->frontFace = state->front_face;
        rss->lineWidth = 1.0f;

        uint32_t ms_off;
        VkPipelineMultisampleStateCreateInfo *mss = vkp_alloc(
            &pk, VK_S_VKPIPELINEMULTISAMPLESTATECREATEINFO,
            sizeof(VkPipelineMultisampleStateCreateInfo), &ms_off);
        mss->sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
        mss->rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
        mss->minSampleShading = 1.0f;

        uint32_t cb_off, cba_off;
        VkPipelineColorBlendAttachmentState *cba = vkp_alloc(
            &pk, VK_S_VKPIPELINECOLORBLENDATTACHMENTSTATE,
            sizeof(VkPipelineColorBlendAttachmentState), &cba_off);
        cba->blendEnable = state->blend_enable;
        cba->srcColorBlendFactor=state->src_color;cba->dstColorBlendFactor=state->dst_color;cba->colorBlendOp=state->color_op;
        cba->srcAlphaBlendFactor=state->src_alpha;cba->dstAlphaBlendFactor=state->dst_alpha;cba->alphaBlendOp=state->alpha_op;
        cba->colorWriteMask = state->write_mask;
        VkPipelineColorBlendStateCreateInfo *cbs = vkp_alloc(
            &pk, VK_S_VKPIPELINECOLORBLENDSTATECREATEINFO,
            sizeof(VkPipelineColorBlendStateCreateInfo), &cb_off);
        cbs->sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
        cbs->attachmentCount = 1;
        cbs->pAttachments = (const void *)(uint64_t)cba_off;

        uint32_t ds_off;
        VkPipelineDepthStencilStateCreateInfo *dss = vkp_alloc(
            &pk, VK_S_VKPIPELINEDEPTHSTENCILSTATECREATEINFO,
            sizeof(VkPipelineDepthStencilStateCreateInfo), &ds_off);
        dss->sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
        dss->depthTestEnable = state->depth_test;
        dss->depthWriteEnable = state->depth_write;
        dss->depthCompareOp = state->compare_op;
        dss->maxDepthBounds = 1.0f;

        uint32_t stages_off = vs_off;
        uint32_t gpci_off;
        VkGraphicsPipelineCreateInfo *gpci = vkp_alloc(&pk, VK_S_VKGRAPHICSPIPELINECREATEINFO,
                                                       sizeof(VkGraphicsPipelineCreateInfo), &gpci_off);
        gpci->sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
        gpci->stageCount = 2;
        gpci->pStages = (const void *)(uint64_t)stages_off;
        gpci->pVertexInputState = (const void *)(uint64_t)vi_off;
        gpci->pInputAssemblyState = (const void *)(uint64_t)ia_off;
        gpci->pViewportState = (const void *)(uint64_t)vs_off2;
        gpci->pRasterizationState = (const void *)(uint64_t)rs_off;
        gpci->pMultisampleState = (const void *)(uint64_t)ms_off;
        gpci->pDepthStencilState = (const void *)(uint64_t)ds_off;
        gpci->pColorBlendState = (const void *)(uint64_t)cb_off;
        gpci->layout = r->layout;
        gpci->renderPass = pass;
        gpci->subpass = 0;
        uint32_t glen = vkp_finish(&pk);
        if (vks_one(v, GPU_CMD_VK_CREATE_GRAPHICS_PIPELINES, 6,
                    (uint64_t[]){r->dev, 0, 1, gpci_off, 0xFFFE, 0}, pkbuf, glen, 16))
            rc = 1;
        else
            { int32_t result=-1;memcpy(&result,v->rbuf+8,4);
              r->pipeline=vks_r64(v);if(v->rlen!=16 || result || !r->pipeline)rc=1; }
    }
    if (!rc && !r->pipeline) { snprintf(v->err, sizeof(v->err), "pipeline creation failed"); rc = 1; }

    kfree(pkbuf);return rc?GPU_ERR_DRM:GPU_OK;
}

static inline int vks_graphics_pipeline(struct vks *v,struct vkres *r,uint64_t pass,uint32_t width,uint32_t height) {
    return vks_graphics_pipeline_modules(v,r,pass,width,height,vk_vert_spv,sizeof(vk_vert_spv),vk_frag_spv,sizeof(vk_frag_spv),&vks_default_state);
}

#define VKS_INDEX_OFFSET (GPU_VK_SURFACE_MAX_VERTICES*24u)
#define VKS_TEXTURE_OFFSET (VKS_INDEX_OFFSET+GPU_VK_SURFACE_MAX_INDICES*4u)
#define VKS_TEXTURE_MAX 64u

static int vks_create_vertex_buffer(const VkPhysicalDeviceMemoryProperties *mp) {
    struct vkres *r=&vk_session.r;
    VkBufferCreateInfo info={.sType=VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
        .size=VKS_TEXTURE_OFFSET+VKS_TEXTURE_MAX*VKS_TEXTURE_MAX*4u,
        .usage=VK_BUFFER_USAGE_TRANSFER_SRC_BIT|VK_BUFFER_USAGE_TRANSFER_DST_BIT|VK_BUFFER_USAGE_VERTEX_BUFFER_BIT|VK_BUFFER_USAGE_INDEX_BUFFER_BIT,
        .sharingMode=VK_SHARING_MODE_EXCLUSIVE};
    int rc=vks_dc_create("vkCreateBuffer",r->dev,&info,sizeof(info),&r->vbuf);
    if(rc)return rc;
    struct mesa_dc *d=mesa_dc_new();if(!d)return GPU_ERR_NOMEM;
    uint32_t o=mesa_dc_out(d,sizeof(VkMemoryRequirements));
    if(mesa_dc_call(d,"vkGetBufferMemoryRequirements",3,(uint64_t[]){r->dev,r->vbuf,o},4,0)<0){mesa_dc_free(d);return GPU_ERR_NOMEM;}
    VkMemoryRequirements req={0};
    rc=vks_dc_done(d,false,&req,sizeof(req));if(rc)return rc;
    uint32_t type=vk_pick_mem(mp,req.memoryTypeBits,VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,0);
    if(type==UINT32_MAX||req.size<info.size)return GPU_ERR_UNSUPPORTED;
    VkMemoryAllocateInfo alloc={.sType=VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,.allocationSize=req.size,.memoryTypeIndex=type};
    rc=vks_dc_create("vkAllocateMemory",r->dev,&alloc,sizeof(alloc),&r->vmem);if(rc)return rc;
    return vks_dc_simple("vkBindBufferMemory",4,(uint64_t[]){r->dev,r->vbuf,r->vmem,0},true);
}

static int vks_dc_create_nested(const char *name,uint64_t parent,const void *info,uint32_t size,uint32_t field,const void *nested,uint32_t nested_size,bool alloc,uint64_t *object) {
    struct mesa_dc *d=mesa_dc_new();if(!d)return GPU_ERR_NOMEM;
    uint32_t n=mesa_dc_in(d,nested,nested_size),i=mesa_dc_in(d,info,size),o=mesa_dc_out(d,8);
    mesa_dc_fix(d,i+field,n);*object=0;
    int rc=alloc?mesa_dc_call(d,name,3,(uint64_t[]){parent,i,o},6,0):mesa_dc_call(d,name,4,(uint64_t[]){parent,i,0,o},10,0);
    if(rc<0){mesa_dc_free(d);return GPU_ERR_NOMEM;}
    rc=vks_dc_done(d,true,object,8);return rc?rc:*object?GPU_OK:GPU_ERR_DRM;
}
static int vks_texture_create(struct vkres *r,const VkPhysicalDeviceMemoryProperties *mp,uint8_t *pack,uint32_t w,uint32_t h) {
    VkFormatProperties format={0};struct mesa_dc *d=mesa_dc_new();if(!d)return GPU_ERR_NOMEM;
    uint32_t fo=mesa_dc_out(d,sizeof(format));
    if(mesa_dc_call(d,"vkGetPhysicalDeviceFormatProperties",3,(uint64_t[]){r->pdev,VK_FORMAT_R8G8B8A8_UNORM,fo},4,0)<0){mesa_dc_free(d);return GPU_ERR_NOMEM;}
    int rc=vks_dc_done(d,false,&format,sizeof(format));if(rc)return rc;
    if(!(format.optimalTilingFeatures&VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT)||!(format.optimalTilingFeatures&VK_FORMAT_FEATURE_TRANSFER_DST_BIT))return GPU_ERR_UNSUPPORTED;
    if(vk_make_image(&vk_session.v,pack,GPU_BATCH_PAYLOAD,r->dev,mp,w,h,VK_FORMAT_R8G8B8A8_UNORM,VK_IMAGE_USAGE_SAMPLED_BIT|VK_IMAGE_USAGE_TRANSFER_DST_BIT,VK_IMAGE_ASPECT_COLOR_BIT,&r->teximage,&r->texmem,&r->texview))return GPU_ERR_DRM;
    VkSamplerCreateInfo si={.sType=VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,.magFilter=VK_FILTER_NEAREST,.minFilter=VK_FILTER_NEAREST,.mipmapMode=VK_SAMPLER_MIPMAP_MODE_NEAREST,.addressModeU=VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,.addressModeV=VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,.addressModeW=VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE};
    if((rc=vks_dc_create("vkCreateSampler",r->dev,&si,sizeof(si),&r->texsampler)))return rc;
    VkDescriptorSetLayoutBinding bind={.binding=0,.descriptorType=VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,.descriptorCount=1,.stageFlags=VK_SHADER_STAGE_FRAGMENT_BIT};
    VkDescriptorSetLayoutCreateInfo li={.sType=VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,.bindingCount=1};
    if((rc=vks_dc_create_nested("vkCreateDescriptorSetLayout",r->dev,&li,sizeof(li),offsetof(VkDescriptorSetLayoutCreateInfo,pBindings),&bind,sizeof(bind),false,&r->texlayout)))return rc;
    VkDescriptorPoolSize ps={.type=VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,.descriptorCount=1};
    VkDescriptorPoolCreateInfo pi={.sType=VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,.maxSets=1,.poolSizeCount=1};
    if((rc=vks_dc_create_nested("vkCreateDescriptorPool",r->dev,&pi,sizeof(pi),offsetof(VkDescriptorPoolCreateInfo,pPoolSizes),&ps,sizeof(ps),false,&r->texpool)))return rc;
    VkDescriptorSetAllocateInfo ai={.sType=VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,.descriptorPool=r->texpool,.descriptorSetCount=1};
    if((rc=vks_dc_create_nested("vkAllocateDescriptorSets",r->dev,&ai,sizeof(ai),offsetof(VkDescriptorSetAllocateInfo,pSetLayouts),&r->texlayout,8,true,&r->texset)))return rc;
    VkDescriptorImageInfo ii={.sampler=r->texsampler,.imageView=r->texview,.imageLayout=VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    VkWriteDescriptorSet wi={.sType=VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,.dstSet=r->texset,.descriptorCount=1,.descriptorType=VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER};
    d=mesa_dc_new();if(!d)return GPU_ERR_NOMEM;
    uint32_t io=mesa_dc_in(d,&ii,sizeof(ii)),wo=mesa_dc_in(d,&wi,sizeof(wi));
    mesa_dc_fix(d,wo+offsetof(VkWriteDescriptorSet,pImageInfo),io);
    if(mesa_dc_call(d,"vkUpdateDescriptorSets",5,(uint64_t[]){r->dev,1,wo,0,0},4,0)<0){mesa_dc_free(d);return GPU_ERR_NOMEM;}
    if((rc=vks_dc_done(d,false,NULL,0)))return rc;
    r->texwidth=w;r->texheight=h;return GPU_OK;
}

static int vks_spirv_validate_host(const uint32_t *words,uint32_t len) {
    struct mesa_dc *d=mesa_dc_new();if(!d)return GPU_ERR_NOMEM;
    uint32_t at=mesa_dc_in(d,words,len);
    if(mesa_dc_call(d,"luosValidateShaderSpirv",2,(uint64_t[]){at,len/4},1,0)<0){mesa_dc_free(d);return GPU_ERR_NOMEM;}
    uint64_t accepted=0;int r=mesa_dc_run(d,&accepted,1,NULL,0,VKS_FD_TIMEOUT);mesa_dc_free(d);
    return r?r:accepted==1?GPU_OK:GPU_ERR_PARAM;
}

/* All variants share the surface-owned pass/vertex input and optional
 * texture descriptor layout. Each has a separate pipeline and compatible
 * layout. Shader modules are either borrowed from the validated table or
 * privately created and destroyed after compilation. */
static int vks_variant_build_locked(const uint32_t *vertex,uint32_t vertex_bytes,const uint32_t *fragment,
    uint32_t fragment_bytes,uint64_t native_vs,uint64_t native_fs,uint32_t texw,uint32_t texh,
    const rmi_vk_pipeline_state_t *state,uint64_t native_descriptor_layout,int64_t descriptor_layout,uint32_t uniform_mask,int64_t *pipeline) {
    if(vk_session.phase!=VKS_FREE)return GPU_ERR_STATE;
    struct vks_pipeline_variant *slot=vks_pipeline_slot();
    if(!slot)return GPU_ERR_BUSY;
    struct vkres *r=&vk_session.r;
    if(!descriptor_layout && r->vbuf && (texw!=r->texwidth || texh!=r->texheight))return GPU_ERR_PARAM;
    int64_t t=vk_token();if(!t)return GPU_ERR_OVERFLOW;
    int rc=0;
    if(!r->vbuf) {
        VkPhysicalDeviceMemoryProperties mp;
        if((rc=vks_get_memprops(&mp)))goto fail;
        uint8_t pack[GPU_BATCH_PAYLOAD];
        if(vk_make_image(&vk_session.v,pack,sizeof(pack),r->dev,&mp,vk_session.pt.fb_w,vk_session.pt.fb_h,
            VKKMV_DEPTH_FORMAT,VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT,VK_IMAGE_ASPECT_DEPTH_BIT,
            &r->dimage,&r->dmem,&r->dview)) {rc=GPU_ERR_DRM;goto fail;}
        if(vkz_pass_fbs(&vk_session.v,pack,sizeof(pack),r->dev,r->dview,&vk_session.images)){rc=GPU_ERR_DRM;goto fail;}
        if((texw&&(rc=vks_texture_create(r,&mp,pack,texw,texh))) ||
           (rc=vks_create_vertex_buffer(&mp)))goto fail;
    }
    struct vkres vr={.dev=r->dev,.texlayout=descriptor_layout?native_descriptor_layout:r->texlayout,.vsmod=native_vs,.fsmod=native_fs};
    rc=vks_graphics_pipeline_modules(&vk_session.v,&vr,vk_session.images.pass,vk_session.pt.fb_w,vk_session.pt.fb_h,
        vertex,vertex_bytes,fragment,fragment_bytes,state);
    if(rc)goto fail; /* uncertainty retires the pinned host, including partially made handles */
    if(!native_vs && (vks_dc_simple("vkDestroyShaderModule",3,(uint64_t[]){r->dev,vr.vsmod,0},false) ||
       vks_dc_simple("vkDestroyShaderModule",3,(uint64_t[]){r->dev,vr.fsmod,0},false))) {rc=GPU_ERR_DRM;goto fail;}
    *slot=(struct vks_pipeline_variant){.token=t,.pipeline=vr.pipeline,.layout=vr.layout,.topology=state->topology,.descriptor_layout=descriptor_layout,.required_uniforms=uniform_mask};
    vk_session.pipeline_token=t;*pipeline=t;return GPU_OK;
fail:
    vk_session_fail(rc);return rc;
}

static int vks_pipeline_admit_modules(int owner,int64_t token,const uint32_t *vertex,uint32_t vertex_bytes,bool validate,
    const uint32_t *fragment,uint32_t fragment_bytes,uint32_t texw,uint32_t texh,const rmi_vk_pipeline_state_t *state,int64_t *pipeline) {
    if(!pipeline || !vks_pipeline_state_valid(state))return GPU_ERR_PARAM;
    int rc=vks_enter(owner,token);if(rc)return rc;
    if(vk_session.phase!=VKS_FREE){gpu_vk_session_leave();return GPU_ERR_STATE;}
    if(validate) {
        if(!vks_spirv_policy(vertex,vertex_bytes/4,0,false) || !vks_spirv_policy(fragment,fragment_bytes/4,4,texw!=0)) {
            gpu_vk_session_leave();return GPU_ERR_UNSUPPORTED;
        }
        if((rc=vks_spirv_validate_host(vertex,vertex_bytes)) || (rc=vks_spirv_validate_host(fragment,fragment_bytes))) {
            if(rc!=GPU_ERR_PARAM) gpu_vk_session_poison();
            gpu_vk_session_leave();return rc;
        }
    }
    rc=vks_variant_build_locked(vertex,vertex_bytes,fragment,fragment_bytes,0,0,texw,texh,state,0,0,0,pipeline);
    gpu_vk_session_leave();return rc;
}
static int vks_pipeline_admit(int owner,int64_t token,const uint32_t *fragment,uint32_t fragment_bytes,uint32_t w,uint32_t h,int64_t *pipeline) {
    return vks_pipeline_admit_modules(owner,token,vk_vert_spv,sizeof(vk_vert_spv),false,fragment,fragment_bytes,w,h,&vks_default_state,pipeline);
}
int gpu_vk_pipeline_create_state(int owner,int64_t token,const void *vs,uint32_t vn,const void *fs,uint32_t fn,uint32_t w,uint32_t h,const void *state,uint32_t state_len,int64_t *pipeline) {
    if(owner<=0 || token<=0 || !pipeline || !vs || !fs || vn<20 || fn<20 || (vn|fn)%4 ||
        vn>VKS_SPV_MAX_WORDS*4 || fn>VKS_SPV_MAX_WORDS*4 || (!w!=!h) || w>VKS_TEXTURE_MAX || h>VKS_TEXTURE_MAX ||
        !state || state_len!=RMI_VK_PIPELINE_STATE_BYTES)return GPU_ERR_PARAM;
    rmi_vk_pipeline_state_t safe;memcpy(&safe,state,sizeof(safe));
    if(!vks_pipeline_state_valid(&safe))return GPU_ERR_PARAM;
    uint32_t *copy=kmalloc(vn+fn);if(!copy)return GPU_ERR_NOMEM;
    memcpy(copy,vs,vn);memcpy(copy+vn/4,fs,fn);
    int rc=vks_pipeline_admit_modules(owner,token,copy,vn,true,copy+vn/4,fn,w,h,&safe,pipeline);
    kfree(copy);return rc;
}
int gpu_vk_pipeline_create_spirv(int owner,int64_t token,const void *vs,uint32_t vn,const void *fs,uint32_t fn,uint32_t w,uint32_t h,int64_t *pipeline) {
    return gpu_vk_pipeline_create_state(owner,token,vs,vn,fs,fn,w,h,&vks_default_state,sizeof(vks_default_state),pipeline);
}
int gpu_vk_variant_from_modules(int owner,int64_t token,int64_t vs,int64_t fs,uint32_t w,uint32_t h,const void *state,uint32_t state_len,int64_t *pipeline) {
    if(!pipeline||!state||state_len!=RMI_VK_PIPELINE_STATE_BYTES||(!w!=!h)||w>VKS_TEXTURE_MAX||h>VKS_TEXTURE_MAX)return GPU_ERR_PARAM;
    rmi_vk_pipeline_state_t safe;memcpy(&safe,state,sizeof(safe));
    if(!vks_pipeline_state_valid(&safe))return GPU_ERR_PARAM;
    int rc=vks_enter(owner,token);if(rc)return rc;
    uint64_t v=0,f=0;
    if(vk_session.phase!=VKS_FREE || !vks_module_get_locked(vs,0,false,&v) || !vks_module_get_locked(fs,4,w!=0,&f))
        rc=GPU_ERR_STATE;
    else rc=vks_variant_build_locked(NULL,0,NULL,0,v,f,w,h,&safe,0,0,0,pipeline);
    gpu_vk_session_leave();return rc;
}
int gpu_vk_variant_uniform(int owner,int64_t token,int64_t vs,int64_t fs,int64_t descriptor_layout,
                           const void *state,uint32_t len,int64_t *pipeline) {
    if(!pipeline || !state || len!=RMI_VK_PIPELINE_STATE_BYTES || descriptor_layout<=0)return GPU_ERR_PARAM;
    rmi_vk_pipeline_state_t safe;memcpy(&safe,state,sizeof(safe));
    if(!vks_pipeline_state_valid(&safe))return GPU_ERR_PARAM;
    int rc=vks_enter(owner,token);if(rc)return rc;
    uint64_t v=0,f=0,layout=0;
    uint32_t vert=0,frag=0,bindings=0,visible_v=0,visible_f=0;
    struct gpu_vk_session_view view=vks_locked_view();
    if(vk_session.phase!=VKS_FREE || !vks_module_get_interface_locked(vs,0,false,&v,&vert) ||
       !vks_module_get_interface_locked(fs,4,false,&f,&frag))rc=GPU_ERR_STATE;
    else if(gpu_vk_descriptor_layout_ref_locked(&view,descriptor_layout,&layout,&bindings,&visible_v,&visible_f))rc=GPU_ERR_PARAM;
    else {
        if((vert&~visible_v)||(frag&~visible_f)||((vert|frag)&~bindings))rc=GPU_ERR_PARAM;
        else rc=vks_variant_build_locked(NULL,0,NULL,0,v,f,0,0,&safe,layout,descriptor_layout,vert|frag,pipeline);
        if(rc && vk_session.token==token)gpu_vk_descriptor_layout_unref_locked(&view,descriptor_layout);
    }
    gpu_vk_session_leave();return rc;
}
int gpu_vk_pipeline_destroy(int owner,int64_t token,int64_t pipeline) {
    int rc=vks_enter(owner,token);if(rc)return rc;
    struct vks_pipeline_variant *p=vks_pipeline_find(pipeline);
    if(vk_session.phase!=VKS_FREE || !p)rc=GPU_ERR_STATE;
    else if(vks_dc_simple("vkDestroyPipeline",3,(uint64_t[]){vk_session.r.dev,p->pipeline,0},false) ||
       vks_dc_simple("vkDestroyPipelineLayout",3,(uint64_t[]){vk_session.r.dev,p->layout,0},false))
        rc=vk_session_fail(GPU_ERR_DRM);
    else {
        struct gpu_vk_session_view view=vks_locked_view();
        if(p->descriptor_layout)gpu_vk_descriptor_layout_unref_locked(&view,p->descriptor_layout);
        memset(p,0,sizeof(*p));vk_session.pipeline_token=0;vk_session.bound_pipeline=0;
        for(unsigned i=0;i<RMI_VK_PIPELINE_MAX_VARIANTS;++i)if(vk_session.variants[i].token)
            vk_session.pipeline_token=vk_session.variants[i].token;
    }
    gpu_vk_session_leave();return rc;
}
int gpu_vk_pipeline_create(int owner,int64_t token,int program,int64_t *pipeline) {
    if(program!=1||!pipeline)return GPU_ERR_PARAM;
    return vks_pipeline_admit(owner,token,vk_frag_spv,sizeof(vk_frag_spv),0,0,pipeline);
}
int gpu_vk_pipeline_create_ir(int owner,int64_t token,const void *ir,uint32_t len,int64_t *pipeline) {
    if(owner<=0||token<=0||!pipeline||!gpu_vk_frag_validate(ir,len))return GPU_ERR_PARAM;
    uint32_t *spv=kmalloc(GPU_VK_FRAG_SPV_MAX_WORDS*4u);if(!spv)return GPU_ERR_NOMEM;
    size_t words=0;int rc=GPU_ERR_PARAM;
    if(gpu_vk_frag_compile(ir,len,spv,GPU_VK_FRAG_SPV_MAX_WORDS,&words))
        rc=vks_pipeline_admit(owner,token,spv,(uint32_t)(words*4u),0,0,pipeline);
    kfree(spv);return rc;
}

int gpu_vk_pipeline_create_texture(int owner,int64_t token,uint32_t width,uint32_t height,int64_t *pipeline) {
    if(!width||!height||width>VKS_TEXTURE_MAX||height>VKS_TEXTURE_MAX)return GPU_ERR_PARAM;
    return vks_pipeline_admit(owner,token,vk_sampled_frag_spv,sizeof(vk_sampled_frag_spv),width,height,pipeline);
}
static int vks_texture_barrier(uint64_t image,uint32_t old,uint32_t new_layout,uint32_t srcacc,uint32_t dstacc,uint32_t srcstage,uint32_t dststage) {
    VkImageMemoryBarrier bar={.sType=VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,.oldLayout=old,.newLayout=new_layout,
        .srcAccessMask=srcacc,.dstAccessMask=dstacc,.srcQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED,.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED,
        .image=image,.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1}};
    struct mesa_dc *d=mesa_dc_new();if(!d)return GPU_ERR_NOMEM;
    uint32_t b=mesa_dc_in(d,&bar,sizeof(bar));
    if(mesa_dc_call(d,"vkCmdPipelineBarrier",10,(uint64_t[]){vk_session.r.cmdbuf,srcstage,dststage,0,0,0,0,0,1,b},1u<<9,0)<0){mesa_dc_free(d);return GPU_ERR_NOMEM;}
    return vks_dc_done(d,false,NULL,0);
}
int gpu_vk_cmd_upload_texture(int owner,int64_t token,int64_t cmd,const void *p,uint32_t len) {
    if(!p||!len)return GPU_ERR_PARAM;
    int rc=vks_enter(owner,token);if(rc)return rc;
    struct vkres *r=&vk_session.r;
    if(!vks_recording(cmd)||!r->teximage||len!=r->texwidth*r->texheight*4u){gpu_vk_session_leave();return GPU_ERR_STATE;}
    /* The upload region belongs to the private vertex/index/staging buffer.
     * Order against earlier copies even if the caller uploads repeatedly. */
    VkBufferMemoryBarrier bar={.sType=VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER,.srcAccessMask=VK_ACCESS_TRANSFER_READ_BIT,
        .dstAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT,.srcQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED,.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED,
        .buffer=r->vbuf,.offset=VKS_TEXTURE_OFFSET,.size=len};
    struct mesa_dc *d=mesa_dc_new();if(!d){rc=GPU_ERR_NOMEM;goto fail;}
    uint32_t b=mesa_dc_in(d,&bar,sizeof(bar));
    if(mesa_dc_call(d,"vkCmdPipelineBarrier",10,(uint64_t[]){r->cmdbuf,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,0,0,0,1,b,0,0},1u<<7,0)<0){mesa_dc_free(d);rc=GPU_ERR_NOMEM;goto fail;}
    if((rc=vks_dc_done(d,false,NULL,0)))goto fail;
    d=mesa_dc_new();if(!d){rc=GPU_ERR_NOMEM;goto fail;}
    b=mesa_dc_in(d,p,len);
    if(mesa_dc_call(d,"vkCmdUpdateBuffer",5,(uint64_t[]){r->cmdbuf,r->vbuf,VKS_TEXTURE_OFFSET,len,b},16,0)<0){mesa_dc_free(d);rc=GPU_ERR_NOMEM;goto fail;}
    if((rc=vks_dc_done(d,false,NULL,0)))goto fail;
    bar.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;bar.dstAccessMask=VK_ACCESS_TRANSFER_READ_BIT;
    d=mesa_dc_new();if(!d){rc=GPU_ERR_NOMEM;goto fail;}
    b=mesa_dc_in(d,&bar,sizeof(bar));
    if(mesa_dc_call(d,"vkCmdPipelineBarrier",10,(uint64_t[]){r->cmdbuf,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,0,0,0,1,b,0,0},1u<<7,0)<0){mesa_dc_free(d);rc=GPU_ERR_NOMEM;goto fail;}
    if((rc=vks_dc_done(d,false,NULL,0)))goto fail;
    rc=vks_texture_barrier(r->teximage,r->texready?VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL:VK_IMAGE_LAYOUT_UNDEFINED,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
        r->texready?VK_ACCESS_SHADER_READ_BIT:0,VK_ACCESS_TRANSFER_WRITE_BIT,r->texready?VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT:VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT);
    if(rc)goto fail;
    VkBufferImageCopy copy={.bufferOffset=VKS_TEXTURE_OFFSET,.imageSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1},.imageExtent={r->texwidth,r->texheight,1}};
    d=mesa_dc_new();if(!d){rc=GPU_ERR_NOMEM;goto fail;}
    b=mesa_dc_in(d,&copy,sizeof(copy));
    if(mesa_dc_call(d,"vkCmdCopyBufferToImage",6,(uint64_t[]){r->cmdbuf,r->vbuf,r->teximage,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,1,b},32,0)<0){mesa_dc_free(d);rc=GPU_ERR_NOMEM;goto fail;}
    if((rc=vks_dc_done(d,false,NULL,0)))goto fail;
    rc=vks_texture_barrier(r->teximage,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,VK_ACCESS_TRANSFER_WRITE_BIT,VK_ACCESS_SHADER_READ_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
    if(rc)goto fail;
    r->texready=true;gpu_vk_session_leave();return GPU_OK;
fail:
    vk_session_fail(rc);gpu_vk_session_leave();return rc;
}

static bool vks_floats(const void *p,uint32_t n) {
    /* Binary32 finite, with bounded absolute magnitude (65536). Reject NaN
     * and Inf without ever treating an address supplied by the app as host memory. */
    if(!p||n%4)return false;
    for(uint32_t i=0;i<n;i+=4){uint32_t x;memcpy(&x,(const uint8_t*)p+i,4);if((x&0x7fffffffu)>0x47800000u)return false;}
    return true;
}
int gpu_vk_cmd_upload_vertices(int owner,int64_t token,int64_t cmd,const void *p,uint32_t len) {
    if(!len||len%24||len>GPU_VK_SURFACE_MAX_VERTICES*24u||!vks_floats(p,len))return GPU_ERR_PARAM;
    int rc=vks_enter(owner,token);if(rc)return rc;
    if(!vks_recording(cmd)||!vk_session.pipeline_token||vk_session.vertices){gpu_vk_session_leave();return GPU_ERR_STATE;}
    struct mesa_dc *d=mesa_dc_new();if(!d){rc=GPU_ERR_NOMEM;goto fail;}
    uint32_t b=mesa_dc_in(d,p,len);
    if(mesa_dc_call(d,"vkCmdUpdateBuffer",5,(uint64_t[]){vk_session.r.cmdbuf,vk_session.r.vbuf,0,len,b},16,0)<0){mesa_dc_free(d);rc=GPU_ERR_NOMEM;goto fail;}
    if((rc=vks_dc_done(d,false,NULL,0)))goto fail;
    struct VkBufferMemoryBarrier bar={.sType=VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER,
        .srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT,.dstAccessMask=VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT,
        .srcQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED,.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED,
        .buffer=vk_session.r.vbuf,.size=len};
    d=mesa_dc_new();if(!d){rc=GPU_ERR_NOMEM;goto fail;}
    b=mesa_dc_in(d,&bar,sizeof(bar));
    if(mesa_dc_call(d,"vkCmdPipelineBarrier",10,(uint64_t[]){vk_session.r.cmdbuf,VK_PIPELINE_STAGE_TRANSFER_BIT,
        VK_PIPELINE_STAGE_VERTEX_INPUT_BIT,0,0,0,1,b,0,0},1u<<7,0)<0){mesa_dc_free(d);rc=GPU_ERR_NOMEM;goto fail;}
    if((rc=vks_dc_done(d,false,NULL,0)))goto fail;
    vk_session.vertices=len/24;gpu_vk_session_leave();return GPU_OK;
fail:
    vk_session_fail(rc);gpu_vk_session_leave();return rc;
}

int gpu_vk_cmd_upload_indices(int owner,int64_t token,int64_t cmd,uint32_t type,const void *p,uint32_t len) {
    uint32_t stride=type==VK_INDEX_TYPE_UINT16?2:type==VK_INDEX_TYPE_UINT32?4:0;
    if(!stride||!p||!len||len%stride||len/stride>GPU_VK_SURFACE_MAX_INDICES)return GPU_ERR_PARAM;
    int rc=vks_enter(owner,token);if(rc)return rc;
    if(!vks_recording(cmd)||!vk_session.pipeline_token||vk_session.index_count){gpu_vk_session_leave();return GPU_ERR_STATE;}
    /* vkCmdUpdateBuffer requires a multiple of four bytes. Store any tail
     * as zero padding, and retain the decoded index values for draw checks. */
    uint32_t padded=(len+3u)&~3u;
    uint8_t *copy=kmalloc(padded);if(!copy){gpu_vk_session_leave();return GPU_ERR_NOMEM;}
    memset(copy,0,padded);memcpy(copy,p,len);
    for(uint32_t i=0;i<len/stride;++i){uint32_t x=0;memcpy(&x,copy+i*stride,stride);vk_session.indices[i]=x;}
    struct mesa_dc *d=mesa_dc_new();if(!d){kfree(copy);rc=GPU_ERR_NOMEM;goto fail;}
    uint32_t b=mesa_dc_in(d,copy,padded);kfree(copy);
    if(mesa_dc_call(d,"vkCmdUpdateBuffer",5,(uint64_t[]){vk_session.r.cmdbuf,vk_session.r.vbuf,VKS_INDEX_OFFSET,padded,b},16,0)<0){mesa_dc_free(d);rc=GPU_ERR_NOMEM;goto fail;}
    if((rc=vks_dc_done(d,false,NULL,0)))goto fail;
    VkBufferMemoryBarrier bar={.sType=VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER,
        .srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT,.dstAccessMask=VK_ACCESS_INDEX_READ_BIT,
        .srcQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED,.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED,
        .buffer=vk_session.r.vbuf,.offset=VKS_INDEX_OFFSET,.size=padded};
    d=mesa_dc_new();if(!d){rc=GPU_ERR_NOMEM;goto fail;}
    b=mesa_dc_in(d,&bar,sizeof(bar));
    if(mesa_dc_call(d,"vkCmdPipelineBarrier",10,(uint64_t[]){vk_session.r.cmdbuf,VK_PIPELINE_STAGE_TRANSFER_BIT,
        VK_PIPELINE_STAGE_VERTEX_INPUT_BIT,0,0,0,1,b,0,0},1u<<7,0)<0){mesa_dc_free(d);rc=GPU_ERR_NOMEM;goto fail;}
    if((rc=vks_dc_done(d,false,NULL,0)))goto fail;
    rc=vks_dc_simple("vkCmdBindIndexBuffer",4,(uint64_t[]){vk_session.r.cmdbuf,vk_session.r.vbuf,VKS_INDEX_OFFSET,type},false);
    if(rc)goto fail;
    vk_session.index_count=len/stride;vk_session.index_type=type;
    gpu_vk_session_leave();return GPU_OK;
fail:
    vk_session_fail(rc);gpu_vk_session_leave();return rc;
}

static int vks_bind_pipeline_locked(const struct vks_pipeline_variant *p) {
    int rc=vks_dc_simple("vkCmdBindPipeline",3,(uint64_t[]){vk_session.r.cmdbuf,VK_PIPELINE_BIND_POINT_GRAPHICS,p->pipeline},false);
    if(rc)return rc;
    if(!p->descriptor_layout && vk_session.r.texset){
        struct mesa_dc *d=mesa_dc_new();if(!d)return GPU_ERR_NOMEM;
        uint32_t set=mesa_dc_in(d,&vk_session.r.texset,8);
        if(mesa_dc_call(d,"vkCmdBindDescriptorSets",8,(uint64_t[]){vk_session.r.cmdbuf,VK_PIPELINE_BIND_POINT_GRAPHICS,p->layout,0,1,set,0,0},32,0)<0){mesa_dc_free(d);return GPU_ERR_NOMEM;}
        if((rc=vks_dc_done(d,false,NULL,0)))return rc;
    }
    vk_session.bound_pipeline=p->token;vk_session.bound_set=0;return GPU_OK;
}
int gpu_vk_cmd_bind_pipeline(int owner,int64_t token,int64_t cmd,int64_t pipeline) {
    int rc=vks_enter(owner,token);if(rc)return rc;
    struct vks_pipeline_variant *p=vks_pipeline_find(pipeline);
    if(vk_session.phase!=VKS_RENDERING||cmd<=0||cmd!=vk_session.cmd_token||!p)
        rc=GPU_ERR_STATE;
    else if((rc=vks_bind_pipeline_locked(p)))vk_session_fail(rc);
    gpu_vk_session_leave();return rc;
}
int gpu_vk_cmd_bind_set(int owner,int64_t token,int64_t cmd,int64_t pipeline,int64_t set,int64_t public_layout) {
    int rc=vks_enter(owner,token);if(rc)return rc;
    struct vks_pipeline_variant *p=vks_pipeline_find(pipeline);
    if(vk_session.phase!=VKS_RENDERING || cmd<=0 || cmd!=vk_session.cmd_token || !p ||
       vk_session.bound_pipeline!=pipeline || !p->descriptor_layout || set<=0 ||
       (public_layout && !vks_public_layout_matches_locked(public_layout,p->descriptor_layout))) {
        gpu_vk_session_leave();return GPU_ERR_STATE;
    }
    unsigned i=0;
    while(i<vk_session.retained_count && vk_session.retained_sets[i]!=set)i++;
    bool seen=i<vk_session.retained_count;
    if(!seen && i==sizeof(vk_session.retained_sets)/sizeof(vk_session.retained_sets[0])){
        gpu_vk_session_leave();return GPU_ERR_BUSY;
    }
    struct gpu_vk_session_view view=vks_locked_view();uint32_t mask=0;uint64_t native=0;
    if(gpu_vk_descriptor_set_ref_locked(&view,set,p->descriptor_layout,&native,&mask)){
        gpu_vk_session_leave();return GPU_ERR_PARAM;
    }
    if(p->required_uniforms&~mask){gpu_vk_descriptor_set_unref_locked(&view,set);gpu_vk_session_leave();return GPU_ERR_PARAM;}
    if(seen)gpu_vk_descriptor_set_unref_locked(&view,set);
    else vk_session.retained_sets[vk_session.retained_count++]=set;
    struct mesa_dc *d=mesa_dc_new();
    if(!d)rc=GPU_ERR_NOMEM;
    else {
        uint32_t root=mesa_dc_in(d,&native,sizeof(native));
        if(mesa_dc_call(d,"vkCmdBindDescriptorSets",8,(uint64_t[]){vk_session.r.cmdbuf,VK_PIPELINE_BIND_POINT_GRAPHICS,
            p->layout,0,1,root,0,0},32,0)<0){mesa_dc_free(d);rc=GPU_ERR_NOMEM;}
        else rc=vks_dc_done(d,false,NULL,0);
    }
    if(rc)vk_session_fail(rc);else vk_session.bound_set=set;
    gpu_vk_session_leave();return rc;
}
int gpu_vk_cmd_render_begin(int owner,int64_t token,int64_t cmd,int64_t pipeline,uint32_t rgba) {
    int rc=vks_enter(owner,token);if(rc)return rc;
    struct vks_pipeline_variant *p=vks_pipeline_find(pipeline);
    if(!vks_recording(cmd)||!p||!vk_session.vertices||(!p->descriptor_layout&&vk_session.r.teximage&&!vk_session.r.texready)){gpu_vk_session_leave();return GPU_ERR_STATE;}
    if((rc=vks_off_barrier(NULL,vk_session.images.image[vk_session.current])))goto fail;
    /* VkClearValue union is 16 bytes, depth+stencil occupies the first 8. */
    struct {float color[4];float depth;uint32_t stencil,pad[2];} clear={
        .color={(float)(rgba>>24)/255.f,(float)((rgba>>16)&255)/255.f,(float)((rgba>>8)&255)/255.f,(float)(rgba&255)/255.f},
        .depth=1.f};
    struct VkRenderPassBeginInfo info={.sType=VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,
        .renderPass=vk_session.images.pass,.framebuffer=vk_session.images.fb[vk_session.current],
        .renderArea={.extent={vk_session.pt.fb_w,vk_session.pt.fb_h}},.clearValueCount=2};
    struct mesa_dc *d=mesa_dc_new();if(!d){rc=GPU_ERR_NOMEM;goto fail;}
    uint32_t co=mesa_dc_in(d,&clear,sizeof(clear)),io=mesa_dc_in(d,&info,sizeof(info));
    mesa_dc_fix(d,io+offsetof(struct VkRenderPassBeginInfo,pClearValues),co);
    if(mesa_dc_call(d,"vkCmdBeginRenderPass",3,(uint64_t[]){vk_session.r.cmdbuf,io,0},2,0)<0){mesa_dc_free(d);rc=GPU_ERR_NOMEM;goto fail;}
    if((rc=vks_dc_done(d,false,NULL,0)))goto fail;
    rc=vks_bind_pipeline_locked(p);
    if(rc)goto fail;
    d=mesa_dc_new();if(!d){rc=GPU_ERR_NOMEM;goto fail;}
    uint64_t off=0;uint32_t b=mesa_dc_in(d,&vk_session.r.vbuf,8),o=mesa_dc_in(d,&off,8);
    if(mesa_dc_call(d,"vkCmdBindVertexBuffers",5,(uint64_t[]){vk_session.r.cmdbuf,0,1,b,o},24,0)<0){mesa_dc_free(d);rc=GPU_ERR_NOMEM;goto fail;}
    if((rc=vks_dc_done(d,false,NULL,0)))goto fail;
    vk_session.phase=VKS_RENDERING;gpu_vk_session_leave();return GPU_OK;
fail:
    vk_session_fail(rc);gpu_vk_session_leave();return rc;
}
static int vks_draw(int owner,int64_t token,int64_t cmd,int64_t pipeline,uint32_t first,uint32_t count,int32_t offset,uint32_t instances,uint32_t first_instance,const void *matrix,uint32_t len,bool indexed) {
    if(len!=64||!vks_floats(matrix,len)||!count||!instances||instances>GPU_VK_SURFACE_MAX_INSTANCES||first_instance>UINT32_MAX-(instances-1))return GPU_ERR_PARAM;
    int rc=vks_enter(owner,token);if(rc)return rc;
    uint32_t limit=indexed?vk_session.index_count:vk_session.vertices;
    struct vks_pipeline_variant *p=vks_pipeline_find(pipeline);
    if(vk_session.phase!=VKS_RENDERING||cmd<=0||cmd!=vk_session.cmd_token||!p||pipeline!=vk_session.bound_pipeline||(p->required_uniforms&&!vk_session.bound_set)||
        first>=limit||count>limit-first){gpu_vk_session_leave();return GPU_ERR_STATE;}
    if((p->topology==VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST && count%3) ||
       (p->topology==VK_PRIMITIVE_TOPOLOGY_LINE_LIST && count%2) ||
       (p->topology==VK_PRIMITIVE_TOPOLOGY_LINE_STRIP && count<2) ||
       ((p->topology==VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP || p->topology==VK_PRIMITIVE_TOPOLOGY_TRIANGLE_FAN) && count<3)) {
        gpu_vk_session_leave();return GPU_ERR_PARAM;
    }
    if(indexed)for(uint32_t i=first;i<first+count;++i){
        int64_t vertex=(int64_t)vk_session.indices[i]+offset;
        if(vertex<0||vertex>=vk_session.vertices){gpu_vk_session_leave();return GPU_ERR_PARAM;}
    }
    struct mesa_dc *d=mesa_dc_new();if(!d){rc=GPU_ERR_NOMEM;goto fail;}
    uint32_t m=mesa_dc_in(d,matrix,64);
    if(mesa_dc_call(d,"vkCmdPushConstants",6,(uint64_t[]){vk_session.r.cmdbuf,p->layout,VK_SHADER_STAGE_VERTEX_BIT,0,64,m},32,0)<0){mesa_dc_free(d);rc=GPU_ERR_NOMEM;goto fail;}
    if((rc=vks_dc_done(d,false,NULL,0)))goto fail;
    if(indexed)rc=vks_dc_simple("vkCmdDrawIndexed",6,(uint64_t[]){vk_session.r.cmdbuf,count,instances,first,(uint32_t)offset,first_instance},false);
    else rc=vks_dc_simple("vkCmdDraw",5,(uint64_t[]){vk_session.r.cmdbuf,count,instances,first,first_instance},false);
    if(rc)goto fail;
    gpu_vk_session_leave();return GPU_OK;
fail:
    vk_session_fail(rc);gpu_vk_session_leave();return rc;
}
int gpu_vk_cmd_draw(int owner,int64_t token,int64_t cmd,int64_t pipeline,uint32_t first,uint32_t count,const void *matrix,uint32_t len) {
    return vks_draw(owner,token,cmd,pipeline,first,count,0,1,0,matrix,len,false);
}
int gpu_vk_cmd_draw_instanced(int owner,int64_t token,int64_t cmd,int64_t pipeline,uint32_t first,uint32_t count,uint32_t instances,uint32_t first_instance,const void *matrix,uint32_t len) {
    return vks_draw(owner,token,cmd,pipeline,first,count,0,instances,first_instance,matrix,len,false);
}
int gpu_vk_cmd_draw_indexed(int owner,int64_t token,int64_t cmd,int64_t pipeline,uint32_t first,uint32_t count,int32_t offset,uint32_t instances,uint32_t first_instance,const void *matrix,uint32_t len) {
    return vks_draw(owner,token,cmd,pipeline,first,count,offset,instances,first_instance,matrix,len,true);
}
int gpu_vk_cmd_render_end(int owner,int64_t token,int64_t cmd) {
    int rc=vks_enter(owner,token);if(rc)return rc;
    if(vk_session.phase!=VKS_RENDERING||cmd<=0||cmd!=vk_session.cmd_token){gpu_vk_session_leave();return GPU_ERR_STATE;}
    rc=vks_dc_simple("vkCmdEndRenderPass",1,&vk_session.r.cmdbuf,false);
    if(rc)vk_session_fail(rc);
    else {vk_session.phase=VKS_RECORDING;vk_session.target_filled=true;vk_session.bound_pipeline=0;}
    gpu_vk_session_leave();return rc;
}
