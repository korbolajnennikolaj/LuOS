/* SPDX-License-Identifier: MIT */
#include "drivers/GPU/gpu_vk_resources.h"
#include "drivers/GPU/gpu_core.h"
#include "drivers/GPU/mesa.h"
#include "drivers/GPU/mesa_vk_defs.h"
#include "drivers/GPU/mesa_vk_uapi.h"
#include "components/RMI/rmi.h"
#include "components/Memory/heap.h"
#include "kernel/proc/process.h"
#include "kernel/proc/vfs.h"
#include <stdint.h>
#include <stddef.h>
#include <string.h>
/* Streaming clients have many small live resources. Metadata slots are
 * bounded independently of the byte budget (including imported memory). */
#define VRES_SLOTS 128u
#define VRES_TOTAL (128ULL*1024*1024)
#define VRES_TIMEOUT 5000
_Static_assert(GPU_VK_RESOURCE_CHUNK+8<=MESA_DC_OUTS_MAX,"resource read and trailer must fit direct result");
#define VRES_USAGE (VK_BUFFER_USAGE_TRANSFER_SRC_BIT|VK_BUFFER_USAGE_TRANSFER_DST_BIT|VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT|VK_BUFFER_USAGE_STORAGE_BUFFER_BIT|VK_BUFFER_USAGE_INDEX_BUFFER_BIT|VK_BUFFER_USAGE_VERTEX_BUFFER_BIT|VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT)
struct vres_buffer {
    int owner;int64_t session,token,memory;
    uint64_t device,native,size,offset;
    uint32_t usage,refs;
    bool host_import;
    struct gpu_vk_resource_requirements req;
};
struct vres_memory {int owner;int64_t session,token;uint64_t device,native,size;uint32_t type;
    struct ufile *shared;struct process *host_proc,*user_proc;
    uint64_t shared_size,host_addr,user_addr,map_offset,map_bytes;int64_t dedicated;};
static struct vres_buffer buffers[VRES_SLOTS];
static struct vres_memory memories[VRES_SLOTS];
static int64_t serial=0x3000000000000000LL;
/* Every table access is under the private session guard. */
static int err(int r){switch(r){case GPU_OK:return RMI_OK;case GPU_ERR_BUSY:return RMI_ERR_BUSY;case GPU_ERR_NOMEM:return RMI_ERR_NOMEM;case GPU_ERR_TIMEOUT:return RMI_ERR_TIMEOUT;case GPU_ERR_PARAM:return RMI_ERR_INVAL;case GPU_ERR_STATE:return RMI_ERR_NOENT;case GPU_ERR_UNSUPPORTED:return RMI_ERR_NOIMPL;default:return RMI_ERR_IO;}}
static int enter(int owner,int64_t session,struct gpu_vk_session_view *v){return err(gpu_vk_session_enter(owner,session,v));}
static int leave(int r,bool uncertain){if(uncertain)gpu_vk_session_poison();gpu_vk_session_leave();return r;}
static int run(struct mesa_dc *d,bool result,void *out,uint32_t len,bool *uncertain){
    if(!d)return RMI_ERR_NOMEM;
    uint64_t ret=UINT64_MAX;int r=mesa_dc_run(d,&ret,1,out,len,VRES_TIMEOUT);mesa_dc_free(d);
    if(r){*uncertain=true;return err(r);}
    if(!result||(int32_t)ret==VK_SUCCESS)return RMI_OK;
    switch((int32_t)ret){case -1:case -2:return RMI_ERR_NOMEM;case -11:case -7:case -8:return RMI_ERR_NOIMPL;case -4:*uncertain=true;return RMI_ERR_IO;default:return RMI_ERR_IO;}
}
static int simple(const char *name,int n,const uint64_t *a,bool result,bool *uncertain){
    struct mesa_dc *d=mesa_dc_new();if(!d)return RMI_ERR_NOMEM;
    if(mesa_dc_call(d,name,(uint8_t)n,a,0,0)<0){mesa_dc_free(d);return RMI_ERR_NOMEM;}
    return run(d,result,NULL,0,uncertain);
}
static int create(const char *name,uint64_t dev,const void *info,uint32_t len,uint64_t *native,bool *uncertain){
    struct mesa_dc *d=mesa_dc_new();if(!d)return RMI_ERR_NOMEM;
    uint32_t i=mesa_dc_in(d,info,len),o=mesa_dc_out(d,8);*native=0;
    if(mesa_dc_call(d,name,4,(uint64_t[]){dev,i,0,o},10,0)<0){mesa_dc_free(d);return RMI_ERR_NOMEM;}
    int r=run(d,true,native,8,uncertain);if(!r&&!*native){*uncertain=true;return RMI_ERR_IO;}return r;
}
static struct vres_buffer *find_buffer(const struct gpu_vk_session_view *v,int64_t token){
    if(!v||token<=0)return NULL;
    for(unsigned i=0;i<VRES_SLOTS;++i)if(buffers[i].token==token&&buffers[i].owner==v->owner&&buffers[i].session==v->session&&buffers[i].device==v->device)return &buffers[i];
    return NULL;
}
static struct vres_memory *find_memory(const struct gpu_vk_session_view *v,int64_t token){
    if(!v||token<=0)return NULL;
    for(unsigned i=0;i<VRES_SLOTS;++i)if(memories[i].token==token&&memories[i].owner==v->owner&&memories[i].session==v->session&&memories[i].device==v->device)return &memories[i];
    return NULL;
}
static bool range(uint64_t total,uint64_t offset,uint64_t len){return len&&offset<=total&&len<=total-offset;}
static int memprops(const struct gpu_vk_session_view *v,VkPhysicalDeviceMemoryProperties *mp,bool *uncertain){
    struct mesa_dc *d=mesa_dc_new();if(!d)return RMI_ERR_NOMEM;
    uint32_t o=mesa_dc_out(d,sizeof(*mp));memset(mp,0,sizeof(*mp));
    if(mesa_dc_call(d,"vkGetPhysicalDeviceMemoryProperties",2,(uint64_t[]){v->physical,o},2,0)<0){mesa_dc_free(d);return RMI_ERR_NOMEM;}
    int r=run(d,false,mp,sizeof(*mp),uncertain);if(r)return r;
    if(mp->memoryTypeCount>32||mp->memoryHeapCount>16){*uncertain=true;return RMI_ERR_IO;}return RMI_OK;
}
static uint32_t coherent_mask(const VkPhysicalDeviceMemoryProperties *mp){
    uint32_t mask=0;uint32_t need=VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    for(uint32_t i=0;i<mp->memoryTypeCount;++i){uint32_t f=mp->memoryTypes[i].propertyFlags;
        if((f&need)==need&&!(f&(VK_MEMORY_PROPERTY_PROTECTED_BIT|VK_MEMORY_PROPERTY_LAZILY_ALLOCATED_BIT)))mask|=1u<<i;
    }return mask;
}
static int requirements(const struct gpu_vk_session_view *v,uint64_t buf,struct gpu_vk_resource_requirements *out,bool image,bool *uncertain){
    VkBufferMemoryRequirementsInfo2 info={.sType=VK_STRUCTURE_TYPE_BUFFER_MEMORY_REQUIREMENTS_INFO_2,.buffer=buf};
    VkMemoryRequirements2 root={.sType=VK_STRUCTURE_TYPE_MEMORY_REQUIREMENTS_2};
    VkMemoryDedicatedRequirements dedicated={.sType=VK_STRUCTURE_TYPE_MEMORY_DEDICATED_REQUIREMENTS};
    struct mesa_dc *d=mesa_dc_new();if(!d)return RMI_ERR_NOMEM;
    VkImageMemoryRequirementsInfo2 ii={.sType=VK_STRUCTURE_TYPE_IMAGE_MEMORY_REQUIREMENTS_INFO_2,.image=buf};
    uint32_t i=image?mesa_dc_in(d,&ii,sizeof(ii)):mesa_dc_in(d,&info,sizeof(info)),s=mesa_dc_in(d,&root,sizeof(root)),a=mesa_dc_in(d,&dedicated,sizeof(dedicated));
    mesa_dc_fix(d,s+offsetof(VkMemoryRequirements2,pNext),a);
    if(mesa_dc_call(d,image?"vkGetImageMemoryRequirements2":"vkGetBufferMemoryRequirements2",3,(uint64_t[]){v->device,i,s},6,0)<0)goto oom;
    uint32_t o=mesa_dc_out(d,sizeof(VkMemoryRequirements));
    if(mesa_dc_call(d,"memcpy",3,(uint64_t[]){o,s+offsetof(VkMemoryRequirements2,memoryRequirements),sizeof(VkMemoryRequirements)},3,0)<0)goto oom;
    uint32_t q=mesa_dc_out(d,8);
    if(mesa_dc_call(d,"memcpy",3,(uint64_t[]){q,a+offsetof(VkMemoryDedicatedRequirements,prefersDedicatedAllocation),8},3,0)<0)goto oom;
    struct {VkMemoryRequirements req;uint32_t prefers,dedicated;} ret={.prefers=UINT32_MAX,.dedicated=UINT32_MAX};
    int r=run(d,false,&ret,sizeof(ret),uncertain);if(r)return r;
    if(!ret.req.size||!ret.req.alignment||(ret.req.alignment&(ret.req.alignment-1))){*uncertain=true;return RMI_ERR_IO;}
    if(ret.dedicated>1||ret.prefers>1){*uncertain=true;return RMI_ERR_IO;}
    if(ret.req.size>GPU_VK_RESOURCE_MAX)return RMI_ERR_NOIMPL;
    VkPhysicalDeviceMemoryProperties mp;if((r=memprops(v,&mp,uncertain)))return r;
    uint32_t bits=ret.req.memoryTypeBits&coherent_mask(&mp);if(!bits)return RMI_ERR_NOIMPL;
    *out=(struct gpu_vk_resource_requirements){ret.req.size,ret.req.alignment,bits,ret.prefers,ret.dedicated};return RMI_OK;
oom:mesa_dc_free(d);return RMI_ERR_NOMEM;
}
static int host_buffer_usage(const struct gpu_vk_session_view *,uint32_t,bool *,bool *);
#include "gpu_vk_image_resources.inc"

int gpu_vk_resource_create_buffer(int owner,int64_t session,uint64_t size,uint32_t usage,int64_t *token){
    if(!token||!size||size>GPU_VK_RESOURCE_MAX||!usage||(usage&~VRES_USAGE))return RMI_ERR_INVAL;
    struct gpu_vk_session_view v;int r=enter(owner,session,&v);if(r)return r;
    unsigned slot=VRES_SLOTS;for(unsigned i=0;i<VRES_SLOTS;++i)if(!buffers[i].token){slot=i;break;}
    if(slot==VRES_SLOTS||serial==INT64_MAX)return leave(RMI_ERR_NOSPACE,false);
    uint64_t native=0;bool uncertain=false;
    VkBufferCreateInfo info={.sType=VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,.size=size,.usage=usage,.sharingMode=VK_SHARING_MODE_EXCLUSIVE};
    bool imported=false;
    r=host_buffer_usage(&v,usage,&imported,&uncertain);if(r)return leave(r,uncertain);
    if(imported){
        /* The physical capability was checked for this superset. Retain
         * the application's exact usage in the owner resource table. */
        info.usage|=VK_BUFFER_USAGE_TRANSFER_SRC_BIT|VK_BUFFER_USAGE_TRANSFER_DST_BIT;
        /* Page-isolate the true buffer requirement: dedicated imported
         * allocations must satisfy both Vulkan and the native VMA granule.
         * Public command bounds continue to use the logical byte size. */
        info.size=(size+4095)&~4095ull;
        VkExternalMemoryBufferCreateInfo ex={.sType=VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_BUFFER_CREATE_INFO,.handleTypes=VK_EXTERNAL_MEMORY_HANDLE_TYPE_HOST_ALLOCATION_BIT_EXT};
        struct mesa_dc *d=mesa_dc_new();if(!d)return leave(RMI_ERR_NOMEM,false);
        uint32_t root=mesa_dc_in(d,&info,sizeof(info)),x=mesa_dc_in(d,&ex,sizeof(ex)),o=mesa_dc_out(d,8);
        mesa_dc_fix(d,root+offsetof(VkBufferCreateInfo,pNext),x);
        if(mesa_dc_call(d,"vkCreateBuffer",4,(uint64_t[]){v.device,root,0,o},10,0)<0){mesa_dc_free(d);return leave(RMI_ERR_NOMEM,false);}
        r=run(d,true,&native,8,&uncertain);if(!r&&!native){uncertain=true;r=RMI_ERR_IO;}
    }else r=create("vkCreateBuffer",v.device,&info,sizeof(info),&native,&uncertain);
    struct gpu_vk_resource_requirements req={0};if(!r)r=requirements(&v,native,&req,false,&uncertain);
    if(!r&&req.size<size){r=RMI_ERR_IO;uncertain=true;}
    if(r){if(native&&!uncertain&&simple("vkDestroyBuffer",3,(uint64_t[]){v.device,native,0},false,&uncertain))uncertain=true;return leave(r,uncertain);}
    buffers[slot]=(struct vres_buffer){.owner=owner,.session=session,.token=++serial,.device=v.device,.native=native,.size=size,.usage=usage,.req=req,.host_import=imported};
    *token=serial;return leave(RMI_OK,false);
}
int gpu_vk_resource_requirements(int owner,int64_t session,int64_t token,struct gpu_vk_resource_requirements *out){
    if(!out)return RMI_ERR_INVAL;
    struct gpu_vk_session_view v;int r=enter(owner,session,&v);if(r)return r;
    struct vres_buffer *b=find_buffer(&v,token);if(!b)return leave(RMI_ERR_NOENT,false);
    *out=b->req;return leave(RMI_OK,false);
}
int gpu_vk_resource_destroy_buffer(int owner,int64_t session,int64_t token){
    struct gpu_vk_session_view v;int r=enter(owner,session,&v);if(r)return r;
    struct vres_buffer *b=find_buffer(&v,token);if(!b)return leave(RMI_ERR_NOENT,false);if(b->refs)return leave(RMI_ERR_BUSY,false);
    bool uncertain=false;r=simple("vkDestroyBuffer",3,(uint64_t[]){v.device,b->native,0},false,&uncertain);if(!r)memset(b,0,sizeof(*b));return leave(r,uncertain);
}
static int map(uint64_t dev,uint64_t mem,uint64_t size,uint64_t *address,bool *uncertain){
    struct mesa_dc *d=mesa_dc_new();if(!d)return RMI_ERR_NOMEM;uint32_t o=mesa_dc_out(d,8);*address=0;
    if(mesa_dc_call(d,"vkMapMemory",6,(uint64_t[]){dev,mem,0,size,0,o},32,0)<0){mesa_dc_free(d);return RMI_ERR_NOMEM;}
    int r=run(d,true,address,8,uncertain);if(!r&&(!*address||*address>UINT64_MAX-size)){*uncertain=true;return RMI_ERR_IO;}return r;
}
static int unmap(uint64_t dev,uint64_t mem,bool *uncertain){int r=simple("vkUnmapMemory",2,(uint64_t[]){dev,mem},false,uncertain);if(r)*uncertain=true;return r;}
static int zero_memory(uint64_t dev,uint64_t mem,uint64_t size,bool *uncertain){
    uint64_t address=0;int r=map(dev,mem,size,&address,uncertain);if(r)return r;
    r=simple("memset",3,(uint64_t[]){address,0,size},false,uncertain);
    if(!*uncertain){int ur=unmap(dev,mem,uncertain);if(!r)r=ur;}
    return r;
}

#include "gpu_vk_hostmem.inc"
#include "gpu_vk_mapped_range.inc"

int gpu_vk_resource_allocate_dedicated(int owner,int64_t session,uint64_t size,uint32_t type,int64_t dedicated,bool img,int64_t *token){
    if(!token||!size||size>GPU_VK_RESOURCE_MAX||type>=32)return RMI_ERR_INVAL;
    struct gpu_vk_session_view v;int r=enter(owner,session,&v);if(r)return r;
    if(dedicated&&!img){
        struct vres_buffer *b=find_buffer(&v,dedicated);
        if(!b)return leave(RMI_ERR_NOENT,false);
        if(b->host_import&&size<=(16ull<<20))return host_allocate_entered(v,size,type,b,token);
    }
    unsigned slot=VRES_SLOTS;uint64_t total=0;
    for(unsigned i=0;i<VRES_SLOTS;++i){if(memories[i].token)total+=memories[i].size;else if(slot==VRES_SLOTS)slot=i;}
    if(slot==VRES_SLOTS||serial==INT64_MAX||size>VRES_TOTAL-total)return leave(RMI_ERR_NOSPACE,false);
    bool uncertain=false;VkPhysicalDeviceMemoryProperties mp;if((r=memprops(&v,&mp,&uncertain)))return leave(r,uncertain);
    if(!(coherent_mask(&mp)&(1u<<type)))return leave(RMI_ERR_NOIMPL,false);
    if(mp.memoryTypes[type].heapIndex>=mp.memoryHeapCount||size>mp.memoryHeaps[mp.memoryTypes[type].heapIndex].size)return leave(RMI_ERR_NOMEM,false);
    VkMemoryAllocateInfo info={.sType=VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,.allocationSize=size,.memoryTypeIndex=type};uint64_t native=0;
    if(dedicated){
        struct vres_buffer *b=img?NULL:find_buffer(&v,dedicated);
        struct vres_image *im=img?find_image(&v,dedicated):NULL;
        if(!b&&!im)return leave(RMI_ERR_NOENT,false);
        const struct gpu_vk_resource_requirements *req=b?&b->req:&im->req;
        if((b?b->memory:im->memory)||size!=req->size||!(req->memory_type_bits&(1u<<type)))return leave(RMI_ERR_INVAL,false);
        VkMemoryDedicatedAllocateInfo di={.sType=VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO,.buffer=b?b->native:0,.image=im?im->native:0};
        struct mesa_dc *d=mesa_dc_new();if(!d)return leave(RMI_ERR_NOMEM,false);
        uint32_t a=mesa_dc_in(d,&info,sizeof(info)),j=mesa_dc_in(d,&di,sizeof(di)),o=mesa_dc_out(d,8);
        mesa_dc_fix(d,a+offsetof(VkMemoryAllocateInfo,pNext),j);
        if(mesa_dc_call(d,"vkAllocateMemory",4,(uint64_t[]){v.device,a,0,o},10,0)<0){mesa_dc_free(d);return leave(RMI_ERR_NOMEM,false);}
        r=run(d,true,&native,8,&uncertain);if(!r&&!native){uncertain=true;r=RMI_ERR_IO;}
    }else r=create("vkAllocateMemory",v.device,&info,sizeof(info),&native,&uncertain);
    if(!r)r=zero_memory(v.device,native,size,&uncertain);
    if(r){if(native&&!uncertain&&simple("vkFreeMemory",3,(uint64_t[]){v.device,native,0},false,&uncertain))uncertain=true;return leave(r,uncertain);}
    memories[slot]=(struct vres_memory){.owner=owner,.session=session,.token=++serial,.device=v.device,.native=native,.size=size,.type=type,.dedicated=dedicated};
    *token=serial;return leave(RMI_OK,false);
}
int gpu_vk_resource_allocate(int owner,int64_t session,uint64_t size,uint32_t type,int64_t *token){
    return gpu_vk_resource_allocate_dedicated(owner,session,size,type,0,false,token);
}
int gpu_vk_resource_free(int owner,int64_t session,int64_t token){
    struct gpu_vk_session_view v;int r=enter(owner,session,&v);if(r)return r;
    struct vres_memory *m=find_memory(&v,token);if(!m)return leave(RMI_ERR_NOENT,false);
    if(memory_has_image(token))return leave(RMI_ERR_BUSY,false);
    for(unsigned i=0;i<VRES_SLOTS;++i)if(buffers[i].token&&buffers[i].memory==token)return leave(RMI_ERR_BUSY,false);
    /* vkFreeMemory implicitly unmaps a mapped allocation. VMA relies on
     * this for dedicated persistently mapped staging allocations. Retain the
     * bound-object and session ownership checks above, revoke the client VMA,
     * and retain the host backing until the native free completes. */
    bool uncertain=false;
    if(m->user_proc){
        r=unmap(v.device,m->native,&uncertain);
        host_client_unmap(m);
        if(r)return leave(r,uncertain);
    }
    r=simple("vkFreeMemory",3,(uint64_t[]){v.device,m->native,0},false,&uncertain);if(!r){host_backing_release(m,true);memset(m,0,sizeof(*m));}return leave(r,uncertain);
}
int gpu_vk_resource_bind(int owner,int64_t session,int64_t buffer,int64_t memory,uint64_t offset){
    struct gpu_vk_session_view v;int r=enter(owner,session,&v);if(r)return r;
    struct vres_buffer *b=find_buffer(&v,buffer);struct vres_memory *m=find_memory(&v,memory);if(!b||!m)return leave(RMI_ERR_NOENT,false);
    if(b->memory||b->refs)return leave(RMI_ERR_BUSY,false);
    if((m->dedicated&&(m->dedicated!=buffer||offset))||(b->req.requires_dedicated&&m->dedicated!=buffer))return leave(RMI_ERR_INVAL,false);
    if(m->shared&&!b->host_import)return leave(RMI_ERR_NOIMPL,false);
    if(!(b->req.memory_type_bits&(1u<<m->type))||offset%b->req.alignment||!range(m->size,offset,b->req.size))return leave(RMI_ERR_INVAL,false);
    for(unsigned i=0;i<VRES_SLOTS;++i){struct vres_buffer *x=&buffers[i];if(x->token&&x->memory==memory&&offset<x->offset+x->req.size&&x->offset<offset+b->req.size)return leave(RMI_ERR_INVAL,false);}
    for(unsigned i=0;i<VRES_IMAGES;++i){struct vres_image *x=&images[i];if(x->token&&x->memory==memory&&
        !mixed_ranges_separate(v.buffer_image_granularity,offset,b->req.size,x->offset,x->req.size))return leave(RMI_ERR_INVAL,false);}
    bool uncertain=false;r=simple("vkBindBufferMemory",4,(uint64_t[]){v.device,b->native,m->native,offset},true,&uncertain);
    if(!r){b->memory=memory;b->offset=offset;}return leave(r,uncertain);
}
int gpu_vk_resource_buffer_ref_locked(const struct gpu_vk_session_view *v,int64_t token,uint32_t usage,uint64_t offset,uint64_t size,uint64_t *native){
    struct vres_buffer *b=find_buffer(v,token);if(!b)return RMI_ERR_NOENT;
    if(!native||!b->memory||(b->usage&usage)!=usage||offset>b->size)return RMI_ERR_INVAL;
    if(size==UINT64_MAX)size=b->size-offset;
    if(!range(b->size,offset,size)||b->refs==UINT32_MAX)return RMI_ERR_INVAL;
    b->refs++;*native=b->native;return RMI_OK;
}
int gpu_vk_resource_descriptor_buffer_ref_locked(const struct gpu_vk_session_view *v,int64_t token,uint32_t usage,
    uint64_t offset,uint64_t requested,uint64_t max,uint64_t *effective,uint64_t *native) {
    struct vres_buffer *b=find_buffer(v,token);
    if(!b || !effective || !native || offset>=b->size)return RMI_ERR_INVAL;
    uint64_t length=requested==UINT64_MAX?b->size-offset:requested;
    if(!length || length>max)return RMI_ERR_INVAL;
    int r=gpu_vk_resource_buffer_ref_locked(v,token,usage,offset,length,native);
    if(!r)*effective=length;
    return r;
}
void gpu_vk_resource_buffer_unref_locked(const struct gpu_vk_session_view *v,int64_t token){struct vres_buffer *b=find_buffer(v,token);if(b&&b->refs)b->refs--;}
static int io(int owner,int64_t session,int64_t token,uint64_t offset,void *data,uint32_t len,bool write){
    if(!data||!len||len>GPU_VK_RESOURCE_CHUNK)return RMI_ERR_INVAL;
    struct gpu_vk_session_view v;int r=enter(owner,session,&v);if(r)return r;
    struct vres_memory *m=find_memory(&v,token);if(!m)return leave(RMI_ERR_NOENT,false);
    if(!range(m->size,offset,len))return leave(RMI_ERR_INVAL,false);
    if(m->user_proc)return leave(RMI_ERR_BUSY,false);
    if(memory_has_image(token))return leave(RMI_ERR_BUSY,false);
    for(unsigned i=0;i<VRES_SLOTS;++i)if(buffers[i].token&&buffers[i].memory==token&&buffers[i].refs)return leave(RMI_ERR_BUSY,false);
    bool uncertain=false;uint64_t address=0;r=map(v.device,m->native,m->size,&address,&uncertain);if(r)return leave(r,uncertain);
    struct mesa_dc *d=mesa_dc_new();if(!d)r=RMI_ERR_NOMEM;
    else if(write){
        uint32_t o=mesa_dc_in(d,data,len);
        if(mesa_dc_call(d,"memcpy",3,(uint64_t[]){address+offset,o,len},2,0)<0){mesa_dc_free(d);r=RMI_ERR_NOMEM;}
        else{
            uint64_t copied=0;int tr=mesa_dc_run(d,&copied,1,NULL,0,VRES_TIMEOUT);mesa_dc_free(d);
            if(tr){uncertain=true;r=err(tr);}else if(copied!=address+offset){uncertain=true;r=RMI_ERR_IO;}
        }
    }else{
        /* Direct transport historically truncates oversized results. Keep
         * each chunk below its capacity and require a trailing marker from
         * the host after the payload to reject partial responses. */
        const uint64_t marker=0x9fe5cd06d13ac58bULL;
        uint32_t o=mesa_dc_out(d,len);
        if(mesa_dc_call(d,"memcpy",3,(uint64_t[]){o,address+offset,len},1,0)<0){mesa_dc_free(d);r=RMI_ERR_NOMEM;}
        else{
            uint32_t i=mesa_dc_in(d,&marker,8),q=mesa_dc_out(d,8);
            if(mesa_dc_call(d,"memcpy",3,(uint64_t[]){q,i,8},3,0)<0){mesa_dc_free(d);r=RMI_ERR_NOMEM;}
            else{
                uint8_t *reply=kmalloc(len+8u);if(!reply){mesa_dc_free(d);r=RMI_ERR_NOMEM;}
                else{
                    memset(reply,0,len+8u);r=run(d,false,reply,len+8u,&uncertain);
                    uint64_t echo=0;memcpy(&echo,reply+len,8);
                    if(!r&&echo!=marker){uncertain=true;r=RMI_ERR_IO;}
                    if(!r)memcpy(data,reply,len);
                    kfree(reply);
                }
            }
        }
    }
    if(!uncertain){int ur=unmap(v.device,m->native,&uncertain);if(!r)r=ur;}
    return leave(r,uncertain);
}
#include "gpu_vk_frozen_buffers.inc"
int gpu_vk_resource_write(int owner,int64_t session,int64_t memory,uint64_t offset,const void *data,uint32_t len){return io(owner,session,memory,offset,(void*)data,len,true);}
int gpu_vk_resource_read(int owner,int64_t session,int64_t memory,uint64_t offset,void *data,uint32_t len){return io(owner,session,memory,offset,data,len,false);}
bool gpu_vk_resources_drop(int owner,int64_t session,bool host){
    bool uncertain=false;
    host=drop_images(owner,session,host,&uncertain);
    for(unsigned i=0;i<VRES_SLOTS;++i){struct vres_buffer *b=&buffers[i];if(!b->token||b->owner!=owner||b->session!=session)continue;
        if(host&&(b->refs||simple("vkDestroyBuffer",3,(uint64_t[]){b->device,b->native,0},false,&uncertain)))host=false;
        memset(b,0,sizeof(*b));
    }
    for(unsigned i=0;i<VRES_SLOTS;++i){struct vres_memory *m=&memories[i];if(!m->token||m->owner!=owner||m->session!=session)continue;
        if(host&&m->user_proc&&unmap(m->device,m->native,&uncertain))host=false;
        if(host&&simple("vkFreeMemory",3,(uint64_t[]){m->device,m->native,0},false,&uncertain))host=false;
        host_backing_release(m,host);memset(m,0,sizeof(*m));
    }
    return host&&!uncertain;
}
