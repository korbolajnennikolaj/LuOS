/* SPDX-License-Identifier: MIT */
#include <rmi/vk_standard.h>
#include <stdio.h>
#define CHECK(x) do {if(!(x)){printf("VK QUERY FAIL %d status=%d\n",__LINE__,rmi_vk_standard_physical_status(&storage));goto fail;}}while(0)
int main(void) {
    rmi_vk_standard_physical_t storage={0};
    rmi_space_t gpu=rmi_import(RMI_NAMED,"gpu");
    rmi_value_t a[]={rmi_vk_draw_int(1),rmi_vk_draw_int(-1),rmi_vk_draw_int(-1),rmi_vk_draw_int(1)};
    rmi_value_t opened[5]={0};int n=0;
    int64_t session=0;uint32_t families=0,count=0;
    VkPhysicalDevice physical=VK_NULL_HANDLE;
    CHECK(gpu && !rmi_call(gpu,"vk_surface_open",a,4,opened,5,&n) && n==5);
    session=opened[0].u.i;CHECK(session>0);
    CHECK(!rmi_vk_standard_physical_bind(&storage,session,&physical));
    PFN_vkGetPhysicalDeviceProperties props=(PFN_vkGetPhysicalDeviceProperties)rmi_vk_standard_get_proc("vkGetPhysicalDeviceProperties");
    PFN_vkGetPhysicalDeviceFeatures feat=(PFN_vkGetPhysicalDeviceFeatures)rmi_vk_standard_get_proc("vkGetPhysicalDeviceFeatures");
    PFN_vkGetPhysicalDeviceMemoryProperties mem=(PFN_vkGetPhysicalDeviceMemoryProperties)rmi_vk_standard_get_proc("vkGetPhysicalDeviceMemoryProperties");
    PFN_vkGetPhysicalDeviceFormatProperties fmt=(PFN_vkGetPhysicalDeviceFormatProperties)rmi_vk_standard_get_proc("vkGetPhysicalDeviceFormatProperties");
    PFN_vkGetPhysicalDeviceQueueFamilyProperties queues=(PFN_vkGetPhysicalDeviceQueueFamilyProperties)rmi_vk_standard_get_proc("vkGetPhysicalDeviceQueueFamilyProperties");
    PFN_vkGetPhysicalDeviceImageFormatProperties image=(PFN_vkGetPhysicalDeviceImageFormatProperties)rmi_vk_standard_get_proc("vkGetPhysicalDeviceImageFormatProperties");
    CHECK(props&&feat&&mem&&fmt&&queues&&image);
    VkPhysicalDeviceProperties p={0};props(physical,&p);
    CHECK(!rmi_vk_standard_physical_status(&storage)&&p.deviceType==VK_PHYSICAL_DEVICE_TYPE_CPU&&p.apiVersion&&p.deviceName[0]);
    VkPhysicalDeviceFeatures f={0};feat(physical,&f);CHECK(!rmi_vk_standard_physical_status(&storage)&&f.robustBufferAccess<=1);
    VkPhysicalDeviceMemoryProperties m={0};mem(physical,&m);
    CHECK(!rmi_vk_standard_physical_status(&storage)&&m.memoryTypeCount&&m.memoryHeapCount);
    VkFormatProperties format={0};fmt(physical,VK_FORMAT_B8G8R8A8_UNORM,&format);
    CHECK(!rmi_vk_standard_physical_status(&storage)&&(format.optimalTilingFeatures&VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT));
    queues(physical,&families,NULL);CHECK(!rmi_vk_standard_physical_status(&storage)&&families);
    count=1;VkQueueFamilyProperties q[2]={{0}};q[1].queueCount=777;
    queues(physical,&count,q);CHECK(!rmi_vk_standard_physical_status(&storage)&&count==1&&q[0].queueCount&&q[1].queueCount==777);
    count=0;queues(physical,&count,q);CHECK(!rmi_vk_standard_physical_status(&storage)&&!count);
    count=families;VkQueueFamilyProperties full[RMI_VK_QUERY_MAX_FAMILIES]={{0}};
    CHECK(count<=RMI_VK_QUERY_MAX_FAMILIES);
    queues(physical,&count,full);CHECK(!rmi_vk_standard_physical_status(&storage)&&count==families);
    VkImageFormatProperties ip={0};
    CHECK(image(physical,VK_FORMAT_B8G8R8A8_UNORM,VK_IMAGE_TYPE_2D,VK_IMAGE_TILING_OPTIMAL,VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT,0,&ip)==VK_SUCCESS &&
        !rmi_vk_standard_physical_status(&storage)&&ip.maxExtent.width>0);
    format.optimalTilingFeatures=123;fmt(physical,(VkFormat)0x7fffffff,&format);
    CHECK(rmi_vk_standard_physical_status(&storage)==RMI_ERR_INVAL&&format.optimalTilingFeatures==123);
    CHECK(!rmi_vk_draw_call(gpu,"vk_surface_close",(rmi_value_t[]){rmi_vk_draw_int(session)},1));session=0;
    props(physical,&p);CHECK(rmi_vk_standard_physical_status(&storage)!=RMI_OK);
    rmi_vk_standard_physical_unbind(&storage);
    printf("VK QUERY PASS %s families=%u memory_types=%u max_image=%u\n",p.deviceName,families,m.memoryTypeCount,ip.maxExtent.width);
    return 0;
fail:
    if(session)rmi_vk_draw_call(gpu,"vk_surface_close",(rmi_value_t[]){rmi_vk_draw_int(session)},1);
    return 1;
}
