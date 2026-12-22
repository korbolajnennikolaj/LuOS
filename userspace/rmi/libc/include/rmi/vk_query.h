/* SPDX-License-Identifier: MIT */
#ifndef LUOS_VK_QUERY_H
#define LUOS_VK_QUERY_H
/* Included by vk_standard.h after the managed physical handle declaration.
 * These are backend discovery results, not claims about the managed
 * application's admitted feature/extension set. */
#include <rmi/vk_query_wire.h>

static inline int rmi_vk_query_call(rmi_vk_standard_physical_t *p,int op,int64_t format,int64_t type,
    int64_t tiling,int64_t usage,int64_t flags,int64_t count,void *out,uint32_t cap,uint32_t *actual) {
    if(actual)*actual=0;
    if(!p||p->tag!=RMI_VK_STANDARD_PHYSICAL_TAG)return RMI_ERR_INVAL;
    int r=RMI_OK;
    if(p->owner!=getpid())r=RMI_ERR_ACCESS;
    else if(!out || p->session<=0)r=RMI_ERR_INVAL;
    else {
        rmi_space_t gpu=rmi_import(RMI_NAMED,"gpu");
        if(!gpu)r=RMI_ERR_NOENT;
        else {
            rmi_value_t a[]={rmi_vk_draw_int(p->session),rmi_vk_draw_int(op),rmi_vk_draw_int(format),
                rmi_vk_draw_int(type),rmi_vk_draw_int(tiling),rmi_vk_draw_int(usage),rmi_vk_draw_int(flags),rmi_vk_draw_int(count)};
            rmi_value_t value={0};int n=0;
            r=rmi_call(gpu,"vk_surface_query_physical",a,8,&value,1,&n);
            if(!r) {
                if(n!=1||value.type!=RMI_BYTES||!value.u.b.data||value.u.b.len>cap||
                    (!actual && value.u.b.len!=cap))r=RMI_ERR_PROTO;
                else {
                    memcpy(out,value.u.b.data,value.u.b.len);
                    if(actual)*actual=value.u.b.len;
                }
            }
            rmi_value_free(&value);
        }
    }
    __atomic_store_n(&p->status,r,__ATOMIC_RELEASE);return r;
}
static VKAPI_ATTR inline void VKAPI_CALL rmi_vk_standard_GetPhysicalDeviceProperties(VkPhysicalDevice physicalDevice,VkPhysicalDeviceProperties *pProperties) {
    rmi_vk_query_call((rmi_vk_standard_physical_t *)(void*)physicalDevice,RMI_VK_QUERY_PROPERTIES,0,0,0,0,0,0,pProperties,sizeof(*pProperties),NULL);
}
static VKAPI_ATTR inline void VKAPI_CALL rmi_vk_standard_GetPhysicalDeviceFeatures(VkPhysicalDevice physicalDevice,VkPhysicalDeviceFeatures *pFeatures) {
    rmi_vk_query_call((rmi_vk_standard_physical_t *)(void*)physicalDevice,RMI_VK_QUERY_FEATURES,0,0,0,0,0,0,pFeatures,sizeof(*pFeatures),NULL);
}
static VKAPI_ATTR inline void VKAPI_CALL rmi_vk_standard_GetPhysicalDeviceMemoryProperties(VkPhysicalDevice physicalDevice,VkPhysicalDeviceMemoryProperties *pMemoryProperties) {
    rmi_vk_query_call((rmi_vk_standard_physical_t *)(void*)physicalDevice,RMI_VK_QUERY_MEMORY,0,0,0,0,0,0,pMemoryProperties,sizeof(*pMemoryProperties),NULL);
}
static VKAPI_ATTR inline void VKAPI_CALL rmi_vk_standard_GetPhysicalDeviceFormatProperties(VkPhysicalDevice physicalDevice,VkFormat format,VkFormatProperties *pFormatProperties) {
    rmi_vk_query_call((rmi_vk_standard_physical_t *)(void*)physicalDevice,RMI_VK_QUERY_FORMAT,format,0,0,0,0,0,pFormatProperties,sizeof(*pFormatProperties),NULL);
}
static VKAPI_ATTR inline void VKAPI_CALL rmi_vk_standard_GetPhysicalDeviceQueueFamilyProperties(VkPhysicalDevice physicalDevice,uint32_t *pQueueFamilyPropertyCount,VkQueueFamilyProperties *pQueueFamilyProperties) {
    rmi_vk_standard_physical_t *p=(rmi_vk_standard_physical_t *)(void*)physicalDevice;
    struct {uint32_t count;VkQueueFamilyProperties rows[RMI_VK_QUERY_MAX_FAMILIES];} out;
    uint32_t len=0;
    int64_t count=pQueueFamilyProperties&&pQueueFamilyPropertyCount?(int64_t)*pQueueFamilyPropertyCount:-1;
    int r=rmi_vk_query_call(p,RMI_VK_QUERY_QUEUE_FAMILIES,0,0,0,0,0,count,pQueueFamilyPropertyCount?&out:NULL,sizeof(out),&len);
    if(r)return;
    if(len<4 || out.count>RMI_VK_QUERY_MAX_FAMILIES ||
        (pQueueFamilyProperties && (len!=4+out.count*sizeof(VkQueueFamilyProperties) || out.count>(uint64_t)count)) ||
        (!pQueueFamilyProperties && len!=4)) {
        __atomic_store_n(&p->status,RMI_ERR_PROTO,__ATOMIC_RELEASE);return;
    }
    if(pQueueFamilyProperties)memcpy(pQueueFamilyProperties,out.rows,out.count*sizeof(VkQueueFamilyProperties));
    *pQueueFamilyPropertyCount=out.count;
}
static VKAPI_ATTR inline VkResult VKAPI_CALL rmi_vk_standard_GetPhysicalDeviceImageFormatProperties(VkPhysicalDevice physicalDevice,VkFormat format,VkImageType type,VkImageTiling tiling,VkImageUsageFlags usage,VkImageCreateFlags flags,VkImageFormatProperties *pImageFormatProperties) {
    rmi_vk_standard_physical_t *p=(rmi_vk_standard_physical_t *)(void*)physicalDevice;
    uint8_t bytes[sizeof(VkImageFormatProperties)+sizeof(int32_t)];
    int r=rmi_vk_query_call(p,RMI_VK_QUERY_IMAGE_FORMAT,format,type,tiling,usage,flags,0,
       pImageFormatProperties?bytes:NULL,sizeof(bytes),NULL);
    if(r)return r==RMI_ERR_NOMEM?VK_ERROR_OUT_OF_HOST_MEMORY:VK_ERROR_INITIALIZATION_FAILED;
    int32_t native;memcpy(&native,bytes+sizeof(VkImageFormatProperties),4);
    if(!native)memcpy(pImageFormatProperties,bytes,sizeof(VkImageFormatProperties));
    else if(native==VK_ERROR_FORMAT_NOT_SUPPORTED)memset(pImageFormatProperties,0,sizeof(VkImageFormatProperties));
    return (VkResult)native;
}
static inline PFN_vkVoidFunction rmi_vk_query_get_proc(const char *name) {
    if(!name)return NULL;
#define RMI_VK_QUERY_PROC(x) if(!strcmp(name,"vk" #x)){PFN_vk##x f=rmi_vk_standard_##x;return (PFN_vkVoidFunction)f;}
    RMI_VK_QUERY_PROC(GetPhysicalDeviceProperties)
    RMI_VK_QUERY_PROC(GetPhysicalDeviceFeatures)
    RMI_VK_QUERY_PROC(GetPhysicalDeviceMemoryProperties)
    RMI_VK_QUERY_PROC(GetPhysicalDeviceFormatProperties)
    RMI_VK_QUERY_PROC(GetPhysicalDeviceQueueFamilyProperties)
    RMI_VK_QUERY_PROC(GetPhysicalDeviceImageFormatProperties)
#undef RMI_VK_QUERY_PROC
    return NULL;
}
#endif
