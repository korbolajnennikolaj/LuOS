/* SPDX-License-Identifier: MIT */
#ifndef LUOS_VK_SHADER_STANDARD_H
#define LUOS_VK_SHADER_STANDARD_H
#include <rmi/vk_device_resources.h>
#include <rmi/vk_surface_draw.h>

static VKAPI_ATTR inline VkResult VKAPI_CALL rmi_vk_standard_CreateShaderModule(
    VkDevice device,const VkShaderModuleCreateInfo *pCreateInfo,const VkAllocationCallbacks *pAllocator,VkShaderModule *pShaderModule) {
    rmi_vk_device_resources_t *d=rmi_vk_device_resources_from(device);
    if(!d)return VK_ERROR_DEVICE_LOST;
    int rc=RMI_ERR_INVAL;VkResult result=VK_ERROR_INITIALIZATION_FAILED;
    if(pShaderModule)*pShaderModule=VK_NULL_HANDLE;
    if(!pCreateInfo || !pShaderModule || pCreateInfo->sType!=VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO ||
       !pCreateInfo->pCode || pCreateInfo->codeSize<20 || pCreateInfo->codeSize>4096 || (pCreateInfo->codeSize&3))goto done;
    if(pCreateInfo->pNext || pCreateInfo->flags || pAllocator){rc=RMI_ERR_NOIMPL;goto done;}
    {
        rmi_value_t a[]={rmi_vk_draw_int(d->session),rmi_vk_draw_bytes(pCreateInfo->pCode,(uint32_t)pCreateInfo->codeSize)},r[2]={{0}};
        int n=0;rc=rmi_call(rmi_import(RMI_NAMED,"gpu"),"vk_surface_shader_object",a,2,r,2,&n);
        if(!rc){
            if(n!=2 || r[0].type!=RMI_INT || r[1].type!=RMI_INT || (!r[0].u.i && r[1].u.i<=0))rc=RMI_ERR_PROTO;
            else {result=(VkResult)r[0].u.i;if(result==VK_SUCCESS)*pShaderModule=(VkShaderModule)(uintptr_t)r[1].u.i;}
        }
    }
done:
    __atomic_store_n(&d->status,rc,__ATOMIC_RELEASE);
    return rc?rmi_vk_device_resources_result(rc):result;
}
static VKAPI_ATTR inline void VKAPI_CALL rmi_vk_standard_DestroyShaderModule(
    VkDevice device,VkShaderModule shaderModule,const VkAllocationCallbacks *pAllocator) {
    rmi_vk_device_resources_t *d=rmi_vk_device_resources_from(device);if(!d)return;
    int rc=RMI_ERR_NOIMPL;
    if(!pAllocator){
        rmi_value_t a[]={rmi_vk_draw_int(d->session),rmi_vk_draw_int((int64_t)(uintptr_t)shaderModule)};
        rc=rmi_vk_draw_call(rmi_import(RMI_NAMED,"gpu"),"vk_surface_shader_object",a,2);
    }
    __atomic_store_n(&d->status,rc,__ATOMIC_RELEASE);
}
static inline PFN_vkVoidFunction rmi_vk_shader_get_proc(const char *name) {
    if(!name)return NULL;
    if(!strcmp(name,"vkCreateShaderModule")){PFN_vkCreateShaderModule f=rmi_vk_standard_CreateShaderModule;return (PFN_vkVoidFunction)f;}
    if(!strcmp(name,"vkDestroyShaderModule")){PFN_vkDestroyShaderModule f=rmi_vk_standard_DestroyShaderModule;return (PFN_vkVoidFunction)f;}
    return NULL;
}
#endif
