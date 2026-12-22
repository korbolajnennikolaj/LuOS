/* SPDX-License-Identifier: MIT */
#ifndef LUOS_VK_DESCRIPTORS_H
#define LUOS_VK_DESCRIPTORS_H
#include <rmi/vk_device_resources.h>
#include <rmi/vk_descriptor_wire.h>
#ifdef __cplusplus
extern "C" {
#endif
static inline int rmi_vk_desc_call(rmi_vk_device_resources_t *p,const char *name,rmi_value_t *args,int n,int64_t *token,int64_t *tokens,unsigned count){
    rmi_space_t desc=rmi_import(RMI_NAMED,"gpu_vk_descriptors");if(!desc)return p->status=RMI_ERR_NOENT;
    rmi_value_t v={0};int nr=0,r=rmi_call(desc,name,args,n,&v,1,&nr);
    if(!r) {
        if(nr!=1)r=RMI_ERR_PROTO;
        else if(tokens) {
            if(v.type!=RMI_BYTES||v.u.b.len!=count*8||!v.u.b.data)r=RMI_ERR_PROTO;
            else {memcpy(tokens,v.u.b.data,count*8);for(unsigned i=0;i<count;++i)if(tokens[i]<=0)r=RMI_ERR_PROTO;}
        } else if(v.type!=RMI_INT||(token?v.u.i<=0:v.u.i!=0))r=RMI_ERR_PROTO;
        else if(token)*token=v.u.i;
    }
    rmi_value_free(&v);return p->status=r;
}
static VKAPI_ATTR inline VkResult VKAPI_CALL rmi_vk_device_CreateDescriptorSetLayout(VkDevice device,const VkDescriptorSetLayoutCreateInfo *pCreateInfo,const VkAllocationCallbacks *pAllocator,VkDescriptorSetLayout *pSetLayout){
    rmi_vk_device_resources_t *p=rmi_vk_device_resources_from(device);if(!p)return VK_ERROR_UNKNOWN;
    if(pSetLayout)*pSetLayout=VK_NULL_HANDLE;
    const VkDescriptorSetLayoutCreateInfo *i=pCreateInfo;
    if(!i||!pSetLayout||i->sType!=VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO||!i->bindingCount||
        i->bindingCount>RMI_VK_DESC_MAX_BINDINGS||!i->pBindings)return rmi_vk_device_resources_result(p->status=RMI_ERR_INVAL);
    if(i->pNext||i->flags||pAllocator)return rmi_vk_device_resources_result(p->status=RMI_ERR_NOIMPL);
    uint32_t vertex=0,fragment=0;
    for(uint32_t n=0;n<i->bindingCount;++n){
        const VkDescriptorSetLayoutBinding *b=&i->pBindings[n];
        if(b->binding>=RMI_VK_DESC_MAX_BINDINGS||((vertex|fragment)&(1u<<b->binding)))return rmi_vk_device_resources_result(p->status=RMI_ERR_INVAL);
        if(b->descriptorType!=VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER||b->descriptorCount!=1||b->pImmutableSamplers||
           !b->stageFlags||(b->stageFlags&~(VK_SHADER_STAGE_VERTEX_BIT|VK_SHADER_STAGE_FRAGMENT_BIT)))
            return rmi_vk_device_resources_result(p->status=RMI_ERR_NOIMPL);
        if(b->stageFlags&VK_SHADER_STAGE_VERTEX_BIT)vertex|=1u<<b->binding;
        if(b->stageFlags&VK_SHADER_STAGE_FRAGMENT_BIT)fragment|=1u<<b->binding;
    }
    rmi_value_t a[]={rmi_vk_device_resource_int(p->session),rmi_vk_device_resource_int(vertex),rmi_vk_device_resource_int(fragment)};
    int64_t token=0;int r=rmi_vk_desc_call(p,"layout_create",a,3,&token,NULL,0);if(!r)*pSetLayout=(VkDescriptorSetLayout)(uintptr_t)token;
    return rmi_vk_device_resources_result(r);
}
static VKAPI_ATTR inline void VKAPI_CALL rmi_vk_device_DestroyDescriptorSetLayout(VkDevice device,VkDescriptorSetLayout descriptorSetLayout,const VkAllocationCallbacks *pAllocator){
    rmi_vk_device_resources_t *p=rmi_vk_device_resources_from(device);if(!p)return;
    if(!descriptorSetLayout){p->status=RMI_OK;return;}if(pAllocator){p->status=RMI_ERR_NOIMPL;return;}
    int64_t token;if(rmi_vk_device_resource_token((uintptr_t)descriptorSetLayout,&token)){p->status=RMI_ERR_INVAL;return;}
    rmi_value_t a[]={rmi_vk_device_resource_int(p->session),rmi_vk_device_resource_int(token)};
    rmi_vk_desc_call(p,"layout_destroy",a,2,NULL,NULL,0);
}
static VKAPI_ATTR inline VkResult VKAPI_CALL rmi_vk_device_CreateDescriptorPool(VkDevice device,const VkDescriptorPoolCreateInfo *pCreateInfo,const VkAllocationCallbacks *pAllocator,VkDescriptorPool *pDescriptorPool){
    rmi_vk_device_resources_t *p=rmi_vk_device_resources_from(device);if(!p)return VK_ERROR_UNKNOWN;
    if(pDescriptorPool)*pDescriptorPool=VK_NULL_HANDLE;
    const VkDescriptorPoolCreateInfo *i=pCreateInfo;
    if(!i||!pDescriptorPool||i->sType!=VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO||!i->maxSets||!i->pPoolSizes||!i->poolSizeCount)
        return rmi_vk_device_resources_result(p->status=RMI_ERR_INVAL);
    if(i->pNext||pAllocator||i->poolSizeCount!=1||i->pPoolSizes[0].type!=VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER||
        (i->flags&~VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT))return rmi_vk_device_resources_result(p->status=RMI_ERR_NOIMPL);
    rmi_value_t a[]={rmi_vk_device_resource_int(p->session),rmi_vk_device_resource_int(i->maxSets),rmi_vk_device_resource_int(i->pPoolSizes[0].descriptorCount),rmi_vk_device_resource_int(i->flags)};
    int64_t token=0;int r=rmi_vk_desc_call(p,"pool_create",a,4,&token,NULL,0);if(!r)*pDescriptorPool=(VkDescriptorPool)(uintptr_t)token;
    return rmi_vk_device_resources_result(r);
}
static VKAPI_ATTR inline void VKAPI_CALL rmi_vk_device_DestroyDescriptorPool(VkDevice device,VkDescriptorPool descriptorPool,const VkAllocationCallbacks *pAllocator){
    rmi_vk_device_resources_t *p=rmi_vk_device_resources_from(device);if(!p)return;
    if(!descriptorPool){p->status=RMI_OK;return;}if(pAllocator){p->status=RMI_ERR_NOIMPL;return;}
    int64_t token;if(rmi_vk_device_resource_token((uintptr_t)descriptorPool,&token)){p->status=RMI_ERR_INVAL;return;}
    rmi_value_t a[]={rmi_vk_device_resource_int(p->session),rmi_vk_device_resource_int(token)};
    rmi_vk_desc_call(p,"pool_destroy",a,2,NULL,NULL,0);
}
static VKAPI_ATTR inline VkResult VKAPI_CALL rmi_vk_device_AllocateDescriptorSets(VkDevice device,const VkDescriptorSetAllocateInfo *pAllocateInfo,VkDescriptorSet *pDescriptorSets){
    rmi_vk_device_resources_t *p=rmi_vk_device_resources_from(device);if(!p)return VK_ERROR_UNKNOWN;
    const VkDescriptorSetAllocateInfo *i=pAllocateInfo;
    if(!i||!pDescriptorSets||i->sType!=VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO||!i->descriptorSetCount||
       i->descriptorSetCount>RMI_VK_DESC_MAX_SETS||!i->pSetLayouts)return rmi_vk_device_resources_result(p->status=RMI_ERR_INVAL);
    for(unsigned n=0;n<i->descriptorSetCount;++n)pDescriptorSets[n]=VK_NULL_HANDLE;
    if(i->pNext)return rmi_vk_device_resources_result(p->status=RMI_ERR_NOIMPL);
    int64_t pool,layouts[RMI_VK_DESC_MAX_SETS],tokens[RMI_VK_DESC_MAX_SETS];
    if(rmi_vk_device_resource_token((uintptr_t)i->descriptorPool,&pool))return rmi_vk_device_resources_result(p->status=RMI_ERR_INVAL);
    for(unsigned n=0;n<i->descriptorSetCount;++n)if(rmi_vk_device_resource_token((uintptr_t)i->pSetLayouts[n],&layouts[n]))
        return rmi_vk_device_resources_result(p->status=RMI_ERR_INVAL);
    rmi_value_t a[]={rmi_vk_device_resource_int(p->session),rmi_vk_device_resource_int(pool),rmi_vk_device_resource_bytes(layouts,i->descriptorSetCount*8)};
    int r=rmi_vk_desc_call(p,"sets_allocate",a,3,NULL,tokens,i->descriptorSetCount);
    if(!r)for(unsigned n=0;n<i->descriptorSetCount;++n)pDescriptorSets[n]=(VkDescriptorSet)(uintptr_t)tokens[n];
    return rmi_vk_device_resources_result(r);
}
static VKAPI_ATTR inline VkResult VKAPI_CALL rmi_vk_device_FreeDescriptorSets(VkDevice device,VkDescriptorPool descriptorPool,uint32_t descriptorSetCount,const VkDescriptorSet *pDescriptorSets){
    rmi_vk_device_resources_t *p=rmi_vk_device_resources_from(device);if(!p)return VK_ERROR_UNKNOWN;
    if(descriptorSetCount>RMI_VK_DESC_MAX_SETS||(descriptorSetCount&&!pDescriptorSets))return rmi_vk_device_resources_result(p->status=RMI_ERR_INVAL);
    int64_t pool,tokens[RMI_VK_DESC_MAX_SETS]={0};
    if(rmi_vk_device_resource_token((uintptr_t)descriptorPool,&pool))return rmi_vk_device_resources_result(p->status=RMI_ERR_INVAL);
    for(unsigned n=0;n<descriptorSetCount;++n)if(pDescriptorSets[n]&&rmi_vk_device_resource_token((uintptr_t)pDescriptorSets[n],&tokens[n]))
        return rmi_vk_device_resources_result(p->status=RMI_ERR_INVAL);
    rmi_value_t a[]={rmi_vk_device_resource_int(p->session),rmi_vk_device_resource_int(pool),rmi_vk_device_resource_bytes(tokens,descriptorSetCount*8)};
    return rmi_vk_device_resources_result(rmi_vk_desc_call(p,"sets_free",a,3,NULL,NULL,0));
}
static VKAPI_ATTR inline void VKAPI_CALL rmi_vk_device_UpdateDescriptorSets(VkDevice device,uint32_t descriptorWriteCount,const VkWriteDescriptorSet *pDescriptorWrites,uint32_t descriptorCopyCount,const VkCopyDescriptorSet *pDescriptorCopies){
    rmi_vk_device_resources_t *p=rmi_vk_device_resources_from(device);if(!p)return;
    if(descriptorCopyCount||pDescriptorCopies){p->status=RMI_ERR_NOIMPL;return;}
    if(descriptorWriteCount>RMI_VK_DESC_MAX_WRITES||(descriptorWriteCount&&!pDescriptorWrites)){p->status=RMI_ERR_INVAL;return;}
    struct rmi_vk_descriptor_write writes[RMI_VK_DESC_MAX_WRITES]={0};
    for(unsigned n=0;n<descriptorWriteCount;++n){
        const VkWriteDescriptorSet *w=&pDescriptorWrites[n];
        if(w->sType!=VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET||w->dstBinding>=RMI_VK_DESC_MAX_BINDINGS||
           rmi_vk_device_resource_token((uintptr_t)w->dstSet,&writes[n].set)){p->status=RMI_ERR_INVAL;return;}
        if(w->pNext||w->descriptorType!=VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER||w->descriptorCount!=1||w->dstArrayElement||
           w->pImageInfo||w->pTexelBufferView||!w->pBufferInfo||w->pBufferInfo[0].range!=RMI_VK_DESC_RANGE){
            p->status=RMI_ERR_NOIMPL;return;
        }
        if(rmi_vk_device_resource_token((uintptr_t)w->pBufferInfo[0].buffer,&writes[n].buffer)){p->status=RMI_ERR_INVAL;return;}
        writes[n].offset=w->pBufferInfo[0].offset;writes[n].binding=w->dstBinding;
    }
    rmi_value_t a[]={rmi_vk_device_resource_int(p->session),rmi_vk_device_resource_bytes(writes,descriptorWriteCount*sizeof(*writes))};
    rmi_vk_desc_call(p,"update",a,2,NULL,NULL,0);
}
static inline PFN_vkVoidFunction rmi_vk_descriptors_get_proc(const char *name){
    if(!name)return NULL;
#define RMI_VKD_PROC(n) if(!strcmp(name,"vk" #n)){PFN_vk##n f=rmi_vk_device_##n;return (PFN_vkVoidFunction)f;}
    RMI_VKD_PROC(CreateDescriptorSetLayout) RMI_VKD_PROC(DestroyDescriptorSetLayout)
    RMI_VKD_PROC(CreateDescriptorPool) RMI_VKD_PROC(DestroyDescriptorPool)
    RMI_VKD_PROC(AllocateDescriptorSets) RMI_VKD_PROC(FreeDescriptorSets) RMI_VKD_PROC(UpdateDescriptorSets)
#undef RMI_VKD_PROC
    return NULL;
}
#ifdef __cplusplus
}
#endif
#endif
