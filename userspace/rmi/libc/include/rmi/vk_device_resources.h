/* SPDX-License-Identifier: MIT */
#ifndef LUOS_RMI_VK_DEVICE_RESOURCES_H
#define LUOS_RMI_VK_DEVICE_RESOURCES_H
#include <vulkan/vulkan_core.h>
#include "rmi.h"
#include <stdint.h>
#include <string.h>
#include <unistd.h>
#ifdef __cplusplus
extern "C" {
#endif
#define RMI_VK_DEVICE_RESOURCES_TAG UINT64_C(0x4c55564b44455631)
#define RMI_VK_RESOURCE_MAX (64ULL*1024*1024)
#define RMI_VK_RESOURCE_CHUNK (4u*1024u)
#define RMI_VK_RESOURCE_USAGE (VK_BUFFER_USAGE_TRANSFER_SRC_BIT|VK_BUFFER_USAGE_TRANSFER_DST_BIT|VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT|VK_BUFFER_USAGE_STORAGE_BUFFER_BIT|VK_BUFFER_USAGE_INDEX_BUFFER_BIT|VK_BUFFER_USAGE_VERTEX_BUFFER_BIT|VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT)
/* Application-local adapter for an existing managed device. No native VkDevice
 * leaves the trusted service. Storage must remain at a fixed address until
 * unbound, after destroying resources and releasing any transfer adapters. */
typedef struct rmi_vk_device_resources {
    uint64_t tag;
    int owner,status;
    int64_t session;
    rmi_space_t gpu;
    void *transfer_state;
} rmi_vk_device_resources_t;
static inline rmi_vk_device_resources_t *rmi_vk_device_resources_from(VkDevice device){
    rmi_vk_device_resources_t *p=(rmi_vk_device_resources_t*)(void*)device;
    return p&&p->tag==RMI_VK_DEVICE_RESOURCES_TAG&&p->owner==getpid()&&p->session>0&&p->gpu?p:NULL;
}
static inline int rmi_vk_device_resources_bind(rmi_vk_device_resources_t *p,int64_t session,VkDevice *handle){
    if(!p||!handle||session<=0)return RMI_ERR_INVAL;
    int owner=getpid();if(owner<=0)return RMI_ERR_ACCESS;
    rmi_space_t gpu=rmi_import(RMI_NAMED,"gpu_vk_resources");if(!gpu)return RMI_ERR_NOENT;
    memset(p,0,sizeof(*p));p->tag=RMI_VK_DEVICE_RESOURCES_TAG;p->owner=owner;p->session=session;p->gpu=gpu;
    *handle=(VkDevice)(void*)p;return RMI_OK;
}
static inline int rmi_vk_device_resources_unbind(rmi_vk_device_resources_t *p){
    if(!p||p->tag!=RMI_VK_DEVICE_RESOURCES_TAG)return RMI_ERR_INVAL;
    if(p->owner!=getpid())return RMI_ERR_ACCESS;
    if(p->transfer_state)return RMI_ERR_BUSY;
    memset(p,0,sizeof(*p));return RMI_OK;
}
static inline int rmi_vk_device_resources_status(const rmi_vk_device_resources_t *p){
    return !p||p->tag!=RMI_VK_DEVICE_RESOURCES_TAG?RMI_ERR_INVAL:p->owner!=getpid()?RMI_ERR_ACCESS:p->status;
}
static inline VkResult rmi_vk_device_resources_result(int rc){
    switch(rc){case RMI_OK:return VK_SUCCESS;case RMI_ERR_NOMEM:return VK_ERROR_OUT_OF_HOST_MEMORY;
    case RMI_ERR_NOSPACE:return VK_ERROR_TOO_MANY_OBJECTS;case RMI_ERR_NOIMPL:return VK_ERROR_FEATURE_NOT_PRESENT;
    case RMI_ERR_TIMEOUT:return VK_TIMEOUT;case RMI_ERR_IO:case RMI_ERR_CLOSED:return VK_ERROR_DEVICE_LOST;
    default:return VK_ERROR_UNKNOWN;}
}
static inline rmi_value_t rmi_vk_device_resource_int(int64_t v){rmi_value_t a;memset(&a,0,sizeof(a));a.type=RMI_INT;a.u.i=v;return a;}
static inline rmi_value_t rmi_vk_device_resource_bytes(const void *p,uint32_t len){rmi_value_t a;memset(&a,0,sizeof(a));a.type=RMI_BYTES;a.u.b.data=(uint8_t*)p;a.u.b.len=len;return a;}
static inline int rmi_vk_device_resource_token(uintptr_t bits,int64_t *token){if(!token||!bits||bits>INT64_MAX)return RMI_ERR_INVAL;*token=(int64_t)bits;return RMI_OK;}
static inline int rmi_vk_device_resource_call(rmi_vk_device_resources_t *p,const char *name,rmi_value_t *args,int n,int64_t *values,int want){
    rmi_value_t ret[3];memset(ret,0,sizeof(ret));int got=0,rc=rmi_call(p->gpu,name,args,n,ret,3,&got);
    if(!rc){if(got!=want)rc=RMI_ERR_PROTO;else for(int i=0;i<got;++i){if(ret[i].type!=RMI_INT){rc=RMI_ERR_PROTO;break;}values[i]=ret[i].u.i;}}
    p->status=rc;return rc;
}
static inline int rmi_vk_device_resource_zero(rmi_vk_device_resources_t *p,const char *name,rmi_value_t *args,int n){
    int64_t value=0;int rc=rmi_vk_device_resource_call(p,name,args,n,&value,1);if(!rc&&value)rc=RMI_ERR_PROTO;return p->status=rc;
}
static VKAPI_ATTR inline VkResult VKAPI_CALL rmi_vk_device_CreateBuffer(VkDevice device,const VkBufferCreateInfo *pCreateInfo,const VkAllocationCallbacks *pAllocator,VkBuffer *pBuffer){
    rmi_vk_device_resources_t *p=rmi_vk_device_resources_from(device);if(!p)return VK_ERROR_UNKNOWN;
    if(pBuffer)*pBuffer=VK_NULL_HANDLE;
    const VkBufferCreateInfo *i=pCreateInfo;
    if(!i||!pBuffer||i->sType!=VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO||!i->size||i->size>RMI_VK_RESOURCE_MAX||!i->usage){return rmi_vk_device_resources_result(p->status=RMI_ERR_INVAL);}
    if(pAllocator||i->pNext||i->flags||i->sharingMode!=VK_SHARING_MODE_EXCLUSIVE||i->queueFamilyIndexCount||i->pQueueFamilyIndices||(i->usage&~RMI_VK_RESOURCE_USAGE))return rmi_vk_device_resources_result(p->status=RMI_ERR_NOIMPL);
    rmi_value_t a[]={rmi_vk_device_resource_int(p->session),rmi_vk_device_resource_int((int64_t)i->size),rmi_vk_device_resource_int(i->usage)};
    int64_t token=0;int rc=rmi_vk_device_resource_call(p,"create_buffer",a,3,&token,1);
    if(!rc&&token<=0)rc=p->status=RMI_ERR_PROTO;
    if(!rc)*pBuffer=(VkBuffer)(uintptr_t)token;
    return rmi_vk_device_resources_result(rc);
}
static VKAPI_ATTR inline void VKAPI_CALL rmi_vk_device_DestroyBuffer(VkDevice device,VkBuffer buffer,const VkAllocationCallbacks *pAllocator){
    rmi_vk_device_resources_t *p=rmi_vk_device_resources_from(device);if(!p)return;
    if(!buffer){p->status=RMI_OK;return;}if(pAllocator){p->status=RMI_ERR_NOIMPL;return;}
    int64_t token;if(rmi_vk_device_resource_token((uintptr_t)buffer,&token)){p->status=RMI_ERR_INVAL;return;}
    rmi_value_t a[]={rmi_vk_device_resource_int(p->session),rmi_vk_device_resource_int(token)};
    rmi_vk_device_resource_zero(p,"destroy_buffer",a,2);
}
static VKAPI_ATTR inline void VKAPI_CALL rmi_vk_device_GetBufferMemoryRequirements(VkDevice device,VkBuffer buffer,VkMemoryRequirements *pMemoryRequirements){
    rmi_vk_device_resources_t *p=rmi_vk_device_resources_from(device);if(!p)return;
    int64_t token;if(!pMemoryRequirements||rmi_vk_device_resource_token((uintptr_t)buffer,&token)){p->status=RMI_ERR_INVAL;return;}
    rmi_value_t a[]={rmi_vk_device_resource_int(p->session),rmi_vk_device_resource_int(token)};int64_t values[3]={0};
    if(rmi_vk_device_resource_call(p,"requirements",a,2,values,3))return;
    if(values[0]<=0||values[1]<=0||values[2]<=0||values[2]>UINT32_MAX){p->status=RMI_ERR_PROTO;return;}
    pMemoryRequirements->size=(VkDeviceSize)values[0];pMemoryRequirements->alignment=(VkDeviceSize)values[1];pMemoryRequirements->memoryTypeBits=(uint32_t)values[2];
}
static inline int rmi_vk_device_dedicated_query(rmi_vk_device_resources_t *d,void *next,uintptr_t token,int image){
    if(!next)return RMI_OK;
    VkMemoryDedicatedRequirements *q=(VkMemoryDedicatedRequirements*)next;
    if(q->sType!=VK_STRUCTURE_TYPE_MEMORY_DEDICATED_REQUIREMENTS||q->pNext)return d->status=RMI_ERR_NOIMPL;
    q->prefersDedicatedAllocation=q->requiresDedicatedAllocation=VK_FALSE;
    rmi_value_t a[]={rmi_vk_device_resource_int(d->session),rmi_vk_device_resource_int(token),rmi_vk_device_resource_int(image)};
    int64_t v[2]={0};int rc=rmi_vk_device_resource_call(d,"dedicated_requirements",a,3,v,2);
    if(!rc){if((uint64_t)v[0]>1||(uint64_t)v[1]>1)return d->status=RMI_ERR_PROTO;
        q->prefersDedicatedAllocation=v[0];q->requiresDedicatedAllocation=v[1];}return rc;
}
static VKAPI_ATTR inline void VKAPI_CALL rmi_vk_device_GetBufferMemoryRequirements2(VkDevice device,const VkBufferMemoryRequirementsInfo2 *pInfo,VkMemoryRequirements2 *pMemoryRequirements){
    rmi_vk_device_resources_t *p=rmi_vk_device_resources_from(device);if(!p)return;
    if(!pInfo||!pMemoryRequirements||pInfo->sType!=VK_STRUCTURE_TYPE_BUFFER_MEMORY_REQUIREMENTS_INFO_2||pMemoryRequirements->sType!=VK_STRUCTURE_TYPE_MEMORY_REQUIREMENTS_2){p->status=RMI_ERR_INVAL;return;}
    memset(&pMemoryRequirements->memoryRequirements,0,sizeof(pMemoryRequirements->memoryRequirements));
    if(pInfo->pNext){p->status=RMI_ERR_NOIMPL;return;}
    if(rmi_vk_device_dedicated_query(p,pMemoryRequirements->pNext,(uintptr_t)pInfo->buffer,0))return;
    rmi_vk_device_GetBufferMemoryRequirements(device,pInfo->buffer,&pMemoryRequirements->memoryRequirements);
}
static VKAPI_ATTR inline VkResult VKAPI_CALL rmi_vk_device_AllocateMemory(VkDevice device,const VkMemoryAllocateInfo *pAllocateInfo,const VkAllocationCallbacks *pAllocator,VkDeviceMemory *pMemory){
    rmi_vk_device_resources_t *p=rmi_vk_device_resources_from(device);if(!p)return VK_ERROR_UNKNOWN;
    if(pMemory)*pMemory=VK_NULL_HANDLE;
    const VkMemoryAllocateInfo *i=pAllocateInfo;
    if(!i||!pMemory||i->sType!=VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO||!i->allocationSize||i->allocationSize>RMI_VK_RESOURCE_MAX||i->memoryTypeIndex>=32)return rmi_vk_device_resources_result(p->status=RMI_ERR_INVAL);
    if(pAllocator)return rmi_vk_device_resources_result(p->status=RMI_ERR_NOIMPL);
    const VkMemoryDedicatedAllocateInfo *ded=(const VkMemoryDedicatedAllocateInfo*)i->pNext;
    if(ded&&(ded->sType!=VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO||ded->pNext||(!ded->image==!ded->buffer)))
        return rmi_vk_device_resources_result(p->status=RMI_ERR_NOIMPL);
    rmi_value_t a[]={rmi_vk_device_resource_int(p->session),rmi_vk_device_resource_int((int64_t)i->allocationSize),rmi_vk_device_resource_int(i->memoryTypeIndex),
                     rmi_vk_device_resource_int(ded?(int64_t)(ded->image?(uintptr_t)ded->image:(uintptr_t)ded->buffer):0),rmi_vk_device_resource_int(ded&&ded->image)};
    int64_t token=0;int rc=rmi_vk_device_resource_call(p,ded?"allocate_dedicated":"allocate",a,ded?5:3,&token,1);if(!rc&&token<=0)rc=p->status=RMI_ERR_PROTO;
    if(!rc)*pMemory=(VkDeviceMemory)(uintptr_t)token;
    return rmi_vk_device_resources_result(rc);
}
/* Explicit coherent staging allocation. A standard allocation may back an
 * ordinary image; it cannot silently become an imported linear allocation.
 * The returned pointer is this process's mapping of the shared pages. */
static inline VkResult rmi_vk_device_AllocateSharedMemory(VkDevice device,const VkMemoryAllocateInfo *i,VkDeviceMemory *memory){
    rmi_vk_device_resources_t *p=rmi_vk_device_resources_from(device);if(!p)return VK_ERROR_UNKNOWN;
    if(memory)*memory=VK_NULL_HANDLE;
    if(!i||!memory||i->sType!=VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO||!i->allocationSize||i->allocationSize>(16u<<20)||i->memoryTypeIndex>=32)
        return rmi_vk_device_resources_result(p->status=RMI_ERR_INVAL);
    if(i->pNext)return rmi_vk_device_resources_result(p->status=RMI_ERR_NOIMPL);
    rmi_value_t a[]={rmi_vk_device_resource_int(p->session),rmi_vk_device_resource_int((int64_t)i->allocationSize),rmi_vk_device_resource_int(i->memoryTypeIndex)};
    int64_t token=0;int rc=rmi_vk_device_resource_call(p,"allocate_shared",a,3,&token,1);
    if(!rc&&token<=0)rc=p->status=RMI_ERR_PROTO;
    if(!rc)*memory=(VkDeviceMemory)(uintptr_t)token;
    return rmi_vk_device_resources_result(rc);
}
static VKAPI_ATTR inline VkResult VKAPI_CALL rmi_vk_device_MapMemory(VkDevice device,VkDeviceMemory memory,VkDeviceSize offset,VkDeviceSize size,VkMemoryMapFlags flags,void **data){
    rmi_vk_device_resources_t *p=rmi_vk_device_resources_from(device);if(!p)return VK_ERROR_UNKNOWN;
    if(data)*data=NULL;int64_t handle;
    if(!data||flags||offset>INT64_MAX||(size!=VK_WHOLE_SIZE&&(size>INT64_MAX||!size))||rmi_vk_device_resource_token((uintptr_t)memory,&handle))
        return rmi_vk_device_resources_result(p->status=RMI_ERR_INVAL);
    rmi_value_t a[]={rmi_vk_device_resource_int(p->session),rmi_vk_device_resource_int(handle),rmi_vk_device_resource_int((int64_t)offset),rmi_vk_device_resource_int(size==VK_WHOLE_SIZE?-1:(int64_t)size)};
    int64_t address=0;int rc=rmi_vk_device_resource_call(p,"map_shared",a,4,&address,1);
    if(!rc&&address<=0)rc=p->status=RMI_ERR_PROTO;
    if(!rc)*data=(void *)(uintptr_t)address;
    return rmi_vk_device_resources_result(rc);
}
static VKAPI_ATTR inline void VKAPI_CALL rmi_vk_device_UnmapMemory(VkDevice device,VkDeviceMemory memory){
    rmi_vk_device_resources_t *p=rmi_vk_device_resources_from(device);if(!p)return;
    int64_t handle;if(rmi_vk_device_resource_token((uintptr_t)memory,&handle)){p->status=RMI_ERR_INVAL;return;}
    rmi_value_t a[]={rmi_vk_device_resource_int(p->session),rmi_vk_device_resource_int(handle)};
    (void)rmi_vk_device_resource_zero(p,"unmap_shared",a,2);
}
static VKAPI_ATTR inline void VKAPI_CALL rmi_vk_device_FreeMemory(VkDevice device,VkDeviceMemory memory,const VkAllocationCallbacks *pAllocator){
    rmi_vk_device_resources_t *p=rmi_vk_device_resources_from(device);if(!p)return;
    if(!memory){p->status=RMI_OK;return;}if(pAllocator){p->status=RMI_ERR_NOIMPL;return;}
    int64_t token;if(rmi_vk_device_resource_token((uintptr_t)memory,&token)){p->status=RMI_ERR_INVAL;return;}
    rmi_value_t a[]={rmi_vk_device_resource_int(p->session),rmi_vk_device_resource_int(token)};rmi_vk_device_resource_zero(p,"free",a,2);
}
static VKAPI_ATTR inline VkResult VKAPI_CALL rmi_vk_device_BindBufferMemory(VkDevice device,VkBuffer buffer,VkDeviceMemory memory,VkDeviceSize memoryOffset){
    rmi_vk_device_resources_t *p=rmi_vk_device_resources_from(device);if(!p)return VK_ERROR_UNKNOWN;
    int64_t b,m;if(memoryOffset>INT64_MAX||rmi_vk_device_resource_token((uintptr_t)buffer,&b)||rmi_vk_device_resource_token((uintptr_t)memory,&m))return rmi_vk_device_resources_result(p->status=RMI_ERR_INVAL);
    rmi_value_t a[]={rmi_vk_device_resource_int(p->session),rmi_vk_device_resource_int(b),rmi_vk_device_resource_int(m),rmi_vk_device_resource_int(memoryOffset)};
    return rmi_vk_device_resources_result(rmi_vk_device_resource_zero(p,"bind",a,4));
}
/* Explicit host-coherent copy operations, not map-memory impersonation.
 * Offset/length checked again by the kernel on every chunk. No host address
 * or persistent pointer crosses RMI. A failure can leave completed chunks. */
static inline int rmi_vk_device_resources_write(VkDevice device,VkDeviceMemory memory,uint64_t offset,const void *data,uint64_t len){
    rmi_vk_device_resources_t *p=rmi_vk_device_resources_from(device);if(!p)return RMI_ERR_ACCESS;
    int64_t m;if(!len||!data||offset>RMI_VK_RESOURCE_MAX||len>RMI_VK_RESOURCE_MAX-offset||rmi_vk_device_resource_token((uintptr_t)memory,&m))return p->status=RMI_ERR_INVAL;
    for(uint64_t done=0;done<len;){uint32_t chunk=(uint32_t)((len-done)>RMI_VK_RESOURCE_CHUNK?RMI_VK_RESOURCE_CHUNK:len-done);
        rmi_value_t a[]={rmi_vk_device_resource_int(p->session),rmi_vk_device_resource_int(m),rmi_vk_device_resource_int(offset+done),rmi_vk_device_resource_bytes((const uint8_t*)data+done,chunk)};
        int rc=rmi_vk_device_resource_zero(p,"write",a,4);if(rc)return rc;done+=chunk;
    }return p->status=RMI_OK;
}
static inline int rmi_vk_device_resources_read(VkDevice device,VkDeviceMemory memory,uint64_t offset,void *data,uint64_t len){
    rmi_vk_device_resources_t *p=rmi_vk_device_resources_from(device);if(!p)return RMI_ERR_ACCESS;
    int64_t m;if(!len||!data||offset>RMI_VK_RESOURCE_MAX||len>RMI_VK_RESOURCE_MAX-offset||rmi_vk_device_resource_token((uintptr_t)memory,&m))return p->status=RMI_ERR_INVAL;
    for(uint64_t done=0;done<len;){uint32_t chunk=(uint32_t)((len-done)>RMI_VK_RESOURCE_CHUNK?RMI_VK_RESOURCE_CHUNK:len-done);
        rmi_value_t a[]={rmi_vk_device_resource_int(p->session),rmi_vk_device_resource_int(m),rmi_vk_device_resource_int(offset+done),rmi_vk_device_resource_int(chunk)},r;memset(&r,0,sizeof(r));int n=0;
        int rc=rmi_call(p->gpu,"read",a,4,&r,1,&n);
        if(!rc){if(n!=1||r.type!=RMI_BYTES||r.u.b.len!=chunk||!r.u.b.data)rc=RMI_ERR_PROTO;else memcpy((uint8_t*)data+done,r.u.b.data,chunk);}
        rmi_value_free(&r);if(rc)return p->status=rc;done+=chunk;
    }return p->status=RMI_OK;
}
static inline PFN_vkVoidFunction rmi_vk_device_resources_get_proc(const char *name){
    if(!name)return NULL;
#define RMI_VKR_PROC(n) if(!strcmp(name,"vk" #n)){PFN_vk##n f=rmi_vk_device_##n;return (PFN_vkVoidFunction)f;}
    RMI_VKR_PROC(CreateBuffer) RMI_VKR_PROC(DestroyBuffer) RMI_VKR_PROC(GetBufferMemoryRequirements)
    RMI_VKR_PROC(GetBufferMemoryRequirements2) RMI_VKR_PROC(AllocateMemory) RMI_VKR_PROC(FreeMemory) RMI_VKR_PROC(BindBufferMemory) RMI_VKR_PROC(MapMemory) RMI_VKR_PROC(UnmapMemory)
#undef RMI_VKR_PROC
    return NULL;
}
#ifdef __cplusplus
}
#endif
#endif
