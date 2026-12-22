/* SPDX-License-Identifier: MIT
 * CPU Vulkan presentation. No external-memory, DRM or FOREIGN family is
 * negotiated on this path. Frame pixels remain private to the pinned host
 * and kernel. The published rectangles are tightly packed top-down BGRA8.
 */
static int vks_sw_images(uint8_t *pack,uint32_t cap,const VkPhysicalDeviceMemoryProperties *mp) {
    struct vkres *r=&vk_session.r;
    struct vkzc *z=&vk_session.images;
    z->w=vk_session.pt.fb_w;z->h=vk_session.pt.fb_h;
    uint64_t bytes=(uint64_t)z->w*z->h*4u;
    if (!bytes || bytes>MESA_PIX_MAX) return GPU_ERR_OVERFLOW;
    for (unsigned i=0;i<VKZ_BUFS;i++) {
        if (vk_make_image(&vk_session.v,pack,cap,r->dev,mp,z->w,z->h,VK_FORMAT_B8G8R8A8_UNORM,
            VK_IMAGE_USAGE_TRANSFER_SRC_BIT|VK_IMAGE_USAGE_TRANSFER_DST_BIT|VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT,
            VK_IMAGE_ASPECT_COLOR_BIT,&z->image[i],&z->mem[i],&z->view[i])) return GPU_ERR_DRM;
    }
    VkBufferCreateInfo bi={.sType=VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,.size=bytes,
        .usage=VK_BUFFER_USAGE_TRANSFER_DST_BIT,.sharingMode=VK_SHARING_MODE_EXCLUSIVE};
    int rc=vks_dc_create("vkCreateBuffer",r->dev,&bi,sizeof(bi),&vk_session.readback.buffer);
    if (rc) return rc;
    VkMemoryRequirements req={0};
    struct mesa_dc *d=mesa_dc_new();if (!d) return GPU_ERR_NOMEM;
    uint32_t o=mesa_dc_out(d,sizeof(req));
    if (mesa_dc_call(d,"vkGetBufferMemoryRequirements",3,(uint64_t[]){r->dev,vk_session.readback.buffer,o},4,0)<0) {
        mesa_dc_free(d);return GPU_ERR_NOMEM;
    }
    if ((rc=vks_dc_done(d,false,&req,sizeof(req)))) return rc;
    uint32_t flags=VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    uint32_t type=vk_pick_mem(mp,req.memoryTypeBits,flags,flags);
    if (type==UINT32_MAX || req.size<bytes) return GPU_ERR_UNSUPPORTED;
    VkMemoryAllocateInfo ai={.sType=VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,.allocationSize=req.size,.memoryTypeIndex=type};
    if ((rc=vks_dc_create("vkAllocateMemory",r->dev,&ai,sizeof(ai),&vk_session.readback.memory))) return rc;
    if ((rc=vks_dc_simple("vkBindBufferMemory",4,(uint64_t[]){r->dev,vk_session.readback.buffer,vk_session.readback.memory,0},true))) return rc;
    d=mesa_dc_new();if (!d) return GPU_ERR_NOMEM;
    o=mesa_dc_out(d,8);
    if (mesa_dc_call(d,"vkMapMemory",6,(uint64_t[]){r->dev,vk_session.readback.memory,0,bytes,0,o},32,0)<0) {
        mesa_dc_free(d);return GPU_ERR_NOMEM;
    }
    rc=vks_dc_done(d,true,&vk_session.readback.mapped,8);
    vk_session.readback.bytes=(uint32_t)bytes;
    return rc?rc:vk_session.readback.mapped?GPU_OK:GPU_ERR_DRM;
}
static int vks_sw_drop(uint64_t dev) {
    int r=0;
    if (vk_session.readback.mapped)
        r=vks_dc_simple("vkUnmapMemory",2,(uint64_t[]){dev,vk_session.readback.memory},false);
    if (!r) r=vks_dc_simple("vkDestroyBuffer",3,(uint64_t[]){dev,vk_session.readback.buffer,0},false);
    if (!r && vk_session.readback.memory)
        r=vks_dc_simple("vkFreeMemory",3,(uint64_t[]){dev,vk_session.readback.memory,0},false);
    return r;
}
static int vks_sw_record_copy(void) {
    uint64_t cmd=vk_session.r.cmdbuf,buf=vk_session.readback.buffer;
    VkBufferImageCopy copy={.imageSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1},
        .imageExtent={vk_session.pt.fb_w,vk_session.pt.fb_h,1}};
    VkBufferMemoryBarrier bar={.sType=VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER,
        .srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT,.dstAccessMask=VK_ACCESS_HOST_READ_BIT,
        .srcQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED,.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED,
        .buffer=buf,.size=vk_session.readback.bytes};
    struct mesa_dc *d=mesa_dc_new();if (!d) return GPU_ERR_NOMEM;
    uint32_t c=mesa_dc_in(d,&copy,sizeof(copy)),b=mesa_dc_in(d,&bar,sizeof(bar));
    if (mesa_dc_call(d,"vkCmdCopyImageToBuffer",6,(uint64_t[]){cmd,vk_session.images.image[vk_session.current],
            VK_IMAGE_LAYOUT_GENERAL,buf,1,c},1u<<5,0)<0 ||
        mesa_dc_call(d,"vkCmdPipelineBarrier",10,(uint64_t[]){cmd,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_HOST_BIT,
            0,0,0,1,b,0,0},1u<<7,0)<0) {mesa_dc_free(d);return GPU_ERR_NOMEM;}
    return vks_dc_done(d,false,NULL,0);
}
/* CPU ICD worker threads run under the Linux syscall translator. Poll the
 * real fence on the LuOS monotonic clock, yielding the vCPU between checks;
 * do not rely on the ICD's emulated timed futex wait. No return other than
 * VK_SUCCESS permits readback, reuse, or presentation of the image. */
static int vks_sw_wait_fence(uint64_t device,uint64_t fence) {
    const uint64_t budget=10000000000ULL;
    uint64_t start=sys_monotonic_ns();
    for (;;) {
        uint64_t elapsed=sys_monotonic_ns()-start;
        if(elapsed>=budget)return GPU_ERR_TIMEOUT;
        uint32_t ms=(uint32_t)((budget-elapsed+999999)/1000000);
        if(ms>VKS_FD_TIMEOUT)ms=VKS_FD_TIMEOUT;
        struct mesa_dc *d=mesa_dc_new();if(!d)return GPU_ERR_NOMEM;
        if(mesa_dc_call(d,"vkGetFenceStatus",2,(uint64_t[]){device,fence},0,0)<0){mesa_dc_free(d);return GPU_ERR_NOMEM;}
        uint64_t result=UINT64_MAX;int rc=mesa_dc_run(d,&result,1,NULL,0,ms);mesa_dc_free(d);
        if(rc)return rc;
        if((int32_t)result==0)return GPU_OK;
        if((int32_t)result!=1 /* VK_NOT_READY */)return GPU_ERR_DRM;
        scheduler_sleep_ms(2);
    }
}
static int vks_sw_show(void) {
    /* The only raw address is a host-returned VkMapMemory result retained
     * under this session's exclusive host pin. 0xffff denotes pix_stage
     * in the private Mesa frame ABI, not a client-provided destination. */
    struct mesa_dc *d=mesa_dc_new();if (!d) return GPU_ERR_NOMEM;
    uint32_t bytes=vk_session.readback.bytes;
    if (!bytes || !vk_session.readback.mapped ||
        mesa_dc_call(d,"memcpy",3,(uint64_t[]){0xffff,vk_session.readback.mapped,bytes},1,0)<0) {
        mesa_dc_free(d);return GPU_ERR_STATE;
    }
    int r=vks_dc_done(d,false,NULL,0);if (r) return r;
    if (vks_one(&vk_session.v,GPU_CMD_MESA_PIX,1,(uint64_t[]){bytes},NULL,0,0) || !mesa_pix_complete(bytes))
        return GPU_ERR_DRM;
    return gpu_present_software_frame(&vk_session.pt,(const uint32_t *)mesa_pix_data(),false);
}
