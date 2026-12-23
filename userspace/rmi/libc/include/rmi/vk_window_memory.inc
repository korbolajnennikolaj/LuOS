/* SPDX-License-Identifier: MIT */
/* Native profile: one bind or cache operation per call. Batches are refused
 * rather than returning success after completing only a prefix. */
static VkResult mapped_range_call(VkDevice h,uint32_t count,const VkMappedMemoryRange *r,bool inv){
    rmi_vk_device_resources_t *d=rmi_vk_device_resources_from(h);if(!d)return VK_ERROR_DEVICE_LOST;
    if(count!=1)return rmi_vk_device_resources_result(d->status=RMI_ERR_NOIMPL);
    if(!r||r->sType!=VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE||r->pNext||!r->memory||r->offset>INT64_MAX||
       (!r->size||(r->size!=VK_WHOLE_SIZE&&r->size>INT64_MAX)))return rmi_vk_device_resources_result(d->status=RMI_ERR_INVAL);
    rmi_value_t a[]={rmi_media_int(d->session),rmi_media_int((uintptr_t)r->memory),rmi_media_int(r->offset),rmi_media_int((int64_t)r->size),rmi_media_int(inv)};
    return rmi_vk_device_resources_result(rmi_vk_device_resource_zero(d,"mapped_range",a,5));
}
static VKAPI_ATTR VkResult VKAPI_CALL flush_ranges(VkDevice h,uint32_t n,const VkMappedMemoryRange *r){return mapped_range_call(h,n,r,false);}
static VKAPI_ATTR VkResult VKAPI_CALL invalidate_ranges(VkDevice h,uint32_t n,const VkMappedMemoryRange *r){return mapped_range_call(h,n,r,true);}
static VKAPI_ATTR VkResult VKAPI_CALL bind_buffer_memory2(VkDevice h,uint32_t n,const VkBindBufferMemoryInfo *i){
    if(n!=1)return VK_ERROR_FEATURE_NOT_PRESENT;
    if(!i||i->sType!=VK_STRUCTURE_TYPE_BIND_BUFFER_MEMORY_INFO||i->pNext)return VK_ERROR_INITIALIZATION_FAILED;
    return rmi_vk_device_BindBufferMemory(h,i->buffer,i->memory,i->memoryOffset);
}
static VKAPI_ATTR VkResult VKAPI_CALL bind_image_memory2(VkDevice h,uint32_t n,const VkBindImageMemoryInfo *i){
    if(n!=1)return VK_ERROR_FEATURE_NOT_PRESENT;
    if(!i||i->sType!=VK_STRUCTURE_TYPE_BIND_IMAGE_MEMORY_INFO||i->pNext)return VK_ERROR_INITIALIZATION_FAILED;
    return rmi_vk_image_BindImageMemory(h,i->image,i->memory,i->memoryOffset);
}
static VKAPI_ATTR void VKAPI_CALL memory_properties2(VkPhysicalDevice h,VkPhysicalDeviceMemoryProperties2 *out){
    struct window_instance *w=from_physical(h);if(!w||!out||out->sType!=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_PROPERTIES_2)return;
    if(out->pNext){memset(&out->memoryProperties,0,sizeof(out->memoryProperties));w->physical.status=RMI_ERR_NOIMPL;return;}
    rmi_vk_standard_GetPhysicalDeviceMemoryProperties(h,&out->memoryProperties);
}
