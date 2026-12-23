/* SPDX-License-Identifier: MIT */
#ifndef LUOS_RMI_VK_IMAGES_H
#define LUOS_RMI_VK_IMAGES_H
#include <rmi/vk_device_resources.h>
enum {RVI_CREATE,RVI_DESTROY,RVI_REQ,RVI_BIND,RVI_VIEW_CREATE,RVI_VIEW_DESTROY,RVI_SAMPLER_CREATE,RVI_SAMPLER_DESTROY};
static inline int rmi_vk_image_call(rmi_vk_device_resources_t *d,unsigned op,const uint64_t *a,unsigned count,int64_t *out,unsigned nr){
    if(!d||d->owner!=getpid()||!a||!count||count>11||nr>3)return RMI_ERR_INVAL;
    rmi_space_t sp=rmi_import(RMI_NAMED,"gpu_vk_images");if(!sp)return d->status=RMI_ERR_NOENT;
    rmi_value_t args[]={rmi_vk_device_resource_int(d->session),rmi_vk_device_resource_int(op),rmi_vk_device_resource_bytes(a,count*8)};
    rmi_value_t ret[3]={{0}};int n=0,r=rmi_call(sp,"call",args,3,ret,3,&n);
    if(!r && n!=(int)nr)r=RMI_ERR_PROTO;
    for(unsigned k=0;!r&&k<nr;k++){
        if(ret[k].type!=RMI_INT||ret[k].u.i<0||(!out&&ret[k].u.i!=0))r=RMI_ERR_PROTO;
        else if(out)out[k]=ret[k].u.i;
    }
    __atomic_store_n(&d->status,r,__ATOMIC_RELEASE);return r;
}
static VKAPI_ATTR inline VkResult VKAPI_CALL rmi_vk_image_CreateImage(VkDevice device,const VkImageCreateInfo *i,const VkAllocationCallbacks *allocator,VkImage *out){
    rmi_vk_device_resources_t *d=rmi_vk_device_resources_from(device);if(!d||!out)return VK_ERROR_INITIALIZATION_FAILED;*out=VK_NULL_HANDLE;
    if(!i||i->sType!=VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO)return rmi_vk_device_resources_result(d->status=RMI_ERR_INVAL);
    if(allocator||i->pNext||i->flags||i->imageType!=VK_IMAGE_TYPE_2D||i->extent.depth!=1||i->samples!=VK_SAMPLE_COUNT_1_BIT||
       i->tiling!=VK_IMAGE_TILING_OPTIMAL||i->initialLayout!=VK_IMAGE_LAYOUT_UNDEFINED||i->sharingMode!=VK_SHARING_MODE_EXCLUSIVE||
       i->queueFamilyIndexCount||i->pQueueFamilyIndices)return rmi_vk_device_resources_result(d->status=RMI_ERR_NOIMPL);
    const uint64_t a[]={i->format,i->extent.width,i->extent.height,i->mipLevels,i->arrayLayers,i->usage};
    int64_t t=0;int r=rmi_vk_image_call(d,RVI_CREATE,a,6,&t,1);
    if(!r&&t<=0)r=d->status=RMI_ERR_PROTO;if(!r)*out=(VkImage)(uintptr_t)t;
    return rmi_vk_device_resources_result(r);
}
static VKAPI_ATTR inline void VKAPI_CALL rmi_vk_image_DestroyImage(VkDevice device,VkImage image,const VkAllocationCallbacks *allocator){
    rmi_vk_device_resources_t *d=rmi_vk_device_resources_from(device);if(!d||!image)return;
    if(allocator){d->status=RMI_ERR_NOIMPL;return;}uint64_t a=(uintptr_t)image;(void)rmi_vk_image_call(d,RVI_DESTROY,&a,1,NULL,1);
}
static VKAPI_ATTR inline void VKAPI_CALL rmi_vk_image_GetImageMemoryRequirements(VkDevice device,VkImage image,VkMemoryRequirements *out){
    rmi_vk_device_resources_t *d=rmi_vk_device_resources_from(device);if(!d||!out)return;
    memset(out,0,sizeof(*out));int64_t v[3]={0};uint64_t a=(uintptr_t)image;
    if(!rmi_vk_image_call(d,RVI_REQ,&a,1,v,3)){
        if(!v[0]||!v[1]||!v[2]||v[2]>UINT32_MAX){d->status=RMI_ERR_PROTO;return;}
        out->size=v[0];out->alignment=v[1];out->memoryTypeBits=(uint32_t)v[2];
    }
}
static VKAPI_ATTR inline void VKAPI_CALL rmi_vk_image_GetImageMemoryRequirements2(VkDevice device,const VkImageMemoryRequirementsInfo2 *i,VkMemoryRequirements2 *out){
    rmi_vk_device_resources_t *d=rmi_vk_device_resources_from(device);if(!d||!out)return;
    memset(&out->memoryRequirements,0,sizeof(out->memoryRequirements));
    if(!i||i->pNext||i->sType!=VK_STRUCTURE_TYPE_IMAGE_MEMORY_REQUIREMENTS_INFO_2||out->sType!=VK_STRUCTURE_TYPE_MEMORY_REQUIREMENTS_2){d->status=RMI_ERR_NOIMPL;return;}
    if(rmi_vk_device_dedicated_query(d,out->pNext,(uintptr_t)i->image,1))return;
    rmi_vk_image_GetImageMemoryRequirements(device,i->image,&out->memoryRequirements);
}
static VKAPI_ATTR inline VkResult VKAPI_CALL rmi_vk_image_BindImageMemory(VkDevice device,VkImage image,VkDeviceMemory memory,VkDeviceSize offset){
    rmi_vk_device_resources_t *d=rmi_vk_device_resources_from(device);if(!d)return VK_ERROR_INITIALIZATION_FAILED;
    uint64_t a[]={(uintptr_t)image,(uintptr_t)memory,offset};
    return rmi_vk_device_resources_result(rmi_vk_image_call(d,RVI_BIND,a,3,NULL,1));
}
static inline int rmi_vk_img_component(VkComponentSwizzle a,VkComponentSwizzle identity){return a==VK_COMPONENT_SWIZZLE_IDENTITY||a==identity;}
static VKAPI_ATTR inline VkResult VKAPI_CALL rmi_vk_image_CreateImageView(VkDevice device,const VkImageViewCreateInfo *i,const VkAllocationCallbacks *allocator,VkImageView *out){
    rmi_vk_device_resources_t *d=rmi_vk_device_resources_from(device);if(!d||!out)return VK_ERROR_INITIALIZATION_FAILED;*out=VK_NULL_HANDLE;
    if(!i||i->sType!=VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO)return rmi_vk_device_resources_result(d->status=RMI_ERR_INVAL);
    if(allocator||i->pNext||i->flags||!rmi_vk_img_component(i->components.r,VK_COMPONENT_SWIZZLE_R)||
       !rmi_vk_img_component(i->components.g,VK_COMPONENT_SWIZZLE_G)||!rmi_vk_img_component(i->components.b,VK_COMPONENT_SWIZZLE_B)||
       !rmi_vk_img_component(i->components.a,VK_COMPONENT_SWIZZLE_A))return rmi_vk_device_resources_result(d->status=RMI_ERR_NOIMPL);
    const VkImageSubresourceRange *s=&i->subresourceRange;uint64_t a[]={(uintptr_t)i->image,i->viewType,i->format,s->aspectMask,s->baseMipLevel,s->levelCount,s->baseArrayLayer,s->layerCount};
    int64_t token=0;int r=rmi_vk_image_call(d,RVI_VIEW_CREATE,a,8,&token,1);
    if(!r&&token<=0)r=d->status=RMI_ERR_PROTO;if(!r)*out=(VkImageView)(uintptr_t)token;return rmi_vk_device_resources_result(r);
}
static VKAPI_ATTR inline void VKAPI_CALL rmi_vk_image_DestroyImageView(VkDevice device,VkImageView view,const VkAllocationCallbacks *allocator){
    rmi_vk_device_resources_t *d=rmi_vk_device_resources_from(device);if(!d||!view)return;
    if(allocator){d->status=RMI_ERR_NOIMPL;return;}uint64_t a=(uintptr_t)view;(void)rmi_vk_image_call(d,RVI_VIEW_DESTROY,&a,1,NULL,1);
}
static VKAPI_ATTR inline VkResult VKAPI_CALL rmi_vk_image_CreateSampler(VkDevice device,const VkSamplerCreateInfo *i,const VkAllocationCallbacks *allocator,VkSampler *out){
    rmi_vk_device_resources_t *d=rmi_vk_device_resources_from(device);if(!d||!out)return VK_ERROR_INITIALIZATION_FAILED;*out=VK_NULL_HANDLE;
    if(!i||i->sType!=VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO)return rmi_vk_device_resources_result(d->status=RMI_ERR_INVAL);
    if(allocator||i->pNext||i->flags||i->anisotropyEnable||i->unnormalizedCoordinates||i->mipLodBias!=0)
        return rmi_vk_device_resources_result(d->status=RMI_ERR_NOIMPL);
    uint32_t lo=0,hi=0;memcpy(&lo,&i->minLod,4);memcpy(&hi,&i->maxLod,4);
    if(lo==UINT32_C(0x80000000))lo=0;if(hi==UINT32_C(0x80000000))hi=0;
    uint64_t a[]={i->magFilter,i->minFilter,i->mipmapMode,i->addressModeU,i->addressModeV,i->addressModeW,i->compareEnable,
        i->compareEnable?i->compareOp:VK_COMPARE_OP_NEVER,i->borderColor,lo,hi};
    int64_t token=0;int r=rmi_vk_image_call(d,RVI_SAMPLER_CREATE,a,11,&token,1);
    if(!r&&token<=0)r=d->status=RMI_ERR_PROTO;if(!r)*out=(VkSampler)(uintptr_t)token;return rmi_vk_device_resources_result(r);
}
static VKAPI_ATTR inline void VKAPI_CALL rmi_vk_image_DestroySampler(VkDevice device,VkSampler sampler,const VkAllocationCallbacks *allocator){
    rmi_vk_device_resources_t *d=rmi_vk_device_resources_from(device);if(!d||!sampler)return;
    if(allocator){d->status=RMI_ERR_NOIMPL;return;}uint64_t a=(uintptr_t)sampler;(void)rmi_vk_image_call(d,RVI_SAMPLER_DESTROY,&a,1,NULL,1);
}
static inline PFN_vkVoidFunction rmi_vk_image_get_proc(const char *n){
    if(!n)return NULL;
#define RVI_PROC(x) if(!strcmp(n,"vk"#x)){PFN_vk##x f=rmi_vk_image_##x;return (PFN_vkVoidFunction)f;}
    RVI_PROC(CreateSampler) RVI_PROC(DestroySampler)
    RVI_PROC(CreateImage) RVI_PROC(DestroyImage) RVI_PROC(GetImageMemoryRequirements) RVI_PROC(GetImageMemoryRequirements2)
    RVI_PROC(BindImageMemory) RVI_PROC(CreateImageView) RVI_PROC(DestroyImageView)
#undef RVI_PROC
    return NULL;
}
#endif
