/* SPDX-License-Identifier: MIT */
#ifndef LUOS_RMI_VK_TRANSFER_STANDARD_H
#define LUOS_RMI_VK_TRANSFER_STANDARD_H
#include <rmi/vk_device_resources.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Exact Khronos procedure signatures for the protected transfer profile.
 * One primary command buffer per allocation and submit, one region per copy,
 * no application semaphores/fences or pNext. QueueSubmit waits a private
 * native fence before returning. Objects remain pinned until reset/free.
 * The application must externally synchronize this adapter's device storage
 * and keep it alive until rmi_vk_transfer_unbind(). Handles are local proxies. */
#define RMI_VK_TRANSFER_TAG UINT64_C(0x4c55564b54524652)
#define RMI_VK_TRANSFER_CMD_TAG UINT64_C(0x4c55564b54434d44)
enum {RVT_FAMILY=0,RVT_POOL_CREATE,RVT_POOL_DESTROY,RVT_POOL_RESET,RVT_ALLOC,RVT_FREE,RVT_RESET,
      RVT_BEGIN,RVT_END,RVT_FILL,RVT_COPY,RVT_SUBMIT};
typedef struct rmi_vk_transfer_state rmi_vk_transfer_state_t;
typedef struct rmi_vk_transfer_command {
    uint64_t tag;
    rmi_vk_transfer_state_t *state;
    struct rmi_vk_transfer_command *next;
    int64_t token,pool;
    int status;
    int active;
} rmi_vk_transfer_command_t;
struct rmi_vk_transfer_state {
    uint64_t tag;
    rmi_vk_device_resources_t *device;
    rmi_space_t space;
    uint32_t family,allocated;
    int64_t pools[4];
    rmi_vk_transfer_command_t *commands;
};

static inline VkResult rmi_vk_transfer_result(int r) {
    return rmi_vk_device_resources_result(r);
}
static inline int rmi_vk_transfer_call(rmi_vk_transfer_state_t *s,unsigned op,const uint64_t *a,uint32_t count,int64_t *out) {
    if(!s||s->tag!=RMI_VK_TRANSFER_TAG||!s->device||s->device->owner!=getpid()||!s->space||count>6||(!a&&count))return RMI_ERR_INVAL;
    rmi_value_t args[3],ret;memset(args,0,sizeof(args));memset(&ret,0,sizeof(ret));args[0].type=RMI_INT;args[0].u.i=s->device->session;
    args[1].type=RMI_INT;args[1].u.i=op;
    uint64_t dummy=0;args[2].type=RMI_BYTES;args[2].u.b.data=(uint8_t*)(count?a:&dummy);args[2].u.b.len=count*8;
    int n=0,r=rmi_call(s->space,"call",args,3,&ret,1,&n);
    if(!r && (n!=1||ret.type!=RMI_INT||ret.u.i<0||(!out&&ret.u.i!=0)))r=RMI_ERR_PROTO;
    if(!r && out)*out=ret.u.i;
    __atomic_store_n(&s->device->status,r,__ATOMIC_RELEASE);return r;
}
static inline rmi_vk_transfer_state_t *rmi_vk_transfer_from(VkDevice device) {
    rmi_vk_device_resources_t *d=rmi_vk_device_resources_from(device);
    if(!d)return NULL;
    rmi_vk_transfer_state_t *s=(rmi_vk_transfer_state_t*)d->transfer_state;
    return s&&s->tag==RMI_VK_TRANSFER_TAG&&s->device==d?s:NULL;
}
static inline int rmi_vk_transfer_bind(VkDevice device,uint32_t *family) {
    rmi_vk_device_resources_t *d=rmi_vk_device_resources_from(device);
    if(!d||!family||d->transfer_state)return RMI_ERR_INVAL;
    rmi_vk_transfer_state_t *s=(rmi_vk_transfer_state_t*)calloc(1,sizeof(*s));if(!s)return RMI_ERR_NOMEM;
    s->tag=RMI_VK_TRANSFER_TAG;s->device=d;s->space=rmi_import(RMI_NAMED,"gpu_vk_transfer");
    if(!s->space){free(s);return RMI_ERR_NOENT;}
    int64_t actual=0;int r=rmi_vk_transfer_call(s,RVT_FAMILY,NULL,0,&actual);
    if(r||actual>UINT32_MAX){free(s);return r?r:RMI_ERR_PROTO;}
    s->family=(uint32_t)actual;d->transfer_state=s;*family=s->family;return RMI_OK;
}
static inline int rmi_vk_transfer_unbind(VkDevice device) {
    rmi_vk_transfer_state_t *s=rmi_vk_transfer_from(device);if(!s)return RMI_ERR_INVAL;
    int rc=RMI_OK;
    for(unsigned i=0;i<4;i++)if(s->pools[i]){
        int64_t token=s->pools[i];uint64_t a[]={(uint64_t)token};
        int r=rmi_vk_transfer_call(s,RVT_POOL_DESTROY,a,1,NULL);
        if(r&&r!=RMI_ERR_NOENT){if(!rc)rc=r;continue;}
        s->pools[i]=0;
        for(rmi_vk_transfer_command_t *c=s->commands;c;c=c->next)if(c->pool==token)c->active=0;
    }
    if(rc)return rc;
    rmi_vk_transfer_command_t *c=s->commands;
    while(c){rmi_vk_transfer_command_t *next=c->next;free(c);c=next;}
    s->device->transfer_state=NULL;s->tag=0;free(s);return rc;
}
static inline rmi_vk_transfer_command_t *rmi_vk_transfer_cmd(VkCommandBuffer command) {
    rmi_vk_transfer_command_t *c=(rmi_vk_transfer_command_t*)(void*)command;
    return c&&c->tag==RMI_VK_TRANSFER_CMD_TAG&&c->active&&c->state&&c->state->device->owner==getpid()?c:NULL;
}
static inline int rmi_vk_transfer_command_status(VkCommandBuffer command) {
    rmi_vk_transfer_command_t *c=rmi_vk_transfer_cmd(command);
    return c?c->status:RMI_ERR_NOENT;
}
static inline int rmi_vk_transfer_dev_status(rmi_vk_transfer_state_t *s,int rc) {
    if(s)__atomic_store_n(&s->device->status,rc,__ATOMIC_RELEASE);
    return rc;
}
static VKAPI_ATTR inline void VKAPI_CALL rmi_vk_transfer_GetDeviceQueue(VkDevice device,uint32_t queueFamilyIndex,uint32_t queueIndex,VkQueue *pQueue) {
    rmi_vk_transfer_state_t *s=rmi_vk_transfer_from(device);
    if(pQueue)*pQueue=VK_NULL_HANDLE;
    if(!s||!pQueue||queueFamilyIndex!=s->family||queueIndex!=0){rmi_vk_transfer_dev_status(s,RMI_ERR_INVAL);return;}
    *pQueue=(VkQueue)(void*)s;rmi_vk_transfer_dev_status(s,RMI_OK);
}
static VKAPI_ATTR inline VkResult VKAPI_CALL rmi_vk_transfer_CreateCommandPool(VkDevice device,const VkCommandPoolCreateInfo *pCreateInfo,const VkAllocationCallbacks *pAllocator,VkCommandPool *pCommandPool) {
    rmi_vk_transfer_state_t *s=rmi_vk_transfer_from(device);
    if(pCommandPool)*pCommandPool=VK_NULL_HANDLE;
    if(!s||!pCommandPool||!pCreateInfo||pAllocator||pCreateInfo->sType!=VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO||pCreateInfo->pNext)
        return rmi_vk_transfer_result(rmi_vk_transfer_dev_status(s,RMI_ERR_INVAL));
    unsigned slot=0;while(slot<4&&s->pools[slot])slot++;
    if(slot==4)return rmi_vk_transfer_result(rmi_vk_transfer_dev_status(s,RMI_ERR_BUSY));
    uint64_t a[]={pCreateInfo->queueFamilyIndex,pCreateInfo->flags};int64_t token=0;
    int r=rmi_vk_transfer_call(s,RVT_POOL_CREATE,a,2,&token);
    if(!r && token<=0)r=RMI_ERR_PROTO;
    if(!r){s->pools[slot]=token;*pCommandPool=(VkCommandPool)(uintptr_t)token;}
    return rmi_vk_transfer_result(rmi_vk_transfer_dev_status(s,r));
}
static VKAPI_ATTR inline void VKAPI_CALL rmi_vk_transfer_DestroyCommandPool(VkDevice device,VkCommandPool commandPool,const VkAllocationCallbacks *pAllocator) {
    rmi_vk_transfer_state_t *s=rmi_vk_transfer_from(device);
    if(!s||pAllocator){rmi_vk_transfer_dev_status(s,RMI_ERR_INVAL);return;}
    if(!commandPool){rmi_vk_transfer_dev_status(s,RMI_OK);return;}
    int64_t token=(int64_t)(uintptr_t)commandPool;uint64_t a[]={(uint64_t)token};
    int r=rmi_vk_transfer_call(s,RVT_POOL_DESTROY,a,1,NULL);if(!r){
        for(unsigned i=0;i<4;i++)if(s->pools[i]==token)s->pools[i]=0;
        for(rmi_vk_transfer_command_t *c=s->commands;c;c=c->next)if(c->pool==token)c->active=0;
    }
}
static VKAPI_ATTR inline VkResult VKAPI_CALL rmi_vk_transfer_ResetCommandPool(VkDevice device,VkCommandPool commandPool,VkCommandPoolResetFlags flags) {
    rmi_vk_transfer_state_t *s=rmi_vk_transfer_from(device);uint64_t a[]={(uint64_t)(uintptr_t)commandPool,flags};
    int r=rmi_vk_transfer_call(s,RVT_POOL_RESET,a,2,NULL);
    if(!r)for(rmi_vk_transfer_command_t *c=s->commands;c;c=c->next)if(c->pool==(int64_t)a[0])c->status=0;
    return rmi_vk_transfer_result(r);
}
static VKAPI_ATTR inline VkResult VKAPI_CALL rmi_vk_transfer_AllocateCommandBuffers(VkDevice device,const VkCommandBufferAllocateInfo *pAllocateInfo,VkCommandBuffer *pCommandBuffers) {
    rmi_vk_transfer_state_t *s=rmi_vk_transfer_from(device);
    if(pCommandBuffers)*pCommandBuffers=VK_NULL_HANDLE;
    if(!s||!pAllocateInfo||!pCommandBuffers||pAllocateInfo->sType!=VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO||
        pAllocateInfo->pNext||pAllocateInfo->level!=VK_COMMAND_BUFFER_LEVEL_PRIMARY||pAllocateInfo->commandBufferCount!=1)
        return rmi_vk_transfer_result(rmi_vk_transfer_dev_status(s,RMI_ERR_INVAL));
    if(s->allocated>=1024)return rmi_vk_transfer_result(rmi_vk_transfer_dev_status(s,RMI_ERR_NOMEM));
    rmi_vk_transfer_command_t *c=(rmi_vk_transfer_command_t*)calloc(1,sizeof(*c));
    if(!c)return rmi_vk_transfer_result(rmi_vk_transfer_dev_status(s,RMI_ERR_NOMEM));
    uint64_t a[]={(uint64_t)(uintptr_t)pAllocateInfo->commandPool};int64_t token=0;
    int r=rmi_vk_transfer_call(s,RVT_ALLOC,a,1,&token);
    if(r||token<=0){free(c);return rmi_vk_transfer_result(r?r:RMI_ERR_PROTO);}
    c->tag=RMI_VK_TRANSFER_CMD_TAG;c->active=1;c->token=token;c->pool=(int64_t)a[0];
    c->state=s;c->next=s->commands;s->commands=c;s->allocated++;
    *pCommandBuffers=(VkCommandBuffer)(void*)c;return VK_SUCCESS;
}
static VKAPI_ATTR inline void VKAPI_CALL rmi_vk_transfer_FreeCommandBuffers(VkDevice device,VkCommandPool commandPool,uint32_t commandBufferCount,const VkCommandBuffer *pCommandBuffers) {
    rmi_vk_transfer_state_t *s=rmi_vk_transfer_from(device);
    if(!s||(!pCommandBuffers&&commandBufferCount)||commandBufferCount>4){rmi_vk_transfer_dev_status(s,RMI_ERR_INVAL);return;}
    rmi_vk_transfer_dev_status(s,RMI_OK);
    for(uint32_t i=0;i<commandBufferCount;i++) {
        if(!pCommandBuffers[i])continue;
        rmi_vk_transfer_command_t *c=rmi_vk_transfer_cmd(pCommandBuffers[i]);
        if(!c||c->state!=s||c->pool!=(int64_t)(uintptr_t)commandPool){rmi_vk_transfer_dev_status(s,RMI_ERR_INVAL);return;}
        uint64_t a[]={(uint64_t)c->token,(uint64_t)c->pool};
        int r=rmi_vk_transfer_call(s,RVT_FREE,a,2,NULL);if(r)return;c->active=0;
    }
}
static VKAPI_ATTR inline VkResult VKAPI_CALL rmi_vk_transfer_ResetCommandBuffer(VkCommandBuffer commandBuffer,VkCommandBufferResetFlags flags) {
    rmi_vk_transfer_command_t *c=rmi_vk_transfer_cmd(commandBuffer);if(!c)return VK_ERROR_INITIALIZATION_FAILED;
    uint64_t a[]={(uint64_t)c->token,flags};c->status=rmi_vk_transfer_call(c->state,RVT_RESET,a,2,NULL);
    return rmi_vk_transfer_result(c->status);
}
static VKAPI_ATTR inline VkResult VKAPI_CALL rmi_vk_transfer_BeginCommandBuffer(VkCommandBuffer commandBuffer,const VkCommandBufferBeginInfo *pBeginInfo) {
    rmi_vk_transfer_command_t *c=rmi_vk_transfer_cmd(commandBuffer);if(!c)return VK_ERROR_INITIALIZATION_FAILED;
    if(!pBeginInfo||pBeginInfo->sType!=VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO||pBeginInfo->pNext||pBeginInfo->pInheritanceInfo)
        return rmi_vk_transfer_result(c->status=RMI_ERR_INVAL);
    uint64_t a[]={(uint64_t)c->token,pBeginInfo->flags};c->status=rmi_vk_transfer_call(c->state,RVT_BEGIN,a,2,NULL);
    return rmi_vk_transfer_result(c->status);
}
static VKAPI_ATTR inline void VKAPI_CALL rmi_vk_transfer_CmdFillBuffer(VkCommandBuffer commandBuffer,VkBuffer dstBuffer,VkDeviceSize dstOffset,VkDeviceSize size,uint32_t data) {
    rmi_vk_transfer_command_t *c=rmi_vk_transfer_cmd(commandBuffer);if(!c||c->status)return;
    uint64_t a[]={(uint64_t)c->token,(uint64_t)(uintptr_t)dstBuffer,dstOffset,size,data};
    c->status=rmi_vk_transfer_call(c->state,RVT_FILL,a,5,NULL);
}
static VKAPI_ATTR inline void VKAPI_CALL rmi_vk_transfer_CmdCopyBuffer(VkCommandBuffer commandBuffer,VkBuffer srcBuffer,VkBuffer dstBuffer,uint32_t regionCount,const VkBufferCopy *pRegions) {
    rmi_vk_transfer_command_t *c=rmi_vk_transfer_cmd(commandBuffer);if(!c||c->status)return;
    if(regionCount!=1||!pRegions){c->status=RMI_ERR_NOIMPL;return;}
    uint64_t a[]={(uint64_t)c->token,(uint64_t)(uintptr_t)srcBuffer,(uint64_t)(uintptr_t)dstBuffer,pRegions->srcOffset,pRegions->dstOffset,pRegions->size};
    c->status=rmi_vk_transfer_call(c->state,RVT_COPY,a,6,NULL);
}
static VKAPI_ATTR inline VkResult VKAPI_CALL rmi_vk_transfer_EndCommandBuffer(VkCommandBuffer commandBuffer) {
    rmi_vk_transfer_command_t *c=rmi_vk_transfer_cmd(commandBuffer);if(!c)return VK_ERROR_INITIALIZATION_FAILED;
    if(c->status)return rmi_vk_transfer_result(c->status);
    uint64_t a[]={(uint64_t)c->token};c->status=rmi_vk_transfer_call(c->state,RVT_END,a,1,NULL);return rmi_vk_transfer_result(c->status);
}
static VKAPI_ATTR inline VkResult VKAPI_CALL rmi_vk_transfer_QueueSubmit(VkQueue queue,uint32_t submitCount,const VkSubmitInfo *pSubmits,VkFence fence) {
    rmi_vk_transfer_state_t *s=(rmi_vk_transfer_state_t*)(void*)queue;
    if(!s||s->tag!=RMI_VK_TRANSFER_TAG||!s->device||s->device->owner!=getpid())return VK_ERROR_INITIALIZATION_FAILED;
    if(submitCount!=1||!pSubmits||fence||pSubmits->sType!=VK_STRUCTURE_TYPE_SUBMIT_INFO||pSubmits->pNext||
        pSubmits->waitSemaphoreCount||pSubmits->signalSemaphoreCount||pSubmits->commandBufferCount!=1||!pSubmits->pCommandBuffers)
        return rmi_vk_transfer_result(rmi_vk_transfer_dev_status(s,RMI_ERR_NOIMPL));
    rmi_vk_transfer_command_t *c=rmi_vk_transfer_cmd(pSubmits->pCommandBuffers[0]);
    if(!c||c->state!=s||c->status)return rmi_vk_transfer_result(rmi_vk_transfer_dev_status(s,RMI_ERR_INVAL));
    uint64_t a[]={(uint64_t)c->token};c->status=rmi_vk_transfer_call(s,RVT_SUBMIT,a,1,NULL);
    return rmi_vk_transfer_result(c->status);
}
#define RVT_PROC(name) if(!strcmp(n,"vk"#name)){PFN_vk##name f=rmi_vk_transfer_##name;return (PFN_vkVoidFunction)f;}
static inline PFN_vkVoidFunction rmi_vk_transfer_get_proc(const char *n) {
    if(!n)return NULL;
    RVT_PROC(CreateCommandPool)
    RVT_PROC(DestroyCommandPool)
    RVT_PROC(ResetCommandPool)
    RVT_PROC(AllocateCommandBuffers)
    RVT_PROC(FreeCommandBuffers)
    RVT_PROC(ResetCommandBuffer)
    RVT_PROC(BeginCommandBuffer)
    RVT_PROC(EndCommandBuffer)
    RVT_PROC(CmdFillBuffer)
    RVT_PROC(CmdCopyBuffer)
    RVT_PROC(QueueSubmit)
    return NULL;
}
#undef RVT_PROC
#ifdef __cplusplus
}
#endif
#endif
