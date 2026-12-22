/* SPDX-License-Identifier: MIT */
#include <rmi/vk_device_resources.h>
#include <stdio.h>
#include <string.h>

#define CHECK(expr) do{if(!(expr)){printf("resource test failed: %s (%d)\n",#expr,rmi_vk_device_resources_status(&storage));rc=1;goto done;}}while(0)
static uint8_t input[32771],output[32771];
int main(void){
    rmi_space_t gpu=rmi_import(RMI_NAMED,"gpu");
    rmi_value_t a[]={rmi_vk_device_resource_int(1),rmi_vk_device_resource_int(-1),rmi_vk_device_resource_int(-1),rmi_vk_device_resource_int(1)},r[5];
    int n=0;if(!gpu||rmi_call(gpu,"vk_surface_open",a,4,r,5,&n)||n!=5||r[0].type!=RMI_INT){puts("resource test could not open software Vulkan surface");return 1;}
    int64_t session=r[0].u.i;VkDevice device=VK_NULL_HANDLE;rmi_vk_device_resources_t storage;
    int rc=rmi_vk_device_resources_bind(&storage,session,&device);
    if(rc){printf("device bind failed: %d\n",rc);goto close;}
    PFN_vkCreateBuffer create=(PFN_vkCreateBuffer)rmi_vk_device_resources_get_proc("vkCreateBuffer");
    PFN_vkDestroyBuffer destroy=(PFN_vkDestroyBuffer)rmi_vk_device_resources_get_proc("vkDestroyBuffer");
    PFN_vkGetBufferMemoryRequirements requirements=(PFN_vkGetBufferMemoryRequirements)rmi_vk_device_resources_get_proc("vkGetBufferMemoryRequirements");
    PFN_vkAllocateMemory allocate=(PFN_vkAllocateMemory)rmi_vk_device_resources_get_proc("vkAllocateMemory");
    PFN_vkFreeMemory release=(PFN_vkFreeMemory)rmi_vk_device_resources_get_proc("vkFreeMemory");
    PFN_vkBindBufferMemory bind=(PFN_vkBindBufferMemory)rmi_vk_device_resources_get_proc("vkBindBufferMemory");
    VkBuffer one=VK_NULL_HANDLE,two=VK_NULL_HANDLE;VkDeviceMemory mem=VK_NULL_HANDLE;
    VkBufferCreateInfo bi={.sType=VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,.size=65536,.usage=VK_BUFFER_USAGE_TRANSFER_SRC_BIT|VK_BUFFER_USAGE_TRANSFER_DST_BIT,.sharingMode=VK_SHARING_MODE_EXCLUSIVE};
    VkBuffer bad=VK_NULL_HANDLE;VkBufferCreateInfo bad_info=bi;bad_info.pNext=&bi;
    CHECK(create(device,&bad_info,NULL,&bad)==VK_ERROR_FEATURE_NOT_PRESENT&&!bad);
    CHECK(!rmi_vk_device_resources_get_proc("vkMapMemory"));
    CHECK(create(device,&bi,NULL,&one)==VK_SUCCESS&&one);
    CHECK(create(device,&bi,NULL,&two)==VK_SUCCESS&&two&&two!=one);
    VkMemoryRequirements req1={0},req2={0};requirements(device,one,&req1);CHECK(!storage.status&&req1.size>=bi.size&&req1.alignment&&req1.memoryTypeBits);
    requirements(device,two,&req2);CHECK(!storage.status&&req2.size>=bi.size&&req2.alignment&&req2.memoryTypeBits);
    uint32_t bits=req1.memoryTypeBits&req2.memoryTypeBits;CHECK(bits);
    uint32_t type=0;while(!(bits&(1u<<type)))++type;
    uint64_t second=(req1.size+req2.alignment-1)&~(req2.alignment-1);
    VkMemoryAllocateInfo ai={.sType=VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,.allocationSize=second+req2.size,.memoryTypeIndex=type};
    CHECK(allocate(device,&ai,NULL,&mem)==VK_SUCCESS&&mem);
    memset(output,0xff,sizeof(output));CHECK(!rmi_vk_device_resources_read(device,mem,0,output,sizeof(output)));
    for(size_t i=0;i<sizeof(output);++i)CHECK(!output[i]);
    CHECK(bind(device,one,mem,0)==VK_SUCCESS);
    CHECK(bind(device,two,mem,0)!=VK_SUCCESS&&storage.status==RMI_ERR_INVAL);
    CHECK(bind(device,two,mem,second)==VK_SUCCESS);
    release(device,mem,NULL);CHECK(storage.status==RMI_ERR_BUSY);
    for(size_t i=0;i<sizeof(input);++i)input[i]=(uint8_t)(i*13u+(i>>5));
    CHECK(!rmi_vk_device_resources_write(device,mem,second+3,input,sizeof(input)));
    CHECK(!rmi_vk_device_resources_read(device,mem,second+3,output,sizeof(output))&&!memcmp(input,output,sizeof(input)));
    CHECK(rmi_vk_device_resources_write(device,mem,ai.allocationSize-1,input,2)==RMI_ERR_INVAL);
    requirements(device,(VkBuffer)(uintptr_t)mem,&req1);CHECK(storage.status==RMI_ERR_NOENT);
    destroy(device,one,NULL);CHECK(!storage.status);VkBuffer stale=one;one=VK_NULL_HANDLE;
    requirements(device,stale,&req1);CHECK(storage.status==RMI_ERR_NOENT);
    destroy(device,two,NULL);CHECK(!storage.status);two=VK_NULL_HANDLE;
    release(device,mem,NULL);CHECK(!storage.status);VkDeviceMemory stale_mem=mem;mem=VK_NULL_HANDLE;
    CHECK(rmi_vk_device_resources_read(device,stale_mem,0,output,1)==RMI_ERR_NOENT);
    printf("Vulkan resource zero init, requirements, non-overlap, %zu-byte staged write/read, stale and typed-token refusal: PASS\n",sizeof(input));
done:
    if(one)destroy(device,one,NULL);
    if(two)destroy(device,two,NULL);
    if(mem)release(device,mem,NULL);
    rmi_vk_device_resources_unbind(&storage);
close:
    {rmi_value_t c=rmi_vk_device_resource_int(session),out;int nr=0;if(rmi_call(gpu,"vk_surface_close",&c,1,&out,1,&nr))rc=1;}
    return rc;
}
