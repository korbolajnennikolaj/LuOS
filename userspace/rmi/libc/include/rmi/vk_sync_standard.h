/* SPDX-License-Identifier: MIT */
#ifndef LUOS_VK_SYNC_STANDARD_H
#define LUOS_VK_SYNC_STANDARD_H
#include <rmi/vk_standard.h>
#include <rmi/vk_transfer_standard.h>
#ifdef __cplusplus
extern "C" {
#endif
/* Bounded native wait and managed extension disclosure. No application
 * supplied VkQueue/VkDevice value reaches the trusted host. */
enum { RMI_VK_SYNC_CHECK=0,RMI_VK_SYNC_DEVICE_IDLE,RMI_VK_SYNC_QUEUE_IDLE,RMI_VK_SYNC_GET_QUEUE };
static inline int rmi_vk_sync_call(int64_t session,int op,uint32_t family,uint32_t index){
    if(session<=0)return RMI_ERR_INVAL;
    rmi_space_t sp=rmi_import(RMI_NAMED,"gpu_vk_sync");if(!sp)return RMI_ERR_NOENT;
    rmi_value_t a[]={rmi_vk_device_resource_int(session),rmi_vk_device_resource_int(op),rmi_vk_device_resource_int(family),rmi_vk_device_resource_int(index)},r;
    memset(&r,0,sizeof(r));int n=0,status=rmi_call(sp,"call",a,4,&r,1,&n);
    if(!status&&(n!=1||r.type!=RMI_INT||r.u.i))status=RMI_ERR_PROTO;
    return status;
}
static inline VkResult rmi_vk_sync_result(int status){return status==RMI_ERR_TIMEOUT?VK_ERROR_DEVICE_LOST:rmi_vk_device_resources_result(status);}
static inline rmi_vk_transfer_state_t *rmi_vk_sync_queue(VkQueue queue){
    rmi_vk_transfer_state_t *s=(rmi_vk_transfer_state_t*)(void*)queue;
    if(!s||s->tag!=RMI_VK_TRANSFER_TAG||!s->device)return NULL;
    return rmi_vk_transfer_from((VkDevice)(void*)s->device)==s?s:NULL;
}
static VKAPI_ATTR inline void VKAPI_CALL rmi_vk_sync_GetDeviceQueue(VkDevice device,uint32_t queueFamilyIndex,uint32_t queueIndex,VkQueue *pQueue){
    rmi_vk_device_resources_t *d=rmi_vk_device_resources_from(device);if(pQueue)*pQueue=VK_NULL_HANDLE;if(!d)return;
    rmi_vk_transfer_state_t *s=rmi_vk_transfer_from(device);
    int r=!s||!pQueue||queueFamilyIndex!=s->family||queueIndex?RMI_ERR_INVAL:rmi_vk_sync_call(d->session,RMI_VK_SYNC_GET_QUEUE,queueFamilyIndex,queueIndex);
    if(!r)*pQueue=(VkQueue)(void*)s;
    __atomic_store_n(&d->status,r,__ATOMIC_RELEASE);
}
static VKAPI_ATTR inline VkResult VKAPI_CALL rmi_vk_sync_DeviceWaitIdle(VkDevice device){
    rmi_vk_device_resources_t *d=rmi_vk_device_resources_from(device);if(!d)return VK_ERROR_INITIALIZATION_FAILED;
    int r=rmi_vk_sync_call(d->session,RMI_VK_SYNC_DEVICE_IDLE,0,0);__atomic_store_n(&d->status,r,__ATOMIC_RELEASE);return rmi_vk_sync_result(r);
}
static VKAPI_ATTR inline VkResult VKAPI_CALL rmi_vk_sync_QueueWaitIdle(VkQueue queue){
    rmi_vk_transfer_state_t *s=rmi_vk_sync_queue(queue);if(!s)return VK_ERROR_INITIALIZATION_FAILED;
    int r=rmi_vk_sync_call(s->device->session,RMI_VK_SYNC_QUEUE_IDLE,0,0);__atomic_store_n(&s->device->status,r,__ATOMIC_RELEASE);return rmi_vk_sync_result(r);
}
static VKAPI_ATTR inline VkResult VKAPI_CALL rmi_vk_sync_EnumerateDeviceExtensionProperties(VkPhysicalDevice physicalDevice,const char *pLayerName,uint32_t *pPropertyCount,VkExtensionProperties *pProperties){
    (void)pProperties;rmi_vk_standard_physical_t *p=(rmi_vk_standard_physical_t*)(void*)physicalDevice;
    if(!p||p->tag!=RMI_VK_STANDARD_PHYSICAL_TAG)return VK_ERROR_INITIALIZATION_FAILED;
    int r=p->owner!=getpid()?RMI_ERR_ACCESS:!pPropertyCount?RMI_ERR_INVAL:rmi_vk_sync_call(p->session,RMI_VK_SYNC_CHECK,0,0);
    if(!r&&pLayerName){__atomic_store_n(&p->status,RMI_ERR_NOIMPL,__ATOMIC_RELEASE);return VK_ERROR_LAYER_NOT_PRESENT;}
    if(!r)*pPropertyCount=0; /* The managed SDK advertises no device extensions. */
    __atomic_store_n(&p->status,r,__ATOMIC_RELEASE);return r?VK_ERROR_INITIALIZATION_FAILED:VK_SUCCESS;
}
static inline PFN_vkVoidFunction rmi_vk_sync_get_physical_proc(const char *name){
    if(name&&!strcmp(name,"vkEnumerateDeviceExtensionProperties")){PFN_vkEnumerateDeviceExtensionProperties f=rmi_vk_sync_EnumerateDeviceExtensionProperties;return (PFN_vkVoidFunction)f;}
    return NULL;
}
static inline PFN_vkVoidFunction rmi_vk_sync_get_device_proc(const char *name){
    if(!name)return NULL;
#define RMI_VK_SYNC_PROC(x) if(!strcmp(name,"vk"#x)){PFN_vk##x f=rmi_vk_sync_##x;return (PFN_vkVoidFunction)f;}
    RMI_VK_SYNC_PROC(GetDeviceQueue) RMI_VK_SYNC_PROC(DeviceWaitIdle) RMI_VK_SYNC_PROC(QueueWaitIdle)
#undef RMI_VK_SYNC_PROC
    return NULL;
}
#ifdef __cplusplus
}
#endif
#endif
