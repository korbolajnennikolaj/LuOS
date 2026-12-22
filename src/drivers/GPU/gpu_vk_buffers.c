/* SPDX-License-Identifier: MIT */
#include "drivers/GPU/gpu_vk_buffers.h"
#include "drivers/GPU/gpu_vk_session.h"
#include "drivers/GPU/gpu_dmaview.h"
#include "drivers/GPU/gpu_core.h"
#include "drivers/GPU/mesa.h"
#include "drivers/GPU/mesa_vk_defs.h"
#include "drivers/GPU/mesa_vk_uapi.h"
#include "components/RMI/rmi.h"
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define SLOTS 8
#define TOTAL_MAX (128ULL*1024*1024)
#define DC_TIMEOUT 5000
#define FOREIGN_QUEUE (~2u)
#define IGNORED_QUEUE (~0u)
#define DMA_HANDLE VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT
#define ALLOWED_USAGE (VK_BUFFER_USAGE_TRANSFER_SRC_BIT|VK_BUFFER_USAGE_TRANSFER_DST_BIT|VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT|VK_BUFFER_USAGE_STORAGE_BUFFER_BIT|VK_BUFFER_USAGE_INDEX_BUFFER_BIT|VK_BUFFER_USAGE_VERTEX_BUFFER_BIT|VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT)
struct owned_buffer {
    int owner;
    int64_t session,token,view;
    uint64_t device,buffer,memory,size;
    uint32_t usage;
};
/* Every access to this table is serialized by the private Vulkan session
 * lock. Only one exclusive session exists; tokens never wrap/reuse. */
static struct owned_buffer objects[SLOTS];
static int64_t serial;

static int rmi_gpuerr(int r){
    switch(r){case GPU_OK:return RMI_OK;case GPU_ERR_BUSY:return RMI_ERR_BUSY;case GPU_ERR_NOMEM:return RMI_ERR_NOMEM;
        case GPU_ERR_TIMEOUT:return RMI_ERR_TIMEOUT;case GPU_ERR_PARAM:return RMI_ERR_INVAL;
        case GPU_ERR_STATE:return RMI_ERR_NOENT;case GPU_ERR_UNSUPPORTED:return RMI_ERR_NOIMPL;default:return RMI_ERR_IO;}
}
/* Separate transport from native VkResult. A failed transport might have
 * submitted work; caller retires the pinned host instead of replaying IDs. */
static int run(struct mesa_dc *d,bool result,void *out,uint32_t size,bool *uncertain){
    if(!d)return RMI_ERR_NOMEM;
    uint64_t ret=UINT64_MAX;
    int r=mesa_dc_run(d,&ret,1,out,size,DC_TIMEOUT);mesa_dc_free(d);
    if(r){*uncertain=true;return rmi_gpuerr(r);}
    if(!result||(int32_t)ret==VK_SUCCESS)return RMI_OK;
    switch((int32_t)ret){
        case VK_TIMEOUT:return RMI_ERR_TIMEOUT;
        case -1:case -2: /* VK_ERROR_OUT_OF_*_MEMORY */return RMI_ERR_NOMEM;
        case -8:case -7:case -1000072003: /* missing feature/extension or invalid external handle */return RMI_ERR_NOIMPL;
        case -4: /* VK_ERROR_DEVICE_LOST */*uncertain=true;return RMI_ERR_IO;
        default:return RMI_ERR_IO;
    }
}
static int simple(const char *name,int n,const uint64_t *a,bool result,bool *uncertain){
    struct mesa_dc *d=mesa_dc_new();if(!d)return RMI_ERR_NOMEM;
    if(mesa_dc_call(d,name,(uint8_t)n,a,0,0)<0){mesa_dc_free(d);return RMI_ERR_NOMEM;}
    return run(d,result,NULL,0,uncertain);
}
static int create(const char *name,uint64_t dev,const void *info,uint32_t len,uint64_t *obj,bool *uncertain){
    struct mesa_dc *d=mesa_dc_new();if(!d)return RMI_ERR_NOMEM;
    uint32_t i=mesa_dc_in(d,info,len),o=mesa_dc_out(d,8);*obj=0;
    if(mesa_dc_call(d,name,4,(uint64_t[]){dev,i,0,o},(1u<<1)|(1u<<3),0)<0){mesa_dc_free(d);return RMI_ERR_NOMEM;}
    int r=run(d,true,obj,8,uncertain);return r?r:*obj?RMI_OK:RMI_ERR_IO;
}
static int supported(uint64_t physical,uint32_t usage,bool *uncertain){
    VkPhysicalDeviceExternalBufferInfo i={.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_BUFFER_INFO,.usage=usage,.handleType=DMA_HANDLE};
    VkExternalBufferProperties p={.sType=VK_STRUCTURE_TYPE_EXTERNAL_BUFFER_PROPERTIES};
    struct mesa_dc *d=mesa_dc_new();if(!d)return RMI_ERR_NOMEM;
    uint32_t in=mesa_dc_in(d,&i,sizeof(i)),seed=mesa_dc_in(d,&p,sizeof(p));
    if(mesa_dc_call(d,"vkGetPhysicalDeviceExternalBufferProperties",3,(uint64_t[]){physical,in,seed},6,0)<0)goto oom;
    uint32_t out=mesa_dc_out(d,sizeof(p));
    if(mesa_dc_call(d,"memcpy",3,(uint64_t[]){out,seed,sizeof(p)},3,0)<0)goto oom;
    int r=run(d,false,&p,sizeof(p),uncertain);if(r)return r;
    return (p.externalMemoryProperties.externalMemoryFeatures&VK_EXTERNAL_MEMORY_FEATURE_EXPORTABLE_BIT)&&
           (p.externalMemoryProperties.compatibleHandleTypes&DMA_HANDLE)?RMI_OK:RMI_ERR_NOIMPL;
oom:mesa_dc_free(d);return RMI_ERR_NOMEM;
}
static int make_buffer(uint64_t dev,uint64_t size,uint32_t usage,uint64_t *buf,bool *uncertain){
    VkExternalMemoryBufferCreateInfo ext={.sType=VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_BUFFER_CREATE_INFO,.handleTypes=DMA_HANDLE};
    VkBufferCreateInfo i={.sType=VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,.size=size,.usage=usage,.sharingMode=VK_SHARING_MODE_EXCLUSIVE};
    struct mesa_dc *d=mesa_dc_new();if(!d)return RMI_ERR_NOMEM;
    uint32_t e=mesa_dc_in(d,&ext,sizeof(ext)),in=mesa_dc_in(d,&i,sizeof(i)),out=mesa_dc_out(d,8);
    mesa_dc_fix(d,in+offsetof(VkBufferCreateInfo,pNext),e);
    if(mesa_dc_call(d,"vkCreateBuffer",4,(uint64_t[]){dev,in,0,out},10,0)<0){mesa_dc_free(d);return RMI_ERR_NOMEM;}
    int r=run(d,true,buf,8,uncertain);return r?r:*buf?RMI_OK:RMI_ERR_IO;
}
static int query(uint64_t dev,const char *name,uint64_t arg,void *out,uint32_t len,bool *uncertain){
    struct mesa_dc *d=mesa_dc_new();if(!d)return RMI_ERR_NOMEM;
    uint32_t o=mesa_dc_out(d,len);
    if(mesa_dc_call(d,name,arg?3:2,arg?(uint64_t[]){dev,arg,o}:(uint64_t[]){dev,o},arg?4:2,0)<0){mesa_dc_free(d);return RMI_ERR_NOMEM;}
    return run(d,false,out,len,uncertain);
}
static int memory_type(const VkPhysicalDeviceMemoryProperties *mp,uint32_t bits){
    if(!mp->memoryTypeCount||mp->memoryTypeCount>32u)return -1;
    for(int pass=0;pass<2;++pass)for(uint32_t i=0;i<mp->memoryTypeCount;++i){
        uint32_t f=mp->memoryTypes[i].propertyFlags;
        if(!(bits&(1u<<i))||!(f&VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT)||
           (f&(VK_MEMORY_PROPERTY_PROTECTED_BIT|VK_MEMORY_PROPERTY_LAZILY_ALLOCATED_BIT)))continue;
        if(!pass&&!(f&VK_MEMORY_PROPERTY_HOST_COHERENT_BIT))continue;
        return (int)i;
    }return -1;
}
static int allocate(uint64_t dev,uint64_t buf,uint64_t size,int type,uint64_t *mem,bool *uncertain){
    VkMemoryDedicatedAllocateInfo dedicated={.sType=VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO,.buffer=buf};
    VkExportMemoryAllocateInfo external={.sType=VK_STRUCTURE_TYPE_EXPORT_MEMORY_ALLOCATE_INFO,.handleTypes=DMA_HANDLE};
    VkMemoryAllocateInfo i={.sType=VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,.allocationSize=size,.memoryTypeIndex=(uint32_t)type};
    struct mesa_dc *d=mesa_dc_new();if(!d)return RMI_ERR_NOMEM;
    uint32_t a=mesa_dc_in(d,&dedicated,sizeof(dedicated)),e=mesa_dc_in(d,&external,sizeof(external)),in=mesa_dc_in(d,&i,sizeof(i)),out=mesa_dc_out(d,8);
    mesa_dc_fix(d,e+offsetof(VkExportMemoryAllocateInfo,pNext),a);mesa_dc_fix(d,in+offsetof(VkMemoryAllocateInfo,pNext),e);
    if(mesa_dc_call(d,"vkAllocateMemory",4,(uint64_t[]){dev,in,0,out},10,0)<0){mesa_dc_free(d);return RMI_ERR_NOMEM;}
    int r=run(d,true,mem,8,uncertain);return r?r:*mem?RMI_OK:RMI_ERR_IO;
}
/* Record upload or first-use zero-fill; all driver addresses and tokens
 * were resolved under the owner session guard, never received from RMI. */
struct upload_copy {
    struct gpu_vk_upload_target target;
    uint64_t offset;
    uint32_t row_bytes;
};
static int record_buffer_barrier(uint64_t cmd,const VkBufferMemoryBarrier *b,uint32_t src_stage,uint32_t dst_stage,bool *uncertain){
    struct mesa_dc *d=mesa_dc_new();if(!d)return RMI_ERR_NOMEM;
    uint32_t o=mesa_dc_in(d,b,sizeof(*b));
    if(mesa_dc_call(d,"vkCmdPipelineBarrier",10,(uint64_t[]){cmd,src_stage,dst_stage,0,0,0,1,o,0,0},1u<<7,0)<0){mesa_dc_free(d);return RMI_ERR_NOMEM;}
    return run(d,false,NULL,0,uncertain);
}
static int record_image_barrier(uint64_t cmd,const VkImageMemoryBarrier *b,uint32_t src_stage,uint32_t dst_stage,bool *uncertain){
    struct mesa_dc *d=mesa_dc_new();if(!d)return RMI_ERR_NOMEM;
    uint32_t o=mesa_dc_in(d,b,sizeof(*b));
    if(mesa_dc_call(d,"vkCmdPipelineBarrier",10,(uint64_t[]){cmd,src_stage,dst_stage,0,0,0,0,0,1,o},1u<<9,0)<0){mesa_dc_free(d);return RMI_ERR_NOMEM;}
    return run(d,false,NULL,0,uncertain);
}
static int record_upload(const struct gpu_vk_session_view *v,uint64_t cmd,uint64_t buf,uint64_t size,const struct upload_copy *copy,bool *uncertain){
    const struct gpu_vk_upload_target *t=&copy->target;
    VkBufferMemoryBarrier b={.sType=VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER,.dstAccessMask=VK_ACCESS_TRANSFER_READ_BIT,
        .srcQueueFamilyIndex=FOREIGN_QUEUE,.dstQueueFamilyIndex=v->family,.buffer=buf,.size=size};
    int r=record_buffer_barrier(cmd,&b,VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,uncertain);if(r)return r;
    VkImageMemoryBarrier im={.sType=VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,.dstAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT,
        .oldLayout=t->old_layout,.newLayout=VK_IMAGE_LAYOUT_GENERAL,
        .srcQueueFamilyIndex=t->old_family,.dstQueueFamilyIndex=t->old_family==IGNORED_QUEUE?IGNORED_QUEUE:v->family,
        .image=t->image,.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1}};
    r=record_image_barrier(cmd,&im,VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,uncertain);if(r)return r;
    VkBufferImageCopy region={.bufferOffset=copy->offset,.bufferRowLength=copy->row_bytes/4,
        .imageSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1},.imageExtent={t->width,t->height,1}};
    struct mesa_dc *d=mesa_dc_new();if(!d)return RMI_ERR_NOMEM;
    uint32_t o=mesa_dc_in(d,&region,sizeof(region));
    if(mesa_dc_call(d,"vkCmdCopyBufferToImage",6,(uint64_t[]){cmd,buf,t->image,VK_IMAGE_LAYOUT_GENERAL,1,o},1u<<5,0)<0){mesa_dc_free(d);return RMI_ERR_NOMEM;}
    r=run(d,false,NULL,0,uncertain);if(r)return r;
    /* Both exported objects return to FOREIGN before the fence; on the
     * image this is the ownership required by KMS presentation. */
    b.srcAccessMask=VK_ACCESS_TRANSFER_READ_BIT;b.dstAccessMask=0;b.srcQueueFamilyIndex=v->family;b.dstQueueFamilyIndex=FOREIGN_QUEUE;
    r=record_buffer_barrier(cmd,&b,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,uncertain);if(r)return r;
    im.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;im.dstAccessMask=0;im.oldLayout=VK_IMAGE_LAYOUT_GENERAL;
    im.srcQueueFamilyIndex=v->family;im.dstQueueFamilyIndex=FOREIGN_QUEUE;
    return record_image_barrier(cmd,&im,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,uncertain);
}
/* One-shot transfer. Initialize the entire dedicated allocation before CPU
 * admission, or consume an owner DMA-buffer and write a scanout image. */
static int transfer_one(const struct gpu_vk_session_view *v,uint64_t buf,uint64_t size,const struct upload_copy *copy,bool *uncertain){
    uint64_t pool=0,cmd=0,fence=0;int r=RMI_OK;struct mesa_dc *d=NULL;
    VkCommandPoolCreateInfo pi={.sType=VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,.queueFamilyIndex=v->family};
    if((r=create("vkCreateCommandPool",v->device,&pi,sizeof(pi),&pool,uncertain)))goto done;
    VkCommandBufferAllocateInfo ai={.sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,.commandPool=pool,.level=VK_COMMAND_BUFFER_LEVEL_PRIMARY,.commandBufferCount=1};
    d=mesa_dc_new();if(!d){r=RMI_ERR_NOMEM;goto done;}
    uint32_t in=mesa_dc_in(d,&ai,sizeof(ai)),out=mesa_dc_out(d,8);
    if(mesa_dc_call(d,"vkAllocateCommandBuffers",3,(uint64_t[]){v->device,in,out},6,0)<0)goto oom;
    r=run(d,true,&cmd,8,uncertain);d=NULL;if(r||!cmd){if(!r)r=RMI_ERR_IO;goto done;}
    VkCommandBufferBeginInfo bi={.sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,.flags=VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
    d=mesa_dc_new();if(!d){r=RMI_ERR_NOMEM;goto done;}in=mesa_dc_in(d,&bi,sizeof(bi));
    if(mesa_dc_call(d,"vkBeginCommandBuffer",2,(uint64_t[]){cmd,in},2,0)<0)goto oom;
    r=run(d,true,NULL,0,uncertain);d=NULL;if(r)goto done;
    if(copy){if((r=record_upload(v,cmd,buf,size,copy,uncertain)))goto done;}
    else{
        if((r=simple("vkCmdFillBuffer",5,(uint64_t[]){cmd,buf,0,size,0},false,uncertain)))goto done;
        VkBufferMemoryBarrier barrier={.sType=VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER,.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT,
            .srcQueueFamilyIndex=v->family,.dstQueueFamilyIndex=FOREIGN_QUEUE,.buffer=buf,.size=size};
        if((r=record_buffer_barrier(cmd,&barrier,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,uncertain)))goto done;
    }
    if((r=simple("vkEndCommandBuffer",1,(uint64_t[]){cmd},true,uncertain)))goto done;
    VkFenceCreateInfo fi={.sType=VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    if((r=create("vkCreateFence",v->device,&fi,sizeof(fi),&fence,uncertain)))goto done;
    VkSubmitInfo si={.sType=VK_STRUCTURE_TYPE_SUBMIT_INFO,.commandBufferCount=1};
    d=mesa_dc_new();if(!d){r=RMI_ERR_NOMEM;goto done;}uint32_t c=mesa_dc_in(d,&cmd,8);in=mesa_dc_in(d,&si,sizeof(si));
    mesa_dc_fix(d,in+offsetof(VkSubmitInfo,pCommandBuffers),c);
    if(mesa_dc_call(d,"vkQueueSubmit",4,(uint64_t[]){v->queue,1,in,fence},4,0)<0)goto oom;
    r=run(d,true,NULL,0,uncertain);d=NULL;if(r){*uncertain=true;goto done;}
    /* Submission is pending until fence success. Any failure below poisons
     * the session, so no uncertain command pool or storage is reused. */
    d=mesa_dc_new();if(!d){*uncertain=true;r=RMI_ERR_NOMEM;goto done;}in=mesa_dc_in(d,&fence,8);
    if(mesa_dc_call(d,"vkWaitForFences",5,(uint64_t[]){v->device,1,in,1,1000000000ULL},4,0)<0){*uncertain=true;goto oom;}
    r=run(d,true,NULL,0,uncertain);d=NULL;if(r)*uncertain=true;
    goto done;
oom:mesa_dc_free(d);r=RMI_ERR_NOMEM;
done:
    if(!*uncertain&&fence){int rr=simple("vkDestroyFence",3,(uint64_t[]){v->device,fence,0},false,uncertain);if(!r)r=rr;}
    if(!*uncertain&&pool){int rr=simple("vkDestroyCommandPool",3,(uint64_t[]){v->device,pool,0},false,uncertain);if(!r)r=rr;}
    return r;
}
static int export_view(const struct gpu_vk_session_view *v,uint64_t memory,uint64_t size,int64_t *token,bool *uncertain){
    struct mesa_dc *d=mesa_dc_new();if(!d)return RMI_ERR_NOMEM;
    uint32_t name=mesa_dc_in(d,"vkGetMemoryFdKHR",17);
    if(mesa_dc_call(d,"vkGetDeviceProcAddr",2,(uint64_t[]){v->device,name},2,0)<0){mesa_dc_free(d);return RMI_ERR_NOMEM;}
    uint64_t fn=0;int tr=mesa_dc_run(d,&fn,1,NULL,0,DC_TIMEOUT);mesa_dc_free(d);if(tr){*uncertain=true;return rmi_gpuerr(tr);}if(!fn)return RMI_ERR_NOIMPL;
    VkMemoryGetFdInfoKHR info={.sType=VK_STRUCTURE_TYPE_MEMORY_GET_FD_INFO_KHR,.memory=memory,.handleType=DMA_HANDLE};
    d=mesa_dc_new();if(!d)return RMI_ERR_NOMEM;
    uint32_t in=mesa_dc_in(d,&info,sizeof(info)),out=mesa_dc_out(d,4);int32_t fd=-1;
    if(mesa_dc_fnptr(d,4,(uint64_t[]){fn,v->device,in,out},12,0)<0){mesa_dc_free(d);return RMI_ERR_NOMEM;}
    int r=run(d,true,&fd,4,uncertain);if(r)return r;if(fd<0)return RMI_ERR_IO;
    r=gpu_dmaview_from_host(v->owner,fd,v->epoch,size,token);
    if(!r&&*token<=0)r=RMI_ERR_PROTO;
    /* from_host retains its own reference; close the renderer's fd even if
     * admission failed. No caller-supplied fd ever enters this code. */
    d=mesa_dc_new();uint64_t close_ret=UINT64_MAX;int cr=RMI_ERR_NOMEM;
    if(d){
        if(mesa_dc_call(d,"close",1,(uint64_t[]){(uint64_t)fd},0,0)>=0){int tr=mesa_dc_run(d,&close_ret,1,NULL,0,DC_TIMEOUT);cr=tr?rmi_gpuerr(tr):(int32_t)close_ret==0?RMI_OK:RMI_ERR_IO;}
        mesa_dc_free(d);
    }
    if(cr){if(*token){gpu_dmaview_revoke_deferred(v->owner,*token);*token=0;}*uncertain=true;return cr;}
    return r;
}
static bool destroy(struct owned_buffer *o,bool host_alive){
    bool uncertain=false,ok=true;
    if(o->view){int r=gpu_dmaview_revoke(o->owner,o->view);if(r!=RMI_OK&&r!=RMI_ERR_NOENT){gpu_dmaview_revoke_deferred(o->owner,o->view);ok=false;}}
    if(host_alive&&ok){
        if(o->buffer&&simple("vkDestroyBuffer",3,(uint64_t[]){o->device,o->buffer,0},false,&uncertain))ok=false;
        if(ok&&o->memory&&simple("vkFreeMemory",3,(uint64_t[]){o->device,o->memory,0},false,&uncertain))ok=false;
    }
    memset(o,0,sizeof(*o));return ok&&!uncertain;
}
int gpu_vk_buffer_acquire(int owner,int64_t session,uint64_t size,uint32_t usage,int64_t *buffer,int64_t *view){
    if(owner<=0||session<=0||!buffer||!view||!size||size>GPU_VK_BUFFER_MAX_BYTES||(size&4095)||!usage||(usage&~ALLOWED_USAGE))return RMI_ERR_INVAL;
    *buffer=*view=0;struct gpu_vk_session_view v;int rr=gpu_vk_session_enter(owner,session,&v);if(rr)return rmi_gpuerr(rr);
    if (v.software) {gpu_vk_session_leave();return RMI_ERR_NOIMPL;}
    int r=RMI_ERR_BUSY,slot=-1;uint64_t total=0;bool uncertain=false;
    for(int i=0;i<SLOTS;++i){if(!objects[i].token){if(slot<0)slot=i;}else total+=objects[i].size;}
    if(slot<0||serial==INT64_MAX||total>TOTAL_MAX||size>TOTAL_MAX-total)goto done;
    struct owned_buffer o={.owner=owner,.session=session,.device=v.device,.size=size};
    usage|=VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    o.usage=usage;
    if((r=supported(v.physical,usage,&uncertain)))goto fail;
    if((r=make_buffer(v.device,size,usage,&o.buffer,&uncertain)))goto fail;
    VkMemoryRequirements req={0};VkPhysicalDeviceMemoryProperties mp={0};
    if((r=query(v.device,"vkGetBufferMemoryRequirements",o.buffer,&req,sizeof(req),&uncertain)))goto fail;
    /* Mapping the whole dma-buf must not expose unspecified padding. Refuse
     * when Vulkan's dedicated allocation size differs from logical size. */
    if(req.size!=size||!req.alignment){r=RMI_ERR_NOIMPL;goto fail;}
    if((r=query(v.physical,"vkGetPhysicalDeviceMemoryProperties",0,&mp,sizeof(mp),&uncertain)))goto fail;
    int type=memory_type(&mp,req.memoryTypeBits);if(type<0){r=RMI_ERR_NOIMPL;goto fail;}
    if((r=allocate(v.device,o.buffer,size,type,&o.memory,&uncertain)))goto fail;
    if((r=simple("vkBindBufferMemory",4,(uint64_t[]){v.device,o.buffer,o.memory,0},true,&uncertain)))goto fail;
    if((r=transfer_one(&v,o.buffer,size,NULL,&uncertain)))goto fail;
    if((r=export_view(&v,o.memory,size,&o.view,&uncertain)))goto fail;
    o.token=++serial;objects[slot]=o;*buffer=o.token;*view=o.view;r=RMI_OK;goto done;
fail:
    if(!destroy(&o,!uncertain))uncertain=true;
    if(uncertain)gpu_vk_session_poison();
done:gpu_vk_session_leave();return r;
}
int gpu_vk_buffer_release(int owner,int64_t session,int64_t token){
    if(owner<=0||session<=0||token<=0)return RMI_ERR_INVAL;
    struct gpu_vk_session_view v;int rr=gpu_vk_session_enter(owner,session,&v);if(rr)return rmi_gpuerr(rr);
    int r=RMI_ERR_NOENT;
    for(int i=0;i<SLOTS;++i){struct owned_buffer *o=&objects[i];if(o->owner!=owner||o->session!=session||o->token!=token)continue;
        r=gpu_dmaview_revoke(owner,o->view);if(r==RMI_ERR_BUSY)break;
        if(r!=RMI_OK&&r!=RMI_ERR_NOENT){gpu_vk_session_poison();break;}
        o->view=0;if(!destroy(o,true)){gpu_vk_session_poison();r=RMI_ERR_IO;}else r=RMI_OK;break;
    }
    gpu_vk_session_leave();return r;
}
int gpu_vk_buffer_upload_image(int owner,int64_t session,int64_t token,int64_t image,
    uint64_t offset,uint32_t width,uint32_t height,uint32_t row_bytes){
    if(owner<=0||session<=0||token<=0||image<=0||!width||!height||
       (offset&3)||(row_bytes&3)||(uint64_t)row_bytes<(uint64_t)width*4)return RMI_ERR_INVAL;
    struct gpu_vk_session_view v;int rr=gpu_vk_session_enter(owner,session,&v);if(rr)return rmi_gpuerr(rr);
    int r=RMI_ERR_NOENT;struct owned_buffer *o=NULL;
    for(int i=0;i<SLOTS;++i)if(objects[i].owner==owner&&objects[i].session==session&&objects[i].token==token){o=&objects[i];break;}
    if(!o)goto done;
    if(!(o->usage&VK_BUFFER_USAGE_TRANSFER_SRC_BIT)){r=RMI_ERR_INVAL;goto done;}
    /* Bounded, checked byte extent: copy only active pixels of each row. */
    uint64_t row=(uint64_t)width*4,remain=o->size>=offset?o->size-offset:0;
    if(row>remain||(uint64_t)(height-1)>(remain-row)/row_bytes){r=RMI_ERR_INVAL;goto done;}
    struct upload_copy copy={.offset=offset,.row_bytes=row_bytes};
    rr=gpu_vk_upload_target_locked(owner,session,image,&copy.target);if(rr){r=rmi_gpuerr(rr);goto done;}
    if(copy.target.width!=width||copy.target.height!=height||copy.target.queue_family!=v.family||
       !copy.target.image||!((copy.target.old_family==IGNORED_QUEUE&&copy.target.old_layout==VK_IMAGE_LAYOUT_UNDEFINED)||
          (copy.target.old_family==FOREIGN_QUEUE&&copy.target.old_layout==VK_IMAGE_LAYOUT_GENERAL))){r=RMI_ERR_INVAL;goto done;}
    /* Kernel admission is authoritative: refuses active CPU bracket or ANY
     * live alias. Pin stays held through actual completion and FOREIGN release. */
    r=gpu_dmaview_gpu_enter(owner,o->view);if(r)goto done;
    bool uncertain=false;
    r=transfer_one(&v,o->buffer,o->size,&copy,&uncertain);
    if(!r){rr=gpu_vk_upload_target_complete_locked(image);if(rr){r=rmi_gpuerr(rr);uncertain=true;}}
    if(uncertain){
        /* No new CPU mapping even if submitted work may still run. Dying
         * view retains backing until pin/ref teardown; session retires host. */
        gpu_dmaview_revoke_deferred(owner,o->view);gpu_vk_session_poison();
    }
    gpu_dmaview_gpu_leave(owner,o->view);
done:gpu_vk_session_leave();return r;
}
bool gpu_vk_buffers_drop(int owner,int64_t session,bool host_alive){
    bool ok=true;for(int i=0;i<SLOTS;++i){struct owned_buffer *o=&objects[i];
        if(o->owner==owner&&o->session==session&&o->token&&!destroy(o,host_alive&&ok))ok=false;
    }return ok;
}
