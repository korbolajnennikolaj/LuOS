/* SPDX-License-Identifier: MIT */
#include <rmi/vk_dispatch.h>
#include <stdio.h>
#define CHECK(x) do{if(!(x)){printf("VK SYNC FAIL %s (device=%d physical=%d)\n",#x,rmi_vk_device_resources_status(&storage),rmi_vk_standard_physical_status(&physical_storage));rc=1;goto done;}}while(0)
int main(void){
    rmi_space_t gpu=rmi_import(RMI_NAMED,"gpu");
    rmi_value_t a[]={rmi_vk_device_resource_int(1),rmi_vk_device_resource_int(-1),rmi_vk_device_resource_int(-1),rmi_vk_device_resource_int(1)},r[5];
    int n=0;if(!gpu||rmi_call(gpu,"vk_surface_open",a,4,r,5,&n)||n!=5||r[0].type!=RMI_INT){puts("VK SYNC FAIL surface open");return 1;}
    int64_t session=r[0].u.i;VkDevice device=VK_NULL_HANDLE;VkPhysicalDevice physical=VK_NULL_HANDLE;
    rmi_vk_device_resources_t storage;memset(&storage,0,sizeof(storage));rmi_vk_standard_physical_t physical_storage;memset(&physical_storage,0,sizeof(physical_storage));
    uint32_t family=0;int closed=0,rc=0;
    CHECK(!rmi_vk_device_resources_bind(&storage,session,&device));
    CHECK(!rmi_vk_standard_physical_bind(&physical_storage,session,&physical));
    CHECK(!rmi_vk_transfer_bind(device,&family));
    PFN_vkGetDeviceQueue get=(PFN_vkGetDeviceQueue)rmi_vk_dispatch_get_device_proc("vkGetDeviceQueue");
    PFN_vkDeviceWaitIdle device_idle=(PFN_vkDeviceWaitIdle)rmi_vk_dispatch_get_device_proc("vkDeviceWaitIdle");
    PFN_vkQueueWaitIdle queue_idle=(PFN_vkQueueWaitIdle)rmi_vk_dispatch_get_device_proc("vkQueueWaitIdle");
    PFN_vkEnumerateDeviceExtensionProperties extensions=(PFN_vkEnumerateDeviceExtensionProperties)rmi_vk_dispatch_get_physical_proc("vkEnumerateDeviceExtensionProperties");
    CHECK(get&&device_idle&&queue_idle&&extensions);
    CHECK(!rmi_vk_dispatch_get_device_proc("vkEnumerateDeviceExtensionProperties")&&!rmi_vk_dispatch_get_physical_proc("vkQueueWaitIdle"));
    uint32_t count=100;CHECK(extensions(physical,NULL,&count,NULL)==VK_SUCCESS&&count==0);
    VkExtensionProperties ext;memset(&ext,0x55,sizeof(ext));count=1;
    CHECK(extensions(physical,NULL,&count,&ext)==VK_SUCCESS&&count==0&&ext.extensionName[0]==0x55);
    count=1;CHECK(extensions(physical,"VK_LAYER_external",&count,&ext)==VK_ERROR_LAYER_NOT_PRESENT&&count==1);
    VkQueue queue=VK_NULL_HANDLE;get(device,family,1,&queue);CHECK(!queue&&storage.status==RMI_ERR_INVAL);
    get(device,(family^1u),0,&queue);CHECK(!queue&&storage.status==RMI_ERR_INVAL);
    get(device,family,0,&queue);CHECK(queue&&!storage.status);
    CHECK(queue_idle(queue)==VK_SUCCESS&&!storage.status);
    CHECK(device_idle(device)==VK_SUCCESS&&!storage.status);
    {rmi_value_t x=rmi_vk_device_resource_int(session),out;int nr=0;CHECK(!rmi_call(gpu,"vk_surface_close",&x,1,&out,1,&nr));closed=1;}
    CHECK(queue_idle(queue)!=VK_SUCCESS&&storage.status==RMI_ERR_NOENT);
    count=5;CHECK(extensions(physical,NULL,&count,NULL)!=VK_SUCCESS&&count==5&&physical_storage.status==RMI_ERR_NOENT);
    get(device,family,0,&queue);CHECK(!queue&&storage.status==RMI_ERR_NOENT);
    puts("VK SYNC PASS native queue identity, queue/device idle, no advertised device extensions, stale session rejection");
done:
    if(storage.transfer_state)rmi_vk_transfer_unbind(device);
    if(storage.tag)rmi_vk_device_resources_unbind(&storage);
    if(physical_storage.tag)rmi_vk_standard_physical_unbind(&physical_storage);
    if(!closed){rmi_value_t x=rmi_vk_device_resource_int(session),out;int nr=0;if(rmi_call(gpu,"vk_surface_close",&x,1,&out,1,&nr))rc=1;}
    return rc;
}
