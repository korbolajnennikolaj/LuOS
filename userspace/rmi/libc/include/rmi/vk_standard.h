/* SPDX-License-Identifier: MIT */
#ifndef LUOS_RMI_VK_STANDARD_H
#define LUOS_RMI_VK_STANDARD_H
#include <vulkan/vulkan_core.h>
#include <rmi/vk_graph_call.h>
#include <rmi/vk_surface_draw.h>
#include <rmi/vk_pipeline_standard.h>
#include <string.h>
#include <unistd.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Typed procedure adapters for an already opened managed RMI surface.
 * These are application-local dispatchable handle wrappers, not native ICD
 * handles. Keep their storage alive, at a stable address, until unbound.
 * Do not pass these handles to a Vulkan loader, driver, different process,
 * or incompatible handle type. The kernel still checks actual ownership
 * and recording state on each RMI call; this wrapper grants no authority.
 * The supported draw profile prebinds pipeline and push-constant matrix.
 * Void procedures preserve their separate RMI status in the wrapper. */
#define RMI_VK_STANDARD_PHYSICAL_TAG UINT64_C(0x4c55564b50585931)
#define RMI_VK_STANDARD_COMMAND_TAG  UINT64_C(0x4c55564b434d4431)
typedef struct rmi_vk_standard_physical {
    uint64_t tag;
    int owner,status;
    int64_t session;
} rmi_vk_standard_physical_t;
typedef struct rmi_vk_standard_command {
    uint64_t tag;
    int owner,status;
    int64_t session;
    rmi_space_t gpu;
    int64_t command,pipeline;
    float matrix[16];
} rmi_vk_standard_command_t;

static inline int rmi_vk_standard_physical_bind(rmi_vk_standard_physical_t *p,int64_t session,VkPhysicalDevice *handle) {
    if(!p||!handle||session<=0)return RMI_ERR_INVAL;
    int owner=getpid();if(owner<=0)return RMI_ERR_ACCESS;
    memset(p,0,sizeof(*p));p->tag=RMI_VK_STANDARD_PHYSICAL_TAG;p->owner=owner;p->session=session;
    *handle=(VkPhysicalDevice)(void*)p;return RMI_OK;
}
static inline int rmi_vk_standard_command_bind(rmi_vk_standard_command_t *p,rmi_space_t gpu,int64_t session,int64_t command,int64_t pipeline,const float matrix[16],VkCommandBuffer *handle) {
    if(!p||!handle||!gpu||!matrix||session<=0||command<=0||pipeline<=0)return RMI_ERR_INVAL;
    int owner=getpid();if(owner<=0)return RMI_ERR_ACCESS;
    memset(p,0,sizeof(*p));p->tag=RMI_VK_STANDARD_COMMAND_TAG;p->owner=owner;p->session=session;
    p->gpu=gpu;p->command=command;p->pipeline=pipeline;memcpy(p->matrix,matrix,sizeof(p->matrix));
    *handle=(VkCommandBuffer)(void*)p;return RMI_OK;
}
static inline void rmi_vk_standard_physical_unbind(rmi_vk_standard_physical_t *p) {if(p)memset(p,0,sizeof(*p));}
static inline void rmi_vk_standard_command_unbind(rmi_vk_standard_command_t *p) {if(p)memset(p,0,sizeof(*p));}
static inline int rmi_vk_standard_physical_status(const rmi_vk_standard_physical_t *p) {
    return !p||p->tag!=RMI_VK_STANDARD_PHYSICAL_TAG?RMI_ERR_INVAL:p->owner!=getpid()?RMI_ERR_ACCESS:__atomic_load_n(&p->status,__ATOMIC_ACQUIRE);
}
static inline int rmi_vk_standard_command_status(const rmi_vk_standard_command_t *p) {
    return !p||p->tag!=RMI_VK_STANDARD_COMMAND_TAG?RMI_ERR_INVAL:p->owner!=getpid()?RMI_ERR_ACCESS:__atomic_load_n(&p->status,__ATOMIC_ACQUIRE);
}
static inline void rmi_vk_standard_query(VkPhysicalDevice handle,const char *name,void *root) {
    /* Vulkan has undefined behavior for invalid application-local pointer
     * handles. For a live wrapper check type and origin before transport. */
    rmi_vk_standard_physical_t *p=(rmi_vk_standard_physical_t*)(void*)handle;
    if(!p||p->tag!=RMI_VK_STANDARD_PHYSICAL_TAG)return;
    int rc=p->owner!=getpid()?RMI_ERR_ACCESS:!root||p->session<=0?RMI_ERR_INVAL:rmi_vk_surface_query_graph(p->session,name,root);
    __atomic_store_n(&p->status,rc,__ATOMIC_RELEASE);
}
static VKAPI_ATTR inline void VKAPI_CALL rmi_vk_standard_GetPhysicalDeviceFeatures2(VkPhysicalDevice physicalDevice,VkPhysicalDeviceFeatures2 *pFeatures) {
    rmi_vk_standard_query(physicalDevice,"vkGetPhysicalDeviceFeatures2",pFeatures);
}
static VKAPI_ATTR inline void VKAPI_CALL rmi_vk_standard_GetPhysicalDeviceProperties2(VkPhysicalDevice physicalDevice,VkPhysicalDeviceProperties2 *pProperties) {
    rmi_vk_standard_query(physicalDevice,"vkGetPhysicalDeviceProperties2",pProperties);
}
/* Bind a session-owned graphics pipeline variant, not a transfer command
 * buffer or a native VkPipeline from another driver/device. The prior
 * wrapper state changes only after the actual protected command succeeds. */
static VKAPI_ATTR inline void VKAPI_CALL rmi_vk_standard_CmdBindPipeline(VkCommandBuffer commandBuffer,VkPipelineBindPoint pipelineBindPoint,VkPipeline pipeline) {
    rmi_vk_standard_command_t *p=(rmi_vk_standard_command_t*)(void*)commandBuffer;
    if(!p||p->tag!=RMI_VK_STANDARD_COMMAND_TAG)return;
    uintptr_t token=(uintptr_t)pipeline;
    int rc=p->owner!=getpid()?RMI_ERR_ACCESS:
        !p->gpu||p->session<=0||p->command<=0||!token||token>INT64_MAX?RMI_ERR_INVAL:
        pipelineBindPoint!=VK_PIPELINE_BIND_POINT_GRAPHICS?RMI_ERR_NOIMPL:
        rmi_vk_bind_managed_pipeline(p->gpu,p->session,p->command,pipeline);
    if(!rc)p->pipeline=(int64_t)token;
    __atomic_store_n(&p->status,rc,__ATOMIC_RELEASE);
}
static VKAPI_ATTR inline void VKAPI_CALL rmi_vk_standard_CmdDraw(VkCommandBuffer commandBuffer,uint32_t vertexCount,uint32_t instanceCount,uint32_t firstVertex,uint32_t firstInstance) {
    rmi_vk_standard_command_t *p=(rmi_vk_standard_command_t*)(void*)commandBuffer;
    if(!p||p->tag!=RMI_VK_STANDARD_COMMAND_TAG)return;
    int rc=p->owner!=getpid()?RMI_ERR_ACCESS:rmi_vk_draw_instanced(p->gpu,p->session,p->command,p->pipeline,vertexCount,instanceCount,firstVertex,firstInstance,p->matrix);
    __atomic_store_n(&p->status,rc,__ATOMIC_RELEASE);
}
static VKAPI_ATTR inline void VKAPI_CALL rmi_vk_standard_CmdDrawIndexed(VkCommandBuffer commandBuffer,uint32_t indexCount,uint32_t instanceCount,uint32_t firstIndex,int32_t vertexOffset,uint32_t firstInstance) {
    rmi_vk_standard_command_t *p=(rmi_vk_standard_command_t*)(void*)commandBuffer;
    if(!p||p->tag!=RMI_VK_STANDARD_COMMAND_TAG)return;
    int rc=p->owner!=getpid()?RMI_ERR_ACCESS:rmi_vk_draw_indexed(p->gpu,p->session,p->command,p->pipeline,indexCount,instanceCount,firstIndex,vertexOffset,firstInstance,p->matrix);
    __atomic_store_n(&p->status,rc,__ATOMIC_RELEASE);
}
/* This resolver exposes only implemented adapters. It is not
 * vkGetInstanceProcAddr or vkGetDeviceProcAddr, does not negotiate native
 * extensions, and does not imply any Vulkan core/conformance level. */
#include <rmi/vk_query.h>
static inline PFN_vkVoidFunction rmi_vk_standard_get_proc(const char *name) {
    if(!name)return NULL;
    PFN_vkVoidFunction query=rmi_vk_query_get_proc(name);if(query)return query;
    if(!strcmp(name,"vkGetPhysicalDeviceFeatures2")){
        PFN_vkGetPhysicalDeviceFeatures2 f=rmi_vk_standard_GetPhysicalDeviceFeatures2;return (PFN_vkVoidFunction)f;
    }
    if(!strcmp(name,"vkGetPhysicalDeviceProperties2")){
        PFN_vkGetPhysicalDeviceProperties2 f=rmi_vk_standard_GetPhysicalDeviceProperties2;return (PFN_vkVoidFunction)f;
    }
    if(!strcmp(name,"vkCmdBindPipeline")){
        PFN_vkCmdBindPipeline f=rmi_vk_standard_CmdBindPipeline;return (PFN_vkVoidFunction)f;
    }
    if(!strcmp(name,"vkCmdDraw")){
        PFN_vkCmdDraw f=rmi_vk_standard_CmdDraw;return (PFN_vkVoidFunction)f;
    }
    if(!strcmp(name,"vkCmdDrawIndexed")){
        PFN_vkCmdDrawIndexed f=rmi_vk_standard_CmdDrawIndexed;return (PFN_vkVoidFunction)f;
    }
    return NULL;
}
#ifdef __cplusplus
}
#endif
#endif
