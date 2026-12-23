/* SPDX-License-Identifier: MIT */
#ifndef RMI_VK_BOUNDED_SHADER_H
#define RMI_VK_BOUNDED_SHADER_H
#include <rmi/vk_shader_standard.h>
#include <rmi/vk_bounded_wire.h>
static VKAPI_ATTR inline VkResult VKAPI_CALL rmi_vk_bounded_CreateShaderModule(VkDevice h,const VkShaderModuleCreateInfo *i,const VkAllocationCallbacks *a,VkShaderModule *out){
    rmi_vk_device_resources_t *d=rmi_vk_device_resources_from(h);if(!d)return VK_ERROR_DEVICE_LOST;if(!out)return VK_ERROR_INITIALIZATION_FAILED;*out=VK_NULL_HANDLE;
    if(!i||!i->pCode||i->sType!=VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO||i->codeSize<20||(i->codeSize&3))return rmi_vk_device_resources_result(d->status=RMI_ERR_INVAL);
    if(i->pNext||a||i->flags||i->codeSize>4u*LUOS_BOUNDED_WORDS)return rmi_vk_device_resources_result(d->status=RMI_ERR_NOIMPL);
    rmi_space_t space=rmi_import(RMI_NAMED,"gpu_vk_descriptors");if(!space)return rmi_vk_device_resources_result(d->status=RMI_ERR_NOENT);
    rmi_value_t args[]={rmi_vk_device_resource_int(d->session),rmi_vk_device_resource_bytes(i->pCode,(uint32_t)i->codeSize)},ret={0};int nr=0;
    int rc=rmi_call(space,"profile_module",args,2,&ret,1,&nr);
    if(!rc&&(nr!=1||ret.type!=RMI_INT||ret.u.i<=0))rc=RMI_ERR_PROTO;
    if(!rc)*out=(VkShaderModule)(uintptr_t)ret.u.i;
    __atomic_store_n(&d->status,rc,__ATOMIC_RELEASE);return rmi_vk_device_resources_result(rc);
}
static VKAPI_ATTR inline void VKAPI_CALL rmi_vk_bounded_DestroyShaderModule(VkDevice h,VkShaderModule module,const VkAllocationCallbacks *a){
    rmi_vk_device_resources_t *d=rmi_vk_device_resources_from(h);if(!d||!module)return;
    if(a){__atomic_store_n(&d->status,RMI_ERR_NOIMPL,__ATOMIC_RELEASE);return;}
    rmi_space_t space=rmi_import(RMI_NAMED,"gpu_vk_descriptors");
    rmi_value_t args[]={rmi_vk_device_resource_int(d->session),rmi_vk_device_resource_int((int64_t)(uintptr_t)module)},out={0};int n=0;
    int rc=space?rmi_call(space,"profile_destroy",args,2,&out,1,&n):RMI_ERR_NOENT;
    if(!rc&&(n!=1||out.type!=RMI_INT||out.u.i))rc=RMI_ERR_PROTO;__atomic_store_n(&d->status,rc,__ATOMIC_RELEASE);
}
static inline PFN_vkVoidFunction rmi_vk_bounded_shader_get_proc(const char *name){
    if(!name)return NULL;
    if(!strcmp(name,"vkCreateShaderModule")){PFN_vkCreateShaderModule f=rmi_vk_bounded_CreateShaderModule;return (PFN_vkVoidFunction)f;}
    if(!strcmp(name,"vkDestroyShaderModule")){PFN_vkDestroyShaderModule f=rmi_vk_bounded_DestroyShaderModule;return (PFN_vkVoidFunction)f;}
    return NULL;
}
#endif
