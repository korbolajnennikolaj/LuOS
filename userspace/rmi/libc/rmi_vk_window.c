/* SPDX-License-Identifier: MIT */
#include <rmi/vk_window.h>
#include <rmi/vk_wsi.h>
#include <rmi/vk_images.h>
#include <rmi/vk_bounded_shader.h>
#include <rmi/vk_profile_pipeline.h>
#include <rmi/vk_mixed.h>
#include <rmi/vk_dynamic.h>
#include <stdbool.h>
#include <rmi/vk_sync_standard.h>
#include <rmi/media_route.h>
/* Entrypoints only touch process-local storage. Every operation involving an
 * actual GPU object still crosses the checked, owner-bound RMI services. */
struct window_instance {
    int owner;
    uint32_t extensions;
    rmi_vk_standard_physical_t physical;
    VkPhysicalDevice physical_handle;
    rmi_vk_device_resources_t device;
    VkDevice device_handle;
    rmi_render_route_t route;
};
static struct window_instance *instance(VkInstance h) {
    struct window_instance *p=(struct window_instance*)(void*)h;
    return p && p->owner==getpid()?p:NULL;
}
static VKAPI_ATTR VkResult VKAPI_CALL instance_extensions(const char *layer,uint32_t *count,VkExtensionProperties *out) {
    if(layer)return VK_ERROR_LAYER_NOT_PRESENT;
    if(!count)return VK_ERROR_INITIALIZATION_FAILED;
    if(!out){*count=1;return VK_SUCCESS;}
    if(!*count)return VK_INCOMPLETE;
    memset(out,0,sizeof(*out));strcpy(out->extensionName,RMI_VK_MANAGED_SURFACE_NAME);
    out->specVersion=1;*count=1;return VK_SUCCESS;
}
static VKAPI_ATTR VkResult VKAPI_CALL instance_layers(uint32_t *count,VkLayerProperties *out) {
    (void)out;if(!count)return VK_ERROR_INITIALIZATION_FAILED;*count=0;return VK_SUCCESS;
}
static VKAPI_ATTR VkResult VKAPI_CALL create_instance(const VkInstanceCreateInfo *ci,const VkAllocationCallbacks *allocator,VkInstance *out) {
    if(!out)return VK_ERROR_INITIALIZATION_FAILED;*out=VK_NULL_HANDLE;
    if(!ci||ci->sType!=VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO)return VK_ERROR_INITIALIZATION_FAILED;
    if(allocator||ci->flags||ci->pNext)return VK_ERROR_FEATURE_NOT_PRESENT;
    if(ci->pApplicationInfo && (ci->pApplicationInfo->sType!=VK_STRUCTURE_TYPE_APPLICATION_INFO || ci->pApplicationInfo->pNext))return VK_ERROR_FEATURE_NOT_PRESENT;
    if(ci->enabledLayerCount)return VK_ERROR_LAYER_NOT_PRESENT;
    if(ci->enabledExtensionCount>1 || (ci->enabledExtensionCount && (!ci->ppEnabledExtensionNames ||
        !ci->ppEnabledExtensionNames[0] || strcmp(ci->ppEnabledExtensionNames[0],RMI_VK_MANAGED_SURFACE_NAME))))
        return VK_ERROR_EXTENSION_NOT_PRESENT;
    if(!rmi_import(RMI_NAMED,"gpu_vk_wsi"))return VK_ERROR_INCOMPATIBLE_DRIVER;
    struct window_instance *p=calloc(1,sizeof(*p));if(!p)return VK_ERROR_OUT_OF_HOST_MEMORY;
    p->owner=getpid();p->extensions=ci->enabledExtensionCount;*out=(VkInstance)(void*)p;return VK_SUCCESS;
}
VkResult rmi_vk_window_create_surface(VkInstance h,VkSurfaceKHR *output) {
    struct window_instance *p=instance(h);if(!p||!output)return VK_ERROR_INITIALIZATION_FAILED;*output=VK_NULL_HANDLE;
    if(!p->extensions)return VK_ERROR_EXTENSION_NOT_PRESENT;
    if(p->physical_handle)return VK_ERROR_NATIVE_WINDOW_IN_USE_KHR;
    rmi_space_t gpu=rmi_import(RMI_NAMED,"gpu");int rc=rmi_render_route_query(gpu,-1,&p->route);
    if(rc)return rmi_vk_device_resources_result(rc);
    rmi_value_t a[]={rmi_media_int(1),rmi_media_int(p->route.device),rmi_media_int(p->route.monitor),rmi_media_int(1)};
    rmi_value_t v[5]={{0}};int n=0;
    rc=rmi_call(gpu,"vk_surface_open",a,4,v,5,&n);
    if(rc)return rmi_vk_device_resources_result(rc);
    if(n!=5||v[0].type!=RMI_INT||v[0].u.i<=0)return VK_ERROR_INITIALIZATION_FAILED;
    int64_t session=v[0].u.i;
    rc=rmi_vk_standard_physical_bind(&p->physical,session,&p->physical_handle);
    if(rc){rmi_vk_wsi_DestroySurfaceKHR(h,(VkSurfaceKHR)(uintptr_t)session,NULL);return rmi_vk_device_resources_result(rc);}
    *output=(VkSurfaceKHR)(uintptr_t)session;return VK_SUCCESS;
}
void VKAPI_CALL rmi_vk_window_destroy_surface(VkInstance h,VkSurfaceKHR surface,const VkAllocationCallbacks *allocator) {
    struct window_instance *p=instance(h);
    if(!p || !surface || allocator || p->device_handle || !p->physical_handle || (uintptr_t)surface!=(uint64_t)p->physical.session)return;
    rmi_vk_wsi_DestroySurfaceKHR(h,surface,NULL);
    rmi_vk_standard_physical_unbind(&p->physical);p->physical_handle=VK_NULL_HANDLE;
}
static VKAPI_ATTR void VKAPI_CALL destroy_instance(VkInstance h,const VkAllocationCallbacks *allocator) {
    struct window_instance *p=instance(h);if(!p||allocator||p->device_handle)return;
    if(p->physical_handle)rmi_vk_window_destroy_surface(h,(VkSurfaceKHR)(uintptr_t)p->physical.session,NULL);
    p->owner=-1;free(p);
}
static VKAPI_ATTR VkResult VKAPI_CALL enumerate_physical(VkInstance h,uint32_t *count,VkPhysicalDevice *out) {
    struct window_instance *p=instance(h);if(!p||!count||!p->physical_handle)return VK_ERROR_INITIALIZATION_FAILED;
    if(!out){*count=1;return VK_SUCCESS;}if(!*count)return VK_INCOMPLETE;
    *count=1;out[0]=p->physical_handle;return VK_SUCCESS;
}
static struct window_instance *from_physical(VkPhysicalDevice d) {
    rmi_vk_standard_physical_t *p=(rmi_vk_standard_physical_t*)(void*)d;
    if(!p || p->tag!=RMI_VK_STANDARD_PHYSICAL_TAG || p->owner!=getpid())return NULL;
    struct window_instance *w=(struct window_instance*)((char*)p - offsetof(struct window_instance,physical));
    return w->physical_handle==d && w->owner==getpid()?w:NULL;
}
static VKAPI_ATTR VkResult VKAPI_CALL managed_profile(VkPhysicalDevice h,rmi_vk_managed_profile_t *out){
    struct window_instance *p=from_physical(h);if(!p||!out)return VK_ERROR_INITIALIZATION_FAILED;
    *out=(rmi_vk_managed_profile_t){0};rmi_space_t sp=rmi_import(RMI_NAMED,"gpu_vk_descriptors");if(!sp)return VK_ERROR_FEATURE_NOT_PRESENT;
    rmi_value_t arg=rmi_media_int(p->physical.session),ret[5]={{0}};int n=0,rc=rmi_call(sp,"profile_features",&arg,1,ret,5,&n);
    if(rc)return rmi_vk_device_resources_result(rc);if(n!=5)return VK_ERROR_INITIALIZATION_FAILED;
    for(unsigned j=0;j<5;j++)if(ret[j].type!=RMI_INT||ret[j].u.i<0||(j?ret[j].u.i>1:ret[j].u.i>UINT32_MAX))return VK_ERROR_INITIALIZATION_FAILED;
    out->abi_version=1;out->native_api_version=(uint32_t)ret[0].u.i;
    out->flags=(ret[1].u.i?RMI_VK_PROFILE_RENDER:0)|(ret[2].u.i?RMI_VK_PROFILE_INDIRECT_FIRST:0)|
               (ret[3].u.i?RMI_VK_PROFILE_ROBUST_BUFFER:0)|(ret[4].u.i?RMI_VK_PROFILE_ROBUST_IMAGE:0);
    return VK_SUCCESS;
}
static VKAPI_ATTR void VKAPI_CALL managed_properties(VkPhysicalDevice h,VkPhysicalDeviceProperties *out){
    struct window_instance *w=from_physical(h);if(!w||!out)return;
    rmi_vk_standard_GetPhysicalDeviceProperties(h,out);if(w->physical.status)return;
    /* The backing device may implement queries and large batches while this
     * managed command stream intentionally does not expose timestamp pools
     * or more than one indexed command per indirect call. */
    out->limits.timestampComputeAndGraphics=VK_FALSE;
    if(out->limits.maxDrawIndirectCount>1)out->limits.maxDrawIndirectCount=1;
}
static VKAPI_ATTR void VKAPI_CALL managed_queues(VkPhysicalDevice h,uint32_t *count,VkQueueFamilyProperties *rows){
    struct window_instance *w=from_physical(h);if(!w||!count)return;
    rmi_vk_standard_GetPhysicalDeviceQueueFamilyProperties(h,count,rows);if(w->physical.status||!rows)return;
    for(uint32_t i=0;i<*count;i++)rows[i].timestampValidBits=0;
}
static VKAPI_ATTR void VKAPI_CALL managed_features(VkPhysicalDevice h,VkPhysicalDeviceFeatures *out){
    if(!out)return;memset(out,0,sizeof(*out));rmi_vk_managed_profile_t c;if(managed_profile(h,&c)!=VK_SUCCESS)return;
    out->robustBufferAccess=!!(c.flags&RMI_VK_PROFILE_ROBUST_BUFFER);out->drawIndirectFirstInstance=!!(c.flags&RMI_VK_PROFILE_INDIRECT_FIRST);
}
static VKAPI_ATTR void VKAPI_CALL managed_features2(VkPhysicalDevice h,VkPhysicalDeviceFeatures2 *out){
    struct window_instance *w=from_physical(h);if(!w||!out||out->sType!=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2)return;
    managed_features(h,&out->features);
    unsigned n=0;for(VkBaseOutStructure *b=(VkBaseOutStructure*)out->pNext;b;b=b->pNext){
        if(++n>16){w->physical.status=RMI_ERR_INVAL;return;}
        size_t bytes=b->sType==VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES?sizeof(VkPhysicalDeviceVulkan12Features):
            b->sType==VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DYNAMIC_RENDERING_FEATURES?sizeof(VkPhysicalDeviceDynamicRenderingFeatures):
            b->sType==VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_ROBUSTNESS_FEATURES?sizeof(VkPhysicalDeviceImageRobustnessFeatures):0;
        if(!bytes){w->physical.status=RMI_ERR_NOIMPL;return;}
        /* The named RMI profile exposes incomplete dynamic-rendering and
         * image operations separately; do not claim their full core API. */
        memset((char*)b+sizeof(VkBaseOutStructure),0,bytes-sizeof(VkBaseOutStructure));
    }
}
/* Only a bounded swapchain path is admitted; host-reported extensions that
 * have no native transport (e.g. dynamic rendering) are not advertised. */
static VKAPI_ATTR VkResult VKAPI_CALL device_exts(VkPhysicalDevice d,const char *layer,uint32_t *count,VkExtensionProperties *out) {
    struct window_instance *p=from_physical(d);if(!p||!count)return VK_ERROR_INITIALIZATION_FAILED;
    if(layer)return VK_ERROR_LAYER_NOT_PRESENT;
    int64_t fields[7];int rc=rmi_vk_wsi_info_raw(p->physical.session,fields);if(rc)return rmi_vk_wsi_result(rc);
    if(!out){*count=1;return VK_SUCCESS;}if(!*count)return VK_INCOMPLETE;
    memset(out,0,sizeof(*out));strcpy(out->extensionName,RMI_VK_MANAGED_SWAPCHAIN_NAME);
    out->specVersion=1;*count=1;return VK_SUCCESS;
}
static VKAPI_ATTR VkResult VKAPI_CALL create_device(VkPhysicalDevice d,const VkDeviceCreateInfo *ci,const VkAllocationCallbacks *allocator,VkDevice *out) {
    struct window_instance *p=from_physical(d);
    if(!p||!out||!ci||ci->sType!=VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO)return VK_ERROR_INITIALIZATION_FAILED;*out=VK_NULL_HANDLE;
    if(p->device_handle)return VK_ERROR_TOO_MANY_OBJECTS;
    if(allocator||ci->flags||ci->pNext)return VK_ERROR_FEATURE_NOT_PRESENT;
    if(ci->enabledLayerCount)return VK_ERROR_LAYER_NOT_PRESENT;
    if(ci->enabledExtensionCount>1 || (ci->enabledExtensionCount && (!ci->ppEnabledExtensionNames || !ci->ppEnabledExtensionNames[0] ||
        strcmp(ci->ppEnabledExtensionNames[0],RMI_VK_MANAGED_SWAPCHAIN_NAME))))return VK_ERROR_EXTENSION_NOT_PRESENT;
    if(ci->pEnabledFeatures){VkPhysicalDeviceFeatures allowed={0},wanted=*ci->pEnabledFeatures;managed_features(d,&allowed);
        if(wanted.robustBufferAccess>allowed.robustBufferAccess||wanted.drawIndirectFirstInstance>allowed.drawIndirectFirstInstance)return VK_ERROR_FEATURE_NOT_PRESENT;
        wanted.robustBufferAccess=0;wanted.drawIndirectFirstInstance=0;const VkPhysicalDeviceFeatures zero={0};
        if(memcmp(&wanted,&zero,sizeof(zero)))return VK_ERROR_FEATURE_NOT_PRESENT;
    }
    const VkDeviceQueueCreateInfo *q=ci->pQueueCreateInfos;
    if(ci->queueCreateInfoCount!=1 || !q || q->sType!=VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO || q->flags || q->pNext ||
       q->queueCount!=1 || !q->pQueuePriorities || !(q->pQueuePriorities[0]>=0.0f && q->pQueuePriorities[0]<=1.0f))return VK_ERROR_INITIALIZATION_FAILED;
    int rc=rmi_vk_device_resources_bind(&p->device,p->physical.session,&p->device_handle);if(rc)return rmi_vk_device_resources_result(rc);
    uint32_t family;rc=rmi_vk_transfer_bind(p->device_handle,&family);
    if(!rc && q->queueFamilyIndex!=family)rc=RMI_ERR_INVAL;
    if(rc){if(p->device.transfer_state)(void)rmi_vk_transfer_unbind(p->device_handle);
        (void)rmi_vk_device_resources_unbind(&p->device);p->device_handle=VK_NULL_HANDLE;return rmi_vk_device_resources_result(rc);}
    *out=p->device_handle;return VK_SUCCESS;
}
static VKAPI_ATTR void VKAPI_CALL destroy_device(VkDevice device,const VkAllocationCallbacks *allocator) {
    rmi_vk_device_resources_t *d=rmi_vk_device_resources_from(device);if(!d||allocator)return;
    struct window_instance *p=(struct window_instance*)((char*)d - offsetof(struct window_instance,device));
    if(p->device_handle!=device || p->owner!=getpid())return;
    if(rmi_vk_transfer_unbind(device)||rmi_vk_device_resources_unbind(d))return;
    p->device_handle=VK_NULL_HANDLE;
}
/* Non-WSI image resource tokens have their own serial namespace. Native
 * APIs still revalidate class, live session and caller; no pointer transport. */
static bool ordinary_image(uintptr_t bits){return bits>=UINT64_C(0x3000000000000000) && bits<UINT64_C(0x4000000000000000);}
static VKAPI_ATTR VkResult VKAPI_CALL create_view(VkDevice dev,const VkImageViewCreateInfo *i,const VkAllocationCallbacks *a,VkImageView *out){
    return i && ordinary_image((uintptr_t)i->image)?rmi_vk_image_CreateImageView(dev,i,a,out):rmi_vk_wsi_CreateImageView(dev,i,a,out);
}
static VKAPI_ATTR void VKAPI_CALL destroy_view(VkDevice dev,VkImageView v,const VkAllocationCallbacks *a){
    if(ordinary_image((uintptr_t)v))rmi_vk_image_DestroyImageView(dev,v,a);else rmi_vk_wsi_DestroyImageView(dev,v,a);
}
static int format_query(VkPhysicalDevice h,VkFormat fmt,VkImageUsageFlags usage,bool limits,int64_t values[7]){
    rmi_vk_standard_physical_t *p=(rmi_vk_standard_physical_t*)(void*)h;
    if(!p||p->tag!=RMI_VK_STANDARD_PHYSICAL_TAG||p->owner!=getpid())return RMI_ERR_ACCESS;
    rmi_space_t space=rmi_import(RMI_NAMED,"gpu_vk_images");if(!space)return RMI_ERR_NOENT;
    rmi_value_t a[]={rmi_media_int(p->session),rmi_media_int(fmt),rmi_media_int(usage)},r[7]={0};
    int n=0,want=limits?7:3,rc=rmi_call(space,"format_query",a,limits?3:2,r,7,&n);
    if(!rc && n!=want)rc=RMI_ERR_PROTO;
    for(int k=0;!rc&&k<n;k++){if(r[k].type!=RMI_INT||r[k].u.i<0)rc=RMI_ERR_PROTO;else values[k]=r[k].u.i;}
    __atomic_store_n(&p->status,rc,__ATOMIC_RELEASE);
    return rc;
}
static VKAPI_ATTR void VKAPI_CALL format_features(VkPhysicalDevice h,VkFormat fmt,VkFormatProperties *out){
    if(!out)return;memset(out,0,sizeof(*out));int64_t q[7]={0};
    if(!format_query(h,fmt,0,false,q)){out->linearTilingFeatures=q[0];out->optimalTilingFeatures=q[1];out->bufferFeatures=q[2];}
}
static VKAPI_ATTR VkResult VKAPI_CALL image_limits(VkPhysicalDevice h,VkFormat fmt,VkImageType type,VkImageTiling tiling,VkImageUsageFlags usage,VkImageCreateFlags flags,VkImageFormatProperties *out){
    if(!out)return VK_ERROR_INITIALIZATION_FAILED;memset(out,0,sizeof(*out));
    if(type!=VK_IMAGE_TYPE_2D||tiling!=VK_IMAGE_TILING_OPTIMAL||!usage||flags)return VK_ERROR_FORMAT_NOT_SUPPORTED;
    int64_t q[7]={0};int rc=format_query(h,fmt,usage,true,q);
    if(rc)return rc==RMI_ERR_NOIMPL?VK_ERROR_FORMAT_NOT_SUPPORTED:rmi_vk_device_resources_result(rc);
    *out=(VkImageFormatProperties){.maxExtent={q[0],q[1],q[2]},.maxMipLevels=q[3],.maxArrayLayers=q[4],.sampleCounts=q[5],.maxResourceSize=q[6]};
    return VK_SUCCESS;
}
#include <rmi/vk_window_memory.inc>
#define MATCH(n,f) if(!strcmp(name,"vk"#n)){PFN_vk##n typed=(f);return (PFN_vkVoidFunction)typed;}
static VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL dev_proc(VkDevice device,const char *name) {
    if(!rmi_vk_device_resources_from(device)||!name)return NULL;
    MATCH(FlushMappedMemoryRanges,flush_ranges) MATCH(InvalidateMappedMemoryRanges,invalidate_ranges)
    MATCH(BindBufferMemory2,bind_buffer_memory2) MATCH(BindImageMemory2,bind_image_memory2)
    MATCH(DestroyDevice,destroy_device) MATCH(CreateImageView,create_view) MATCH(DestroyImageView,destroy_view)
    PFN_vkVoidFunction f=rmi_vk_wsi_get_device_proc(name);if(f)return f;
    f=rmi_vk_mixed_get_proc(name);if(f)return f;
    f=rmi_vk_bounded_shader_get_proc(name);if(f)return f;
    f=rmi_vk_profile_pipeline_get_proc(name);if(f)return f;
    f=rmi_vk_dynamic_get_proc(name);if(f)return f;
    f=rmi_vk_image_get_proc(name);if(f)return f;
    f=rmi_vk_transfer_get_proc(name);if(f)return f;
    f=rmi_vk_device_resources_get_proc(name);if(f)return f;
    return rmi_vk_sync_get_device_proc(name);
}
PFN_vkVoidFunction VKAPI_CALL rmi_vk_window_get_proc(VkInstance h,const char *name) {
    if(!name)return NULL;
    MATCH(GetInstanceProcAddr,rmi_vk_window_get_proc)
    MATCH(EnumerateInstanceLayerProperties,instance_layers)
    MATCH(EnumerateInstanceExtensionProperties,instance_extensions)
    MATCH(CreateInstance,create_instance)
    if(!instance(h))return NULL;
    MATCH(DestroyInstance,destroy_instance) MATCH(EnumeratePhysicalDevices,enumerate_physical)
    MATCH(EnumerateDeviceExtensionProperties,device_exts) MATCH(CreateDevice,create_device)
    if(!strcmp(name,"vkGetPhysicalDeviceLuosManagedProfile"))return (PFN_vkVoidFunction)(PFN_rmi_vk_managed_profile)managed_profile;
    MATCH(GetPhysicalDeviceProperties,managed_properties) MATCH(GetPhysicalDeviceQueueFamilyProperties,managed_queues)
    MATCH(GetPhysicalDeviceMemoryProperties2,memory_properties2)
    MATCH(GetPhysicalDeviceFeatures,managed_features) MATCH(GetPhysicalDeviceFeatures2,managed_features2)
    MATCH(GetPhysicalDeviceFormatProperties,format_features) MATCH(GetPhysicalDeviceImageFormatProperties,image_limits)
    MATCH(DestroySurfaceKHR,rmi_vk_window_destroy_surface) MATCH(GetDeviceProcAddr,dev_proc)
    PFN_vkVoidFunction f=rmi_vk_wsi_get_instance_proc(name);if(f)return f;
    return strncmp(name,"vkGetPhysicalDevice",19)==0?rmi_vk_standard_get_proc(name):NULL;
}
#undef MATCH
