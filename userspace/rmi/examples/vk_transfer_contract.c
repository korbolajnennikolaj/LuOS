/* SPDX-License-Identifier: MIT */
#include <rmi/vk_transfer_standard.h>
#include <stdio.h>
#include <string.h>

#define CHECK(x) do {if(!(x)){printf("VK_TRANSFER fail %d: %s\n",__LINE__,#x);goto done;}} while(0)
enum {WORDS=16384};
static uint32_t src[WORDS],dst[WORDS];

static int buffer(VkDevice device,VkBuffer *buf,VkDeviceMemory *mem) {
    VkBufferCreateInfo bi={.sType=VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,.size=sizeof(src),
        .usage=VK_BUFFER_USAGE_TRANSFER_SRC_BIT|VK_BUFFER_USAGE_TRANSFER_DST_BIT,.sharingMode=VK_SHARING_MODE_EXCLUSIVE};
    if(rmi_vk_device_CreateBuffer(device,&bi,NULL,buf)!=VK_SUCCESS)return -1;
    VkMemoryRequirements req={0};rmi_vk_device_GetBufferMemoryRequirements(device,*buf,&req);
    if(!req.memoryTypeBits||!req.size)return -1;
    VkMemoryAllocateInfo ai={.sType=VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,.allocationSize=req.size,
        .memoryTypeIndex=(uint32_t)__builtin_ctz(req.memoryTypeBits)};
    if(rmi_vk_device_AllocateMemory(device,&ai,NULL,mem)!=VK_SUCCESS)return -1;
    return rmi_vk_device_BindBufferMemory(device,*buf,*mem,0)==VK_SUCCESS?0:-1;
}

int main(void) {
    rmi_space_t gpu=rmi_import(RMI_NAMED,"gpu");
    rmi_value_t args[]={rmi_vk_device_resource_int(1),rmi_vk_device_resource_int(-1),rmi_vk_device_resource_int(-1),rmi_vk_device_resource_int(1)},out[5];
    memset(out,0,sizeof(out));
    int n=0,r=rmi_call(gpu,"vk_surface_open",args,4,out,5,&n);
    if(r||n!=5||out[0].type!=RMI_INT||out[0].u.i<=0){printf("VK_TRANSFER surface failed %d\n",r);return 1;}
    int64_t session=out[0].u.i;
    int success=0;
    rmi_vk_device_resources_t storage;
    VkDevice device=VK_NULL_HANDLE;
    VkBuffer bufs[2]={VK_NULL_HANDLE,VK_NULL_HANDLE};
    VkDeviceMemory mems[2]={VK_NULL_HANDLE,VK_NULL_HANDLE};
    VkCommandPool pool=VK_NULL_HANDLE;
    VkCommandBuffer cmd=VK_NULL_HANDLE;
    VkQueue queue=VK_NULL_HANDLE;
    uint32_t family=0;

    CHECK(!rmi_vk_device_resources_bind(&storage,session,&device));
    CHECK(!rmi_vk_transfer_bind(device,&family));
    rmi_vk_transfer_GetDeviceQueue(device,family,0,&queue);
    CHECK(queue && !storage.status);
    CHECK(!buffer(device,&bufs[0],&mems[0]));
    CHECK(!buffer(device,&bufs[1],&mems[1]));
    for(uint32_t i=0;i<WORDS;i++)src[i]=0x1234abcdu^(i*2654435761u);
    CHECK(!rmi_vk_device_resources_write(device,mems[0],0,src,sizeof(src)));
    VkCommandPoolCreateInfo pi={.sType=VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
        .queueFamilyIndex=family,.flags=VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT};
    CHECK(rmi_vk_transfer_CreateCommandPool(device,&pi,NULL,&pool)==VK_SUCCESS);
    VkCommandBufferAllocateInfo ai={.sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,.commandPool=pool,
        .level=VK_COMMAND_BUFFER_LEVEL_PRIMARY,.commandBufferCount=1};
    CHECK(rmi_vk_transfer_AllocateCommandBuffers(device,&ai,&cmd)==VK_SUCCESS);
    VkCommandBufferBeginInfo begin={.sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,.flags=VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
    CHECK(rmi_vk_transfer_BeginCommandBuffer(cmd,&begin)==VK_SUCCESS);
    rmi_vk_transfer_command_t *proxy=rmi_vk_transfer_cmd(cmd);
    CHECK(proxy);
    uint64_t overlap[]={proxy->token,(uintptr_t)bufs[0],(uintptr_t)bufs[0],0,4,8};
    CHECK(rmi_vk_transfer_call(proxy->state,RVT_COPY,overlap,6,NULL)==RMI_ERR_INVAL);
    uint64_t out_of_bounds[]={proxy->token,(uintptr_t)bufs[0],sizeof(src),4,0};
    CHECK(rmi_vk_transfer_call(proxy->state,RVT_FILL,out_of_bounds,5,NULL)==RMI_ERR_INVAL);
    rmi_vk_transfer_CmdFillBuffer(cmd,bufs[0],4096,4096,0x11223344u);
    CHECK(!rmi_vk_transfer_command_status(cmd));
    VkBufferCopy copy={.size=sizeof(src)};
    rmi_vk_transfer_CmdCopyBuffer(cmd,bufs[0],bufs[1],1,&copy);
    CHECK(!rmi_vk_transfer_command_status(cmd));
    rmi_vk_device_DestroyBuffer(device,bufs[0],NULL);CHECK(storage.status==RMI_ERR_BUSY);
    CHECK(rmi_vk_transfer_EndCommandBuffer(cmd)==VK_SUCCESS);
    VkSubmitInfo submit={.sType=VK_STRUCTURE_TYPE_SUBMIT_INFO,.commandBufferCount=1,.pCommandBuffers=&cmd};
    CHECK(rmi_vk_transfer_QueueSubmit(queue,1,&submit,VK_NULL_HANDLE)==VK_SUCCESS);
    /* Completed one-time commands cannot be submitted again; the native
       fence has retired the resource lease, so data is immediately readable. */
    CHECK(!rmi_vk_device_resources_read(device,mems[1],0,dst,sizeof(dst)));
    for(uint32_t i=0;i<WORDS;i++)CHECK(dst[i]==(i>=1024&&i<2048?0x11223344u:src[i]));
    CHECK(rmi_vk_transfer_QueueSubmit(queue,1,&submit,VK_NULL_HANDLE)!=VK_SUCCESS);
    CHECK(rmi_vk_transfer_ResetCommandBuffer(cmd,0)==VK_SUCCESS);
    /* A reusable command instead holds its resource references until reset. */
    begin.flags=0;
    CHECK(rmi_vk_transfer_BeginCommandBuffer(cmd,&begin)==VK_SUCCESS);
    rmi_vk_transfer_CmdCopyBuffer(cmd,bufs[0],bufs[1],1,&copy);
    CHECK(!rmi_vk_transfer_command_status(cmd));
    CHECK(rmi_vk_transfer_EndCommandBuffer(cmd)==VK_SUCCESS);
    CHECK(rmi_vk_transfer_QueueSubmit(queue,1,&submit,VK_NULL_HANDLE)==VK_SUCCESS);
    CHECK(rmi_vk_device_resources_read(device,mems[1],0,dst,4)==RMI_ERR_BUSY);
    CHECK(rmi_vk_transfer_ResetCommandBuffer(cmd,0)==VK_SUCCESS);
    CHECK(!rmi_vk_device_resources_read(device,mems[1],0,dst,sizeof(dst)));
    for(uint32_t i=0;i<WORDS;i++)CHECK(dst[i]==(i>=1024&&i<2048?0x11223344u:src[i]));
    puts("VK ONE-TIME LEASE RETIRE + REPLAY REJECT + REUSABLE LEASE RETAIN PASS");
    int64_t stale=proxy->token;uint64_t stale_args[]={(uint64_t)stale};
    rmi_vk_transfer_FreeCommandBuffers(device,pool,1,&cmd);CHECK(!storage.status);
    CHECK(rmi_vk_transfer_call(rmi_vk_transfer_from(device),RVT_SUBMIT,stale_args,1,NULL)==RMI_ERR_NOENT);
    rmi_vk_transfer_DestroyCommandPool(device,pool,NULL);CHECK(!storage.status);pool=VK_NULL_HANDLE;
    printf("VK_TRANSFER copy/fill %u bytes, exact payload %08x %08x, refs/stale/overlap/range PASS\n",
        (unsigned)sizeof(dst),dst[1024],dst[3000]);
    success=1;
done:
    if(device) {
        if(rmi_vk_transfer_from(device)) (void)rmi_vk_transfer_unbind(device);
        for(unsigned i=0;i<2;i++) {
            if(bufs[i])rmi_vk_device_DestroyBuffer(device,bufs[i],NULL);
            if(mems[i])rmi_vk_device_FreeMemory(device,mems[i],NULL);
        }
        (void)rmi_vk_device_resources_unbind(&storage);
    }
    rmi_value_t a=rmi_vk_device_resource_int(session),z={0};n=0;
    if(rmi_call(gpu,"vk_surface_close",&a,1,&z,1,&n))success=0;
    return success?0:1;
}
