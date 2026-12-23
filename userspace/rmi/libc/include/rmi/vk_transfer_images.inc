/* SPDX-License-Identifier: MIT */
/* Included after the transfer command proxy type and checked call helper. */
static inline int rmi_vk_transfer_ext_call(rmi_vk_transfer_command_t *c,const char *name,rmi_value_t *a,int n){
    rmi_value_t v={0};int nr=0;int rc=rmi_call(c->state->space,name,a,n,&v,1,&nr);
    if(!rc&&(nr!=1||v.type!=RMI_INT||v.u.i))rc=RMI_ERR_PROTO;
    __atomic_store_n(&c->state->device->status,rc,__ATOMIC_RELEASE);return rc;
}
static VKAPI_ATTR inline void VKAPI_CALL rmi_vk_transfer_CmdPipelineBarrier(VkCommandBuffer command,VkPipelineStageFlags src,VkPipelineStageFlags dst,VkDependencyFlags dependency,
    uint32_t memCount,const VkMemoryBarrier *mem,uint32_t bufferCount,const VkBufferMemoryBarrier *buf,uint32_t count,const VkImageMemoryBarrier *images){
    rmi_vk_transfer_command_t *c=rmi_vk_transfer_cmd(command);if(!c||c->status)return;
    if(dependency||(!memCount&&!bufferCount&&!count)||memCount>16||bufferCount>16||count>16||
       (memCount&&!mem)||(bufferCount&&!buf)||(count&&!images)){c->status=RMI_ERR_NOIMPL;return;}
    for(unsigned k=0;k<memCount+bufferCount;k++){
        uint64_t token=0,off=0,len=0;uint32_t sa=0,da=0;
        if(k<memCount){if(mem[k].sType!=VK_STRUCTURE_TYPE_MEMORY_BARRIER||mem[k].pNext){c->status=RMI_ERR_INVAL;return;}sa=mem[k].srcAccessMask;da=mem[k].dstAccessMask;}
        else{const VkBufferMemoryBarrier *b=buf+(k-memCount);
            if(b->sType!=VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER||b->pNext||!b->buffer||b->srcQueueFamilyIndex!=VK_QUEUE_FAMILY_IGNORED||
               b->dstQueueFamilyIndex!=VK_QUEUE_FAMILY_IGNORED){c->status=RMI_ERR_NOIMPL;return;}
            token=(uintptr_t)b->buffer;off=b->offset;len=b->size;sa=b->srcAccessMask;da=b->dstAccessMask;}
        uint64_t words[]={c->state->device->session,c->token,token,off,len,src,dst,sa,da};rmi_value_t a[9];
        for(unsigned i=0;i<9;i++)a[i]=rmi_vk_device_resource_int((int64_t)words[i]);
        c->status=rmi_vk_transfer_ext_call(c,"dependency",a,9);if(c->status)return;
    }
    for(uint32_t n=0;n<count;n++){const VkImageMemoryBarrier *b=&images[n];const VkImageSubresourceRange *s=&b->subresourceRange;
        if(b->sType!=VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER||b->pNext||b->srcQueueFamilyIndex!=VK_QUEUE_FAMILY_IGNORED||b->dstQueueFamilyIndex!=VK_QUEUE_FAMILY_IGNORED){c->status=RMI_ERR_NOIMPL;return;}
        uint64_t a[]={(uint64_t)c->token,(uintptr_t)b->image,b->oldLayout,b->newLayout,src,dst,b->srcAccessMask,b->dstAccessMask,s->aspectMask,s->baseMipLevel,s->levelCount,s->baseArrayLayer,s->layerCount};
        c->status=rmi_vk_transfer_call(c->state,RVT_IMAGE_BARRIER,a,13,NULL);if(c->status)return;
    }
}
static inline void rmi_vk_transfer_image_regions(VkCommandBuffer command,VkBuffer buf,VkImage image,VkImageLayout layout,uint32_t count,const VkBufferImageCopy *regions,unsigned op){
    rmi_vk_transfer_command_t *c=rmi_vk_transfer_cmd(command);if(!c||c->status)return;
    if(!regions||!count||count>2048){c->status=RMI_ERR_INVAL;return;}
    for(uint32_t n=0;n<count;){uint32_t k=count-n;if(k>32)k=32;
        rmi_value_t a[]={rmi_vk_device_resource_int(c->state->device->session),rmi_vk_device_resource_int(c->token),
            rmi_vk_device_resource_int((uintptr_t)buf),rmi_vk_device_resource_int((uintptr_t)image),rmi_vk_device_resource_int(layout),
            rmi_vk_device_resource_int(op==RVT_BUFFER_TO_IMAGE),rmi_vk_device_resource_bytes(regions+n,k*sizeof(*regions))};
        c->status=rmi_vk_transfer_ext_call(c,"image_batch",a,7);if(c->status)return;n+=k;
    }
}
static VKAPI_ATTR inline void VKAPI_CALL rmi_vk_transfer_CmdCopyBufferToImage(VkCommandBuffer c,VkBuffer buf,VkImage image,VkImageLayout layout,uint32_t count,const VkBufferImageCopy *regions){
    rmi_vk_transfer_image_regions(c,buf,image,layout,count,regions,RVT_BUFFER_TO_IMAGE);
}
static VKAPI_ATTR inline void VKAPI_CALL rmi_vk_transfer_CmdCopyImageToBuffer(VkCommandBuffer c,VkImage image,VkImageLayout layout,VkBuffer buf,uint32_t count,const VkBufferImageCopy *regions){
    rmi_vk_transfer_image_regions(c,buf,image,layout,count,regions,RVT_IMAGE_TO_BUFFER);
}
static VKAPI_ATTR inline void VKAPI_CALL rmi_vk_transfer_CmdBindDescriptorSets(VkCommandBuffer cmd,VkPipelineBindPoint point,VkPipelineLayout layout,
    uint32_t first,uint32_t n,const VkDescriptorSet *sets,uint32_t noffsets,const uint32_t *offsets){
    (void)offsets;rmi_vk_transfer_command_t *c=rmi_vk_transfer_cmd(cmd);if(!c||c->status)return;
    if(point!=VK_PIPELINE_BIND_POINT_GRAPHICS||noffsets){c->status=RMI_ERR_NOIMPL;return;}
    if(!n||n>8||!sets||first>8-n){c->status=RMI_ERR_INVAL;return;}
    uint64_t a[12]={0};a[0]=c->token;a[1]=(uintptr_t)layout;a[2]=first;a[3]=n;
    for(unsigned i=0;i<n;i++)a[4+i]=(uintptr_t)sets[i];c->status=rmi_vk_transfer_call(c->state,RVT_MD_BIND,a,n+4,NULL);
}
static VKAPI_ATTR inline void VKAPI_CALL rmi_vk_transfer_CmdPushConstants(VkCommandBuffer cmd,VkPipelineLayout layout,VkShaderStageFlags stages,uint32_t off,uint32_t size,const void *data){
    rmi_vk_transfer_command_t *c=rmi_vk_transfer_cmd(cmd);if(!c||c->status)return;
    if(!size||size>256||(size&3)||(off&3)||!data){c->status=RMI_ERR_INVAL;return;}
    uint64_t a[37]={0};a[0]=c->token;a[1]=(uintptr_t)layout;a[2]=stages;a[3]=off;a[4]=size;memcpy(a+5,data,size);
    c->status=rmi_vk_transfer_call(c->state,RVT_MD_PUSH,a,5+(size+7)/8,NULL);
}
static inline void rmi_vk_transfer_clear_image(VkCommandBuffer cmd,VkImage image,VkImageLayout layout,const void *val,
        uint32_t n,const VkImageSubresourceRange *ranges,unsigned depth){
    rmi_vk_transfer_command_t *c=rmi_vk_transfer_cmd(cmd);if(!c||c->status)return;
    if(!image||!val||!ranges||!n||n>16){c->status=RMI_ERR_INVAL;return;}
    rmi_value_t a[]={rmi_vk_device_resource_int(c->state->device->session),rmi_vk_device_resource_int(c->token),
        rmi_vk_device_resource_int((uintptr_t)image),rmi_vk_device_resource_int(layout),rmi_vk_device_resource_int(depth),
        rmi_vk_device_resource_bytes(val,depth?sizeof(VkClearDepthStencilValue):sizeof(VkClearColorValue)),
        rmi_vk_device_resource_bytes(ranges,n*sizeof(*ranges))};
    c->status=rmi_vk_transfer_ext_call(c,"clear_image",a,7);
}
static VKAPI_ATTR inline void VKAPI_CALL rmi_vk_transfer_CmdClearColorImage(VkCommandBuffer c,VkImage im,VkImageLayout l,
        const VkClearColorValue *v,uint32_t n,const VkImageSubresourceRange *r){rmi_vk_transfer_clear_image(c,im,l,v,n,r,0);}
static VKAPI_ATTR inline void VKAPI_CALL rmi_vk_transfer_CmdClearDepthStencilImage(VkCommandBuffer c,VkImage im,VkImageLayout l,
        const VkClearDepthStencilValue *v,uint32_t n,const VkImageSubresourceRange *r){rmi_vk_transfer_clear_image(c,im,l,v,n,r,1);}
static VKAPI_ATTR inline void VKAPI_CALL rmi_vk_transfer_CmdCopyImage(VkCommandBuffer cmd,VkImage src,VkImageLayout source,
        VkImage dst,VkImageLayout dest,uint32_t count,const VkImageCopy *r){
    rmi_vk_transfer_command_t *c=rmi_vk_transfer_cmd(cmd);if(!c||c->status)return;
    if(!r||!count||count>16){c->status=RMI_ERR_INVAL;return;}
    rmi_value_t a[]={rmi_vk_device_resource_int(c->state->device->session),rmi_vk_device_resource_int(c->token),
        rmi_vk_device_resource_int((uintptr_t)src),rmi_vk_device_resource_int(source),
        rmi_vk_device_resource_int((uintptr_t)dst),rmi_vk_device_resource_int(dest),
        rmi_vk_device_resource_bytes(r,count*sizeof(*r))};
    c->status=rmi_vk_transfer_ext_call(c,"copy_image",a,7);
}
