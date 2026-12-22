/* SPDX-License-Identifier: MIT */
#ifndef LUOS_VK_DRAW_DESCRIPTORS_H
#define LUOS_VK_DRAW_DESCRIPTORS_H
#include <rmi/vk_standard.h>
#include <rmi/vk_pipeline_standard.h>
#include <rmi/vk_descriptors.h>
#ifdef __cplusplus
extern "C" {
#endif
/* The pipeline layout is session-owned and identified by the same
 * managed pipeline token. This accessor does NOT create generic Vulkan
 * pipeline layouts or expose any native driver handle. */
static inline VkPipelineLayout rmi_vk_managed_pipeline_layout(VkPipeline pipeline){
    return (VkPipelineLayout)(uintptr_t)pipeline;
}
static inline VkResult rmi_vk_create_uniform_pipeline(VkDevice device,VkShaderModule vert,VkShaderModule frag,
    const rmi_vk_pipeline_state_t *state,VkDescriptorSetLayout layout,VkPipeline *out){
    rmi_vk_device_resources_t *d=rmi_vk_device_resources_from(device);if(!d)return VK_ERROR_DEVICE_LOST;
    if(out)*out=VK_NULL_HANDLE;
    int64_t vs,fs,lt;
    int r=!state||!out||rmi_vk_device_resource_token((uintptr_t)vert,&vs)||
        rmi_vk_device_resource_token((uintptr_t)frag,&fs)||rmi_vk_device_resource_token((uintptr_t)layout,&lt)?RMI_ERR_INVAL:RMI_OK;
    if(!r){
        rmi_value_t a[]={rmi_vk_draw_int(d->session),rmi_vk_draw_int(vs),rmi_vk_draw_int(fs),rmi_vk_draw_int(lt),
            rmi_vk_draw_bytes(state,sizeof(*state))},ret={0};
        rmi_space_t gpu=rmi_import(RMI_NAMED,"gpu");int n=0;
        r=gpu?rmi_call(gpu,"vk_surface_pipeline_uniform",a,5,&ret,1,&n):RMI_ERR_NOENT;
        if(!r){
            if(n!=1||ret.type!=RMI_INT||ret.u.i<=0)r=RMI_ERR_PROTO;
            else *out=(VkPipeline)(uintptr_t)ret.u.i;
        }
        rmi_value_free(&ret);
    }
    __atomic_store_n(&d->status,r,__ATOMIC_RELEASE);return rmi_vk_device_resources_result(r);
}
static VKAPI_ATTR inline void VKAPI_CALL rmi_vk_standard_CmdBindDescriptorSets(VkCommandBuffer commandBuffer,
    VkPipelineBindPoint pipelineBindPoint,VkPipelineLayout layout,uint32_t firstSet,uint32_t descriptorSetCount,
    const VkDescriptorSet *pDescriptorSets,uint32_t dynamicOffsetCount,const uint32_t *pDynamicOffsets){
    rmi_vk_standard_command_t *p=(rmi_vk_standard_command_t*)(void*)commandBuffer;
    if(!p||p->tag!=RMI_VK_STANDARD_COMMAND_TAG)return;
    int64_t st=0,lt=0;
    int r=p->owner!=getpid()?RMI_ERR_ACCESS:
        !p->gpu||p->session<=0||p->command<=0||p->pipeline<=0||
        rmi_vk_device_resource_token((uintptr_t)layout,&lt)||
        !pDescriptorSets||descriptorSetCount!=1||rmi_vk_device_resource_token((uintptr_t)pDescriptorSets[0],&st)?
        RMI_ERR_INVAL:(pipelineBindPoint!=VK_PIPELINE_BIND_POINT_GRAPHICS||firstSet||dynamicOffsetCount||pDynamicOffsets)?RMI_ERR_NOIMPL:RMI_OK;
    if(!r){
        rmi_value_t a[]={rmi_vk_draw_int(p->session),rmi_vk_draw_int(p->command),rmi_vk_draw_int(p->pipeline),rmi_vk_draw_int(st),rmi_vk_draw_int(lt)};
        r=rmi_vk_draw_call(p->gpu,"vk_surface_bind_set",a,lt==p->pipeline?4:5);
    }
    __atomic_store_n(&p->status,r,__ATOMIC_RELEASE);
}
static inline PFN_vkVoidFunction rmi_vk_draw_descriptors_get_proc(const char *name){
    if(name&&!strcmp(name,"vkCmdBindDescriptorSets")){
        PFN_vkCmdBindDescriptorSets f=rmi_vk_standard_CmdBindDescriptorSets;return (PFN_vkVoidFunction)f;
    }
    return NULL;
}
#ifdef __cplusplus
}
#endif
#endif
