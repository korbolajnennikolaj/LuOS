/* SPDX-License-Identifier: MIT
 * Admitted descriptor-free built-in SPIR-V, copied from the tested demo
 * recipe. App controls geometry, matrix, clear color and draw ranges, not
 * arbitrary shader bytecode or foreign resource references.
 */
#include "drivers/GPU/gpu_vk_frag_ir.h"
static int vks_graphics_pipeline_fragment(struct vks *v,struct vkres *r,uint64_t pass,uint32_t width,uint32_t height,
    const uint32_t *fragment,uint32_t fragment_bytes) {
    if(!fragment||!fragment_bytes||fragment_bytes%4||fragment_bytes>GPU_VK_FRAG_SPV_MAX_WORDS*4u)return GPU_ERR_PARAM;
    int rc=0;uint8_t *pkbuf=kmalloc(GPU_BATCH_PAYLOAD);struct vkp pk;
    if(!pkbuf)return GPU_ERR_NOMEM;
    if (!rc) {
        vkp_init(&pk, pkbuf, GPU_BATCH_PAYLOAD);
        uint32_t smci_off;
        VkShaderModuleCreateInfo *smci = vkp_alloc(&pk, VK_S_VKSHADERMODULECREATEINFO,
                                                      sizeof(VkShaderModuleCreateInfo), &smci_off);
        smci->sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
        smci->codeSize = sizeof(vk_vert_spv);
        smci->pCode = (const void *)(uint64_t)vkp_put(&pk, vk_vert_spv, sizeof(vk_vert_spv));
        uint32_t slen = vkp_finish(&pk);
        if (vks_one(v, GPU_CMD_VK_CREATE_SHADER_MODULE, 3, (uint64_t[]){r->dev, smci_off, 0xFFFE}, pkbuf, slen, 16))
            rc = 1;
        else
            { int32_t result=-1;memcpy(&result,v->rbuf+8,4);
              r->vsmod=vks_r64(v);if(v->rlen!=16 || result || !r->vsmod)rc=1; }
    }
    if (!rc) {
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
        ias->topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;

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
        rss->cullMode = VK_CULL_MODE_NONE;
        rss->frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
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
        cba->blendEnable = 0;
        cba->colorWriteMask = 0xF;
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
        dss->depthTestEnable = 1;
        dss->depthWriteEnable = 1;
        dss->depthCompareOp = VK_COMPARE_OP_LESS;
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
    return vks_graphics_pipeline_fragment(v,r,pass,width,height,vk_frag_spv,sizeof(vk_frag_spv));
}

static int vks_create_vertex_buffer(const VkPhysicalDeviceMemoryProperties *mp) {
    struct vkres *r=&vk_session.r;
    VkBufferCreateInfo info={.sType=VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
        .size=GPU_VK_SURFACE_MAX_VERTICES*24u,.usage=VK_BUFFER_USAGE_TRANSFER_DST_BIT|VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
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

static int vks_pipeline_admit(int owner,int64_t token,const uint32_t *fragment,uint32_t fragment_bytes,int64_t *pipeline) {
    if(!pipeline)return GPU_ERR_PARAM;
    int rc=vks_enter(owner,token);if(rc)return rc;
    if(vk_session.phase!=VKS_FREE||vk_session.pipeline_token){gpu_vk_session_leave();return GPU_ERR_STATE;}
    int64_t t=vk_token();if(!t){gpu_vk_session_leave();return GPU_ERR_OVERFLOW;}
    VkPhysicalDeviceMemoryProperties mp;
    if((rc=vks_get_memprops(&mp)))goto fail;
    struct vkres *r=&vk_session.r;uint8_t pack[GPU_BATCH_PAYLOAD];
    if(vk_make_image(&vk_session.v,pack,sizeof(pack),r->dev,&mp,vk_session.pt.fb_w,vk_session.pt.fb_h,
        VKKMV_DEPTH_FORMAT,VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT,VK_IMAGE_ASPECT_DEPTH_BIT,
        &r->dimage,&r->dmem,&r->dview)) {rc=GPU_ERR_DRM;goto fail;}
    if(vkz_pass_fbs(&vk_session.v,pack,sizeof(pack),r->dev,r->dview,&vk_session.images)){rc=GPU_ERR_DRM;goto fail;}
    if((rc=vks_create_vertex_buffer(&mp)) ||
       (rc=vks_graphics_pipeline_fragment(&vk_session.v,r,vk_session.images.pass,vk_session.pt.fb_w,vk_session.pt.fb_h,fragment,fragment_bytes)))goto fail;
    vk_session.pipeline_token=t;*pipeline=t;gpu_vk_session_leave();return GPU_OK;
fail:
    vk_session_fail(rc);gpu_vk_session_leave();return rc;
}

int gpu_vk_pipeline_create(int owner,int64_t token,int program,int64_t *pipeline) {
    if(program!=1||!pipeline)return GPU_ERR_PARAM;
    return vks_pipeline_admit(owner,token,vk_frag_spv,sizeof(vk_frag_spv),pipeline);
}
int gpu_vk_pipeline_create_ir(int owner,int64_t token,const void *ir,uint32_t len,int64_t *pipeline) {
    if(owner<=0||token<=0||!pipeline||!gpu_vk_frag_validate(ir,len))return GPU_ERR_PARAM;
    uint32_t *spv=kmalloc(GPU_VK_FRAG_SPV_MAX_WORDS*4u);if(!spv)return GPU_ERR_NOMEM;
    size_t words=0;int rc=GPU_ERR_PARAM;
    if(gpu_vk_frag_compile(ir,len,spv,GPU_VK_FRAG_SPV_MAX_WORDS,&words))
        rc=vks_pipeline_admit(owner,token,spv,(uint32_t)(words*4u),pipeline);
    kfree(spv);return rc;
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

int gpu_vk_cmd_render_begin(int owner,int64_t token,int64_t cmd,int64_t pipeline,uint32_t rgba) {
    int rc=vks_enter(owner,token);if(rc)return rc;
    if(!vks_recording(cmd)||pipeline<=0||pipeline!=vk_session.pipeline_token||!vk_session.vertices){gpu_vk_session_leave();return GPU_ERR_STATE;}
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
    rc=vks_dc_simple("vkCmdBindPipeline",3,(uint64_t[]){vk_session.r.cmdbuf,VK_PIPELINE_BIND_POINT_GRAPHICS,vk_session.r.pipeline},false);
    if(rc)goto fail;
    d=mesa_dc_new();if(!d){rc=GPU_ERR_NOMEM;goto fail;}
    uint64_t off=0;uint32_t b=mesa_dc_in(d,&vk_session.r.vbuf,8),o=mesa_dc_in(d,&off,8);
    if(mesa_dc_call(d,"vkCmdBindVertexBuffers",5,(uint64_t[]){vk_session.r.cmdbuf,0,1,b,o},24,0)<0){mesa_dc_free(d);rc=GPU_ERR_NOMEM;goto fail;}
    if((rc=vks_dc_done(d,false,NULL,0)))goto fail;
    vk_session.phase=VKS_RENDERING;gpu_vk_session_leave();return GPU_OK;
fail:
    vk_session_fail(rc);gpu_vk_session_leave();return rc;
}
int gpu_vk_cmd_draw(int owner,int64_t token,int64_t cmd,int64_t pipeline,uint32_t first,uint32_t count,const void *matrix,uint32_t len) {
    if(len!=64||!vks_floats(matrix,len)||!count||count%3)return GPU_ERR_PARAM;
    int rc=vks_enter(owner,token);if(rc)return rc;
    if(vk_session.phase!=VKS_RENDERING||cmd<=0||cmd!=vk_session.cmd_token||pipeline<=0||pipeline!=vk_session.pipeline_token||
        first>=vk_session.vertices||count>vk_session.vertices-first){gpu_vk_session_leave();return GPU_ERR_STATE;}
    struct mesa_dc *d=mesa_dc_new();if(!d){rc=GPU_ERR_NOMEM;goto fail;}
    uint32_t m=mesa_dc_in(d,matrix,64);
    if(mesa_dc_call(d,"vkCmdPushConstants",6,(uint64_t[]){vk_session.r.cmdbuf,vk_session.r.layout,VK_SHADER_STAGE_VERTEX_BIT,0,64,m},32,0)<0){mesa_dc_free(d);rc=GPU_ERR_NOMEM;goto fail;}
    if((rc=vks_dc_done(d,false,NULL,0)))goto fail;
    rc=vks_dc_simple("vkCmdDraw",5,(uint64_t[]){vk_session.r.cmdbuf,count,1,first,0},false);
    if(rc)goto fail;
    gpu_vk_session_leave();return GPU_OK;
fail:
    vk_session_fail(rc);gpu_vk_session_leave();return rc;
}
int gpu_vk_cmd_render_end(int owner,int64_t token,int64_t cmd) {
    int rc=vks_enter(owner,token);if(rc)return rc;
    if(vk_session.phase!=VKS_RENDERING||cmd<=0||cmd!=vk_session.cmd_token){gpu_vk_session_leave();return GPU_ERR_STATE;}
    rc=vks_dc_simple("vkCmdEndRenderPass",1,&vk_session.r.cmdbuf,false);
    if(rc)vk_session_fail(rc);
    else {vk_session.phase=VKS_RECORDING;vk_session.target_filled=true;}
    gpu_vk_session_leave();return rc;
}
