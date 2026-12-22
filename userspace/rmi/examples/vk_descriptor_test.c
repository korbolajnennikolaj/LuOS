/* SPDX-License-Identifier: MIT */
#include <rmi/vk_descriptors.h>
#include <rmi/vk_surface_draw.h>
#include <stdio.h>
#define CHECK(x) do {if(!(x)){printf("VK DESCRIPTOR FAIL line=%d status=%d\n",__LINE__,p.status);goto fail;}}while(0)
int main(void){
    rmi_vk_device_resources_t p={0};
    rmi_space_t gpu=rmi_import(RMI_NAMED,"gpu");int64_t session=0;
    rmi_value_t a[]={rmi_vk_draw_int(1),rmi_vk_draw_int(-1),rmi_vk_draw_int(-1),rmi_vk_draw_int(1)},out[5]={0};
    int n=0;VkDevice d=VK_NULL_HANDLE;
    CHECK(gpu&&!rmi_call(gpu,"vk_surface_open",a,4,out,5,&n)&&n==5);
    session=out[0].u.i;CHECK(session>0&&!rmi_vk_device_resources_bind(&p,session,&d));
    PFN_vkCreateDescriptorSetLayout cl=(PFN_vkCreateDescriptorSetLayout)rmi_vk_descriptors_get_proc("vkCreateDescriptorSetLayout");
    PFN_vkDestroyDescriptorSetLayout dl=(PFN_vkDestroyDescriptorSetLayout)rmi_vk_descriptors_get_proc("vkDestroyDescriptorSetLayout");
    PFN_vkCreateDescriptorPool cp=(PFN_vkCreateDescriptorPool)rmi_vk_descriptors_get_proc("vkCreateDescriptorPool");
    PFN_vkDestroyDescriptorPool dp=(PFN_vkDestroyDescriptorPool)rmi_vk_descriptors_get_proc("vkDestroyDescriptorPool");
    PFN_vkAllocateDescriptorSets as=(PFN_vkAllocateDescriptorSets)rmi_vk_descriptors_get_proc("vkAllocateDescriptorSets");
    PFN_vkFreeDescriptorSets fs=(PFN_vkFreeDescriptorSets)rmi_vk_descriptors_get_proc("vkFreeDescriptorSets");
    PFN_vkUpdateDescriptorSets us=(PFN_vkUpdateDescriptorSets)rmi_vk_descriptors_get_proc("vkUpdateDescriptorSets");
    CHECK(cl&&dl&&cp&&dp&&as&&fs&&us);
    VkDescriptorSetLayoutBinding bindings[2]={{.binding=0,.descriptorType=VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,.descriptorCount=1,.stageFlags=VK_SHADER_STAGE_VERTEX_BIT},
      {.binding=2,.descriptorType=VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,.descriptorCount=1,.stageFlags=VK_SHADER_STAGE_FRAGMENT_BIT}};
    VkDescriptorSetLayoutCreateInfo li={.sType=VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,.bindingCount=2,.pBindings=bindings};
    VkDescriptorSetLayout l=VK_NULL_HANDLE;CHECK(cl(d,&li,NULL,&l)==VK_SUCCESS&&l);
    VkDescriptorPoolSize ps={.type=VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,.descriptorCount=4};
    VkDescriptorPoolCreateInfo pi={.sType=VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,.flags=VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT,
       .maxSets=2,.poolSizeCount=1,.pPoolSizes=&ps};
    VkDescriptorPool pool=VK_NULL_HANDLE;CHECK(cp(d,&pi,NULL,&pool)==VK_SUCCESS&&pool);
    VkDescriptorSetLayout ls[2]={l,l};
    VkDescriptorSetAllocateInfo ai={.sType=VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,.descriptorPool=pool,.descriptorSetCount=2,.pSetLayouts=ls};
    VkDescriptorSet sets[2]={0};CHECK(as(d,&ai,sets)==VK_SUCCESS&&sets[0]&&sets[1]&&sets[0]!=sets[1]);
    VkDescriptorSet extra=VK_NULL_HANDLE;ai.descriptorSetCount=1;CHECK(as(d,&ai,&extra)!=VK_SUCCESS&&p.status==RMI_ERR_NOSPACE);
    dl(d,l,NULL);CHECK(p.status==RMI_ERR_BUSY);
    VkBuffer bufs[2]={0};VkDeviceMemory mem[2]={0};VkBufferCreateInfo bi={.sType=VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
       .size=64,.usage=VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,.sharingMode=VK_SHARING_MODE_EXCLUSIVE};
    for(unsigned j=0;j<2;++j){
        CHECK(rmi_vk_device_CreateBuffer(d,&bi,NULL,&bufs[j])==VK_SUCCESS);
        VkMemoryRequirements req={0};rmi_vk_device_GetBufferMemoryRequirements(d,bufs[j],&req);CHECK(p.status==RMI_OK&&req.memoryTypeBits&&req.size>=64);
        unsigned type=0;while(!(req.memoryTypeBits&(1u<<type)))++type;
        VkMemoryAllocateInfo mi={.sType=VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,.allocationSize=req.size,.memoryTypeIndex=type};
        CHECK(rmi_vk_device_AllocateMemory(d,&mi,NULL,&mem[j])==VK_SUCCESS);
        CHECK(rmi_vk_device_BindBufferMemory(d,bufs[j],mem[j],0)==VK_SUCCESS);
        float values[4]={0.5f,0.25f,0.125f,1.f};CHECK(!rmi_vk_device_resources_write(d,mem[j],0,values,sizeof(values)));
    }
    VkDescriptorBufferInfo db[2]={{.buffer=bufs[0],.range=16},{.buffer=bufs[1],.range=16}};
    VkWriteDescriptorSet w[2]={{.sType=VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,.dstSet=sets[0],.dstBinding=0,
        .descriptorCount=1,.descriptorType=VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,.pBufferInfo=&db[0]},
      {.sType=VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,.dstSet=sets[0],.dstBinding=2,
        .descriptorCount=1,.descriptorType=VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,.pBufferInfo=&db[1]}};
    us(d,2,w,0,NULL);CHECK(!p.status);
    rmi_vk_device_DestroyBuffer(d,bufs[0],NULL);CHECK(p.status==RMI_ERR_BUSY);
    db[0].offset=4096;us(d,1,w,0,NULL);CHECK(p.status==RMI_ERR_INVAL);db[0].offset=0;
    w[0].dstBinding=1;us(d,1,w,0,NULL);CHECK(p.status==RMI_ERR_INVAL);w[0].dstBinding=0;
    w[0].pBufferInfo=&db[1];us(d,1,w,0,NULL);CHECK(!p.status);
    rmi_vk_device_DestroyBuffer(d,bufs[0],NULL);CHECK(!p.status);
    rmi_vk_device_FreeMemory(d,mem[0],NULL);CHECK(!p.status);
    CHECK(fs(d,pool,1,&sets[0])==VK_SUCCESS);
    us(d,1,w,0,NULL);CHECK(p.status==RMI_ERR_NOENT);
    rmi_vk_device_DestroyBuffer(d,bufs[1],NULL);CHECK(!p.status);
    rmi_vk_device_FreeMemory(d,mem[1],NULL);CHECK(!p.status);
    dp(d,pool,NULL);CHECK(!p.status);
    dl(d,l,NULL);CHECK(!p.status);
    CHECK(!rmi_vk_device_resources_unbind(&p));
    CHECK(!rmi_vk_draw_call(gpu,"vk_surface_close",(rmi_value_t[]){rmi_vk_draw_int(session)},1));session=0;
    puts("VK DESCRIPTOR PASS real UBO sets/layout/pool ownership and replacement");return 0;
fail:
    if(session)rmi_vk_draw_call(gpu,"vk_surface_close",(rmi_value_t[]){rmi_vk_draw_int(session)},1);
    return 1;
}
