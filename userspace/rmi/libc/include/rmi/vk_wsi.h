// SPDX-License-Identifier: MIT
#ifndef LUOS_RMI_VK_WSI_H
#define LUOS_RMI_VK_WSI_H
#include <rmi/vk_standard.h>
#include <rmi/vk_device_resources.h>
#include <rmi/vk_transfer_standard.h>
#include <time.h>

/* Compatibility WSI over an already-open managed surface. It intentionally
 * exposes just the real fixed target (three images, BGRA8 UNORM, synchronous
 * presentation, a single outstanding acquisition), not a full WSI ICD. */
static inline int rmi_vk_wsi_call(const char *method,rmi_value_t *args,int n,int64_t *vals,int count){
    rmi_space_t sp=rmi_import(RMI_NAMED,"gpu_vk_wsi");if(!sp)return RMI_ERR_NOENT;
    rmi_value_t out[7]={{0}};int got=0,r=rmi_call(sp,method,args,n,out,7,&got);if(r)return r;
    if(got!=count)return RMI_ERR_PROTO;
    for(int i=0;i<got;i++){if(out[i].type!=RMI_INT)return RMI_ERR_PROTO;vals[i]=out[i].u.i;}return RMI_OK;
}
static inline VkResult rmi_vk_wsi_result(int rc){
    if(rc==RMI_ERR_BUSY)return VK_NOT_READY;
    if(rc==RMI_ERR_NOENT)return VK_ERROR_OUT_OF_DATE_KHR;
    return rmi_vk_device_resources_result(rc);
}
static inline int rmi_vk_wsi_token(uintptr_t bits,int64_t *out){return rmi_vk_device_resource_token(bits,out);}
static inline int rmi_vk_wsi_info_raw(int64_t session,int64_t fields[7]){
    rmi_value_t a=rmi_vk_device_resource_int(session);int r=rmi_vk_wsi_call("info",&a,1,fields,7);if(r)return r;
    for(int i=0;i<7;i++)if(fields[i]<0||fields[i]>UINT32_MAX)return RMI_ERR_PROTO;
    if(!fields[0]||!fields[1]||fields[3]!=3||fields[2]!=VK_FORMAT_B8G8R8A8_UNORM)return RMI_ERR_PROTO;
    return RMI_OK;
}
static inline rmi_vk_standard_physical_t *rmi_vk_wsi_physical(VkPhysicalDevice device,VkSurfaceKHR surface){
    rmi_vk_standard_physical_t *p=(rmi_vk_standard_physical_t*)(void*)device;
    return p&&p->tag==RMI_VK_STANDARD_PHYSICAL_TAG&&p->owner==getpid()&&p->session>0&&(uintptr_t)surface==(uintptr_t)p->session?p:NULL;
}
static VKAPI_ATTR inline VkResult VKAPI_CALL rmi_vk_wsi_GetPhysicalDeviceSurfaceSupportKHR(VkPhysicalDevice d,uint32_t family,VkSurfaceKHR surface,VkBool32 *supported){
    rmi_vk_standard_physical_t *p=rmi_vk_wsi_physical(d,surface);if(!p||!supported)return VK_ERROR_SURFACE_LOST_KHR;
    int64_t f[7];int r=rmi_vk_wsi_info_raw(p->session,f);p->status=r;
    *supported=!r&&family==(uint32_t)f[5]?VK_TRUE:VK_FALSE;return rmi_vk_wsi_result(r);
}
static VKAPI_ATTR inline VkResult VKAPI_CALL rmi_vk_wsi_GetPhysicalDeviceSurfaceCapabilitiesKHR(VkPhysicalDevice d,VkSurfaceKHR surface,VkSurfaceCapabilitiesKHR *caps){
    rmi_vk_standard_physical_t *p=rmi_vk_wsi_physical(d,surface);if(!p||!caps)return VK_ERROR_SURFACE_LOST_KHR;
    int64_t f[7];int r=rmi_vk_wsi_info_raw(p->session,f);p->status=r;if(r)return rmi_vk_wsi_result(r);
    memset(caps,0,sizeof(*caps));caps->minImageCount=(uint32_t)f[3];caps->maxImageCount=(uint32_t)f[3];
    caps->currentExtent.width=(uint32_t)f[0];caps->currentExtent.height=(uint32_t)f[1];caps->minImageExtent=caps->maxImageExtent=caps->currentExtent;
    caps->maxImageArrayLayers=1;caps->supportedTransforms=caps->currentTransform=VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
    caps->supportedCompositeAlpha=VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;caps->supportedUsageFlags=(VkImageUsageFlags)f[4];return VK_SUCCESS;
}
static VKAPI_ATTR inline VkResult VKAPI_CALL rmi_vk_wsi_GetPhysicalDeviceSurfaceFormatsKHR(VkPhysicalDevice d,VkSurfaceKHR surface,uint32_t *count,VkSurfaceFormatKHR *formats){
    rmi_vk_standard_physical_t *p=rmi_vk_wsi_physical(d,surface);if(!p||!count)return VK_ERROR_SURFACE_LOST_KHR;
    int64_t f[7];int r=rmi_vk_wsi_info_raw(p->session,f);p->status=r;if(r)return rmi_vk_wsi_result(r);
    if(!formats){*count=1;return VK_SUCCESS;}if(!*count)return VK_INCOMPLETE;
    formats[0].format=(VkFormat)f[2];formats[0].colorSpace=VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;*count=1;return VK_SUCCESS;
}
static VKAPI_ATTR inline VkResult VKAPI_CALL rmi_vk_wsi_GetPhysicalDeviceSurfacePresentModesKHR(VkPhysicalDevice d,VkSurfaceKHR surface,uint32_t *count,VkPresentModeKHR *modes){
    rmi_vk_standard_physical_t *p=rmi_vk_wsi_physical(d,surface);if(!p||!count)return VK_ERROR_SURFACE_LOST_KHR;
    int64_t f[7];int r=rmi_vk_wsi_info_raw(p->session,f);p->status=r;if(r)return rmi_vk_wsi_result(r);
    if(!modes){*count=1;return VK_SUCCESS;}if(!*count)return VK_INCOMPLETE;
    modes[0]=(VkPresentModeKHR)f[6];*count=1;return VK_SUCCESS;
}
static VKAPI_ATTR inline VkResult VKAPI_CALL rmi_vk_wsi_CreateSwapchainKHR(VkDevice device,const VkSwapchainCreateInfoKHR *i,const VkAllocationCallbacks *allocator,VkSwapchainKHR *out){
    rmi_vk_device_resources_t *d=rmi_vk_device_resources_from(device);if(!d||!i||!out)return VK_ERROR_SURFACE_LOST_KHR;*out=VK_NULL_HANDLE;
    if(i->sType!=VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR||i->pNext||i->flags||allocator||i->oldSwapchain||
       (uintptr_t)i->surface!=(uintptr_t)d->session||i->imageColorSpace!=VK_COLOR_SPACE_SRGB_NONLINEAR_KHR||
       i->imageArrayLayers!=1||i->imageSharingMode!=VK_SHARING_MODE_EXCLUSIVE||i->queueFamilyIndexCount||i->pQueueFamilyIndices||
       i->preTransform!=VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR||i->compositeAlpha!=VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR)
        return rmi_vk_wsi_result(d->status=RMI_ERR_NOIMPL);
    rmi_value_t a[]={rmi_vk_device_resource_int(d->session),rmi_vk_device_resource_int(i->imageExtent.width),rmi_vk_device_resource_int(i->imageExtent.height),
        rmi_vk_device_resource_int(i->imageFormat),rmi_vk_device_resource_int(i->minImageCount),rmi_vk_device_resource_int(i->imageUsage),rmi_vk_device_resource_int(i->presentMode)};
    int64_t token=0;int r=rmi_vk_wsi_call("create",a,7,&token,1);if(!r&&token<=0)r=RMI_ERR_PROTO;
    if(!r)*out=(VkSwapchainKHR)(uintptr_t)token;return rmi_vk_wsi_result(d->status=r);
}
static VKAPI_ATTR inline void VKAPI_CALL rmi_vk_wsi_DestroySwapchainKHR(VkDevice device,VkSwapchainKHR swap,const VkAllocationCallbacks *allocator){
    rmi_vk_device_resources_t *d=rmi_vk_device_resources_from(device);if(!d||!swap)return;int64_t token;
    if(allocator||rmi_vk_wsi_token((uintptr_t)swap,&token)){d->status=RMI_ERR_INVAL;return;}
    rmi_value_t a[]={rmi_vk_device_resource_int(d->session),rmi_vk_device_resource_int(token)};int64_t out;d->status=rmi_vk_wsi_call("destroy",a,2,&out,1);
}
static VKAPI_ATTR inline VkResult VKAPI_CALL rmi_vk_wsi_GetSwapchainImagesKHR(VkDevice device,VkSwapchainKHR swap,uint32_t *count,VkImage *images){
    rmi_vk_device_resources_t *d=rmi_vk_device_resources_from(device);int64_t token;if(!d||!count||rmi_vk_wsi_token((uintptr_t)swap,&token))return VK_ERROR_OUT_OF_DATE_KHR;
    rmi_value_t a[]={rmi_vk_device_resource_int(d->session),rmi_vk_device_resource_int(token)};int64_t v[3];int r=rmi_vk_wsi_call("images",a,2,v,3);
    if(r)return rmi_vk_wsi_result(d->status=r);for(int i=0;i<3;i++)if(v[i]<=0)return rmi_vk_wsi_result(d->status=RMI_ERR_PROTO);
    d->status=RMI_OK;if(!images){*count=3;return VK_SUCCESS;}
    uint32_t n=*count<3?*count:3;for(uint32_t i=0;i<n;i++)images[i]=(VkImage)(uintptr_t)v[i];*count=n;return n<3?VK_INCOMPLETE:VK_SUCCESS;
}
static inline int rmi_vk_wsi_identity(VkComponentSwizzle x,VkComponentSwizzle identity){return x==VK_COMPONENT_SWIZZLE_IDENTITY||x==identity;}
static VKAPI_ATTR inline VkResult VKAPI_CALL rmi_vk_wsi_CreateImageView(VkDevice device,const VkImageViewCreateInfo *i,const VkAllocationCallbacks *allocator,VkImageView *out){
    rmi_vk_device_resources_t *d=rmi_vk_device_resources_from(device);int64_t image;if(!d||!i||!out||rmi_vk_wsi_token((uintptr_t)i->image,&image))return VK_ERROR_UNKNOWN;*out=VK_NULL_HANDLE;
    if(allocator||i->sType!=VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO||i->pNext||i->flags||i->viewType!=VK_IMAGE_VIEW_TYPE_2D||
       i->subresourceRange.aspectMask!=VK_IMAGE_ASPECT_COLOR_BIT||i->subresourceRange.baseMipLevel||i->subresourceRange.baseArrayLayer||
       (i->subresourceRange.levelCount!=1&&i->subresourceRange.levelCount!=VK_REMAINING_MIP_LEVELS)||
       (i->subresourceRange.layerCount!=1&&i->subresourceRange.layerCount!=VK_REMAINING_ARRAY_LAYERS)||
       !rmi_vk_wsi_identity(i->components.r,VK_COMPONENT_SWIZZLE_R)||!rmi_vk_wsi_identity(i->components.g,VK_COMPONENT_SWIZZLE_G)||
       !rmi_vk_wsi_identity(i->components.b,VK_COMPONENT_SWIZZLE_B)||!rmi_vk_wsi_identity(i->components.a,VK_COMPONENT_SWIZZLE_A))return rmi_vk_wsi_result(d->status=RMI_ERR_NOIMPL);
    rmi_value_t a[]={rmi_vk_device_resource_int(d->session),rmi_vk_device_resource_int(image),rmi_vk_device_resource_int(i->format)};
    int64_t token=0;int r=rmi_vk_wsi_call("view_create",a,3,&token,1);if(!r&&token<=0)r=RMI_ERR_PROTO;if(!r)*out=(VkImageView)(uintptr_t)token;
    return rmi_vk_wsi_result(d->status=r);
}
static VKAPI_ATTR inline void VKAPI_CALL rmi_vk_wsi_DestroyImageView(VkDevice device,VkImageView view,const VkAllocationCallbacks *allocator){
    rmi_vk_device_resources_t *d=rmi_vk_device_resources_from(device);if(!d||!view)return;int64_t token;
    if(allocator||rmi_vk_wsi_token((uintptr_t)view,&token)){d->status=RMI_ERR_INVAL;return;}
    rmi_value_t a[]={rmi_vk_device_resource_int(d->session),rmi_vk_device_resource_int(token)};int64_t out;d->status=rmi_vk_wsi_call("view_destroy",a,2,&out,1);
}
static VKAPI_ATTR inline VkResult VKAPI_CALL rmi_vk_wsi_AcquireNextImageKHR(VkDevice device,VkSwapchainKHR swap,uint64_t timeout,VkSemaphore semaphore,VkFence fence,uint32_t *index){
    rmi_vk_device_resources_t *d=rmi_vk_device_resources_from(device);int64_t token,sem=0,fn=0;
    if(!d||!index||rmi_vk_wsi_token((uintptr_t)swap,&token)||(!semaphore&&!fence)||
       (semaphore&&rmi_vk_wsi_token((uintptr_t)semaphore,&sem))||(fence&&rmi_vk_wsi_token((uintptr_t)fence,&fn)))return VK_ERROR_UNKNOWN;
    rmi_value_t a[]={rmi_vk_device_resource_int(d->session),rmi_vk_device_resource_int(token),rmi_vk_device_resource_int(sem),rmi_vk_device_resource_int(fn)};
    uint64_t start=monotonic_ns();for(;;){int64_t v=0;int r=rmi_vk_wsi_call("acquire",a,4,&v,1);d->status=r;
        if(!r){if(v<0||v>=3)return rmi_vk_wsi_result(d->status=RMI_ERR_PROTO);*index=(uint32_t)v;return VK_SUCCESS;}
        if(r!=RMI_ERR_BUSY)return rmi_vk_wsi_result(r);if(!timeout)return VK_NOT_READY;
        if(timeout!=UINT64_MAX&&monotonic_ns()-start>=timeout)return VK_TIMEOUT;
        if(sleep_ms(1)<0)return VK_ERROR_DEVICE_LOST;
    }
}
static VKAPI_ATTR inline VkResult VKAPI_CALL rmi_vk_wsi_QueuePresentKHR(VkQueue queue,const VkPresentInfoKHR *i){
    rmi_vk_transfer_state_t *q=(rmi_vk_transfer_state_t*)(void*)queue;
    rmi_vk_device_resources_t *d=q&&q->tag==RMI_VK_TRANSFER_TAG&&q->device&&q->device->owner==getpid()&&q->device->transfer_state==q?q->device:NULL;int64_t swap;
    if(!d||!i||i->sType!=VK_STRUCTURE_TYPE_PRESENT_INFO_KHR||i->pNext||i->swapchainCount!=1||!i->pSwapchains||!i->pImageIndices||
       i->waitSemaphoreCount>16||(i->waitSemaphoreCount&&!i->pWaitSemaphores)||rmi_vk_wsi_token((uintptr_t)i->pSwapchains[0],&swap))return VK_ERROR_UNKNOWN;
    uint64_t wait[16]={0};for(uint32_t k=0;k<i->waitSemaphoreCount;k++){int64_t t;if(rmi_vk_wsi_token((uintptr_t)i->pWaitSemaphores[k],&t))return VK_ERROR_UNKNOWN;wait[k]=(uint64_t)t;}
    rmi_value_t a[]={rmi_vk_device_resource_int(d->session),rmi_vk_device_resource_int(swap),rmi_vk_device_resource_int(i->pImageIndices[0]),rmi_vk_device_resource_bytes(wait,i->waitSemaphoreCount*8u)};
    int64_t serial=0;int r=rmi_vk_wsi_call("present",a,4,&serial,1);if(!r&&serial<=0)r=RMI_ERR_PROTO;
    VkResult result=rmi_vk_wsi_result(d->status=r);if(i->pResults)i->pResults[0]=result;return result;
}
static VKAPI_ATTR inline void VKAPI_CALL rmi_vk_wsi_DestroySurfaceKHR(VkInstance instance,VkSurfaceKHR surface,const VkAllocationCallbacks *allocator){
    (void)instance;int64_t token;if(allocator||rmi_vk_wsi_token((uintptr_t)surface,&token))return;
    rmi_space_t gpu=rmi_import(RMI_NAMED,"gpu");if(!gpu)return;rmi_value_t a=rmi_vk_device_resource_int(token),out={0};int n=0;(void)rmi_call(gpu,"vk_surface_close",&a,1,&out,1,&n);
}
static inline PFN_vkVoidFunction rmi_vk_wsi_get_instance_proc(const char *name){
    if(!name)return NULL;
#define WSI_PROC(n) if(!strcmp(name,"vk" #n)){PFN_vk##n f=rmi_vk_wsi_##n;return (PFN_vkVoidFunction)f;}
    WSI_PROC(GetPhysicalDeviceSurfaceSupportKHR) WSI_PROC(GetPhysicalDeviceSurfaceCapabilitiesKHR) WSI_PROC(GetPhysicalDeviceSurfaceFormatsKHR) WSI_PROC(GetPhysicalDeviceSurfacePresentModesKHR) WSI_PROC(DestroySurfaceKHR)
#undef WSI_PROC
    return NULL;
}
static inline PFN_vkVoidFunction rmi_vk_wsi_get_device_proc(const char *name){
    if(!name)return NULL;
#define WSI_PROC(n) if(!strcmp(name,"vk" #n)){PFN_vk##n f=rmi_vk_wsi_##n;return (PFN_vkVoidFunction)f;}
    WSI_PROC(CreateSwapchainKHR) WSI_PROC(DestroySwapchainKHR) WSI_PROC(GetSwapchainImagesKHR) WSI_PROC(AcquireNextImageKHR) WSI_PROC(QueuePresentKHR) WSI_PROC(CreateImageView) WSI_PROC(DestroyImageView)
#undef WSI_PROC
    return NULL;
}
#endif
