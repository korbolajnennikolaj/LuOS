/* SPDX-License-Identifier: MIT */
#ifndef RMI_VK_MIXED_H
#define RMI_VK_MIXED_H
#include <rmi/vk_device_resources.h>
#include <rmi/vk_mixed_wire.h>
#include <stdbool.h>
/* Standard-signature device entrypoints for the native owner-scoped mixed
 * descriptor profile. It has distinct layout/set tokens from the older
 * single-uniform draw profile. Unsupported fields are not stripped. */
static inline int rvm_status(rmi_vk_device_resources_t *d, int rc) {
    if (d)
        __atomic_store_n(&d->status, rc, __ATOMIC_RELEASE);
    return rc;
}
static inline VkResult rvm_result(rmi_vk_device_resources_t *d, int rc) {
    return rmi_vk_device_resources_result(rvm_status(d, rc));
}
static inline int rvm_call(rmi_vk_device_resources_t *d, struct rmi_vk_mixed_request *q, int64_t *out,
                           unsigned count) {
    if (!d || !q || !count || count > 8)
        return RMI_ERR_INVAL;
    rmi_space_t space = rmi_import(RMI_NAMED, "gpu_vk_descriptors");
    if (!space)
        return rvm_status(d, RMI_ERR_NOENT);
    q->version = 1;
    rmi_value_t a[] = {rmi_vk_device_resource_int(d->session), rmi_vk_device_resource_bytes(q, sizeof(*q))},
                v[8] = {0};
    int n = 0, rc = rmi_call(space, "mixed", a, 2, v, 8, &n);
    if (!rc && n != (int)count)
        rc = RMI_ERR_PROTO;
    for (unsigned i = 0; !rc && i < count; i++) {
        if (v[i].type != RMI_INT || (out ? v[i].u.i <= 0 : v[i].u.i != 0))
            rc = RMI_ERR_PROTO;
        else if (out)
            out[i] = v[i].u.i;
    }
    return rvm_status(d, rc);
}
static VKAPI_ATTR inline VkResult VKAPI_CALL
rvm_CreateDescriptorSetLayout(VkDevice h, const VkDescriptorSetLayoutCreateInfo *i,
                              const VkAllocationCallbacks *a, VkDescriptorSetLayout *out) {
    rmi_vk_device_resources_t *d = rmi_vk_device_resources_from(h);
    if (!d)
        return VK_ERROR_DEVICE_LOST;
    if (!out)
        return rvm_result(d, RMI_ERR_INVAL);
    *out = VK_NULL_HANDLE;
    if (!i || i->sType != VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO ||
        (i->bindingCount && !i->pBindings))
        return rvm_result(d, RMI_ERR_INVAL);
    if (i->pNext || i->flags || a || i->bindingCount > RMI_VK_MIXED_ITEMS)
        return rvm_result(d, RMI_ERR_NOIMPL);
    struct rmi_vk_mixed_request q = {0};
    q.op = RVM_LAYOUT;
    q.count = i->bindingCount;
    for (unsigned k = 0; k < q.count; k++) {
        const VkDescriptorSetLayoutBinding *b = i->pBindings + k;
        if (b->pImmutableSamplers)
            return rvm_result(d, RMI_ERR_NOIMPL);
        q.item[k].binding = b->binding;
        q.item[k].type = b->descriptorType;
        q.item[k].count = b->descriptorCount;
        q.item[k].stages = b->stageFlags;
    }
    int64_t token = 0;
    int rc = rvm_call(d, &q, &token, 1);
    if (!rc)
        *out = (VkDescriptorSetLayout)(uintptr_t)token;
    return rmi_vk_device_resources_result(rc);
}
static VKAPI_ATTR inline VkResult VKAPI_CALL rvm_CreateDescriptorPool(VkDevice h,
                                                                      const VkDescriptorPoolCreateInfo *i,
                                                                      const VkAllocationCallbacks *a,
                                                                      VkDescriptorPool *out) {
    rmi_vk_device_resources_t *d = rmi_vk_device_resources_from(h);
    if (!d)
        return VK_ERROR_DEVICE_LOST;
    if (!out)
        return rvm_result(d, RMI_ERR_INVAL);
    *out = VK_NULL_HANDLE;
    if (!i || i->sType != VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO || (i->poolSizeCount && !i->pPoolSizes))
        return rvm_result(d, RMI_ERR_INVAL);
    if (i->pNext || a || i->poolSizeCount > 3)
        return rvm_result(d, RMI_ERR_NOIMPL);
    struct rmi_vk_mixed_request q = {0};
    q.op = RVM_POOL;
    q.flags = i->flags;
    q.capacity = i->maxSets;
    q.count = i->poolSizeCount;
    for (unsigned k = 0; k < q.count; k++) {
        q.item[k].type = i->pPoolSizes[k].type;
        q.item[k].count = i->pPoolSizes[k].descriptorCount;
    }
    int64_t token = 0;
    int rc = rvm_call(d, &q, &token, 1);
    if (!rc)
        *out = (VkDescriptorPool)(uintptr_t)token;
    return rmi_vk_device_resources_result(rc);
}
static VKAPI_ATTR inline VkResult VKAPI_CALL rvm_AllocateDescriptorSets(VkDevice h,
                                                                        const VkDescriptorSetAllocateInfo *i,
                                                                        VkDescriptorSet *out) {
    rmi_vk_device_resources_t *d = rmi_vk_device_resources_from(h);
    if (!d)
        return VK_ERROR_DEVICE_LOST;
    if (!out || !i || i->sType != VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO || !i->descriptorSetCount ||
        !i->pSetLayouts)
        return rvm_result(d, RMI_ERR_INVAL);
    if (i->pNext || i->descriptorSetCount > RMI_VK_MIXED_SETS)
        return rvm_result(d, RMI_ERR_NOIMPL);
    struct rmi_vk_mixed_request q = {0};
    q.op = RVM_ALLOC;
    q.object = (uintptr_t)i->descriptorPool;
    q.count = i->descriptorSetCount;
    for (unsigned k = 0; k < q.count; k++) {
        q.item[k].resource = (uintptr_t)i->pSetLayouts[k];
        out[k] = VK_NULL_HANDLE;
    }
    int64_t tokens[RMI_VK_MIXED_SETS] = {0};
    int rc = rvm_call(d, &q, tokens, q.count);
    if (!rc)
        for (unsigned k = 0; k < q.count; k++)
            out[k] = (VkDescriptorSet)(uintptr_t)tokens[k];
    return rmi_vk_device_resources_result(rc);
}
static VKAPI_ATTR inline VkResult VKAPI_CALL rvm_FreeDescriptorSets(VkDevice h, VkDescriptorPool pool,
                                                                    uint32_t count,
                                                                    const VkDescriptorSet *sets) {
    rmi_vk_device_resources_t *d = rmi_vk_device_resources_from(h);
    if (!d)
        return VK_ERROR_DEVICE_LOST;
    if ((count && !sets) || count > RMI_VK_MIXED_SETS)
        return rvm_result(d, RMI_ERR_INVAL);
    struct rmi_vk_mixed_request q = {0};
    q.op = RVM_FREE;
    q.object = (uintptr_t)pool;
    q.count = count;
    for (unsigned i = 0; i < count; i++)
        q.item[i].resource = (uintptr_t)sets[i];
    return rmi_vk_device_resources_result(rvm_call(d, &q, NULL, 1));
}
static VKAPI_ATTR inline void VKAPI_CALL rvm_UpdateDescriptorSets(VkDevice h, uint32_t count,
                                                                  const VkWriteDescriptorSet *writes,
                                                                  uint32_t copies,
                                                                  const VkCopyDescriptorSet *copy) {
    (void)copy;
    rmi_vk_device_resources_t *d = rmi_vk_device_resources_from(h);
    if (!d)
        return;
    if (copies || count > RMI_VK_MIXED_ITEMS) {
        rvm_status(d, RMI_ERR_NOIMPL);
        return;
    }
    if (count && !writes) {
        rvm_status(d, RMI_ERR_INVAL);
        return;
    }
    struct rmi_vk_mixed_request q = {0};
    q.op = RVM_WRITE;
    for (unsigned j = 0; j < count; j++) {
        const VkWriteDescriptorSet *w = writes + j;
        if (w->sType != VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET || !w->descriptorCount ||
            w->descriptorCount > RMI_VK_MIXED_ITEMS - q.count ||
            w->dstArrayElement > UINT32_MAX - w->descriptorCount) {
            rvm_status(d, RMI_ERR_INVAL);
            return;
        }
        if (w->pNext) {
            rvm_status(d, RMI_ERR_NOIMPL);
            return;
        }
        bool image = w->descriptorType == VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        if (!image && w->descriptorType != VK_DESCRIPTOR_TYPE_STORAGE_BUFFER &&
            w->descriptorType != VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER) {
            rvm_status(d, RMI_ERR_NOIMPL);
            return;
        }
        if ((image && !w->pImageInfo) || (!image && !w->pBufferInfo)) {
            rvm_status(d, RMI_ERR_INVAL);
            return;
        }
        for (unsigned k = 0; k < w->descriptorCount; k++) {
            struct rmi_vk_mixed_item *a = q.item + q.count++;
            a->set = (uintptr_t)w->dstSet;
            a->binding = w->dstBinding;
            a->element = w->dstArrayElement + k;
            a->type = w->descriptorType;
            if (image) {
                const VkDescriptorImageInfo *i = w->pImageInfo + k;
                a->resource = (uintptr_t)i->imageView;
                a->sampler = (uintptr_t)i->sampler;
                a->image_layout = i->imageLayout;
            } else {
                const VkDescriptorBufferInfo *b = w->pBufferInfo + k;
                a->resource = (uintptr_t)b->buffer;
                a->offset = b->offset;
                a->range = b->range;
            }
        }
    }
    (void)rvm_call(d, &q, NULL, 1);
}
static VKAPI_ATTR inline VkResult VKAPI_CALL rvm_CreatePipelineLayout(VkDevice h,
                                                                      const VkPipelineLayoutCreateInfo *i,
                                                                      const VkAllocationCallbacks *a,
                                                                      VkPipelineLayout *out) {
    rmi_vk_device_resources_t *d = rmi_vk_device_resources_from(h);
    if (!d)
        return VK_ERROR_DEVICE_LOST;
    if (!out)
        return rvm_result(d, RMI_ERR_INVAL);
    *out = VK_NULL_HANDLE;
    if (!i || i->sType != VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO ||
        (i->setLayoutCount && !i->pSetLayouts) || (i->pushConstantRangeCount && !i->pPushConstantRanges))
        return rvm_result(d, RMI_ERR_INVAL);
    if (i->pNext || a || i->flags || i->setLayoutCount > RMI_VK_MIXED_SETS || i->pushConstantRangeCount > 2)
        return rvm_result(d, RMI_ERR_NOIMPL);
    struct rmi_vk_mixed_request q = {0};
    q.op = RVM_PIPE_LAYOUT;
    q.count = i->setLayoutCount;
    q.ranges = i->pushConstantRangeCount;
    for (unsigned k = 0; k < q.count; k++)
        q.item[k].resource = (uintptr_t)i->pSetLayouts[k];
    for (unsigned k = 0; k < q.ranges; k++) {
        struct rmi_vk_mixed_item *w = q.item + q.count + k;
        const VkPushConstantRange *p = i->pPushConstantRanges + k;
        w->stages = p->stageFlags;
        w->offset = p->offset;
        w->range = p->size;
    }
    int64_t token = 0;
    int rc = rvm_call(d, &q, &token, 1);
    if (!rc)
        *out = (VkPipelineLayout)(uintptr_t)token;
    return rmi_vk_device_resources_result(rc);
}
#define RVM_DESTROY(name, type, operation)                                                                     \
    static VKAPI_ATTR inline void VKAPI_CALL rvm_##name(VkDevice h, type handle,                               \
                                                        const VkAllocationCallbacks *a) {                      \
        rmi_vk_device_resources_t *d = rmi_vk_device_resources_from(h);                                        \
        if (!d || !handle)                                                                                     \
            return;                                                                                            \
        if (a) {                                                                                               \
            rvm_status(d, RMI_ERR_NOIMPL);                                                                     \
            return;                                                                                            \
        }                                                                                                      \
        struct rmi_vk_mixed_request q = {0};                                                                   \
        q.op = operation;                                                                                      \
        q.object = (uintptr_t)handle;                                                                          \
        (void)rvm_call(d, &q, NULL, 1);                                                                        \
    }
RVM_DESTROY(DestroyPipelineLayout, VkPipelineLayout, RVM_DROP_PIPE_LAYOUT)
RVM_DESTROY(DestroyDescriptorPool, VkDescriptorPool, RVM_DROP_POOL)
RVM_DESTROY(DestroyDescriptorSetLayout, VkDescriptorSetLayout, RVM_DROP_LAYOUT)
#undef RVM_DESTROY
static VKAPI_ATTR inline VkResult VKAPI_CALL rvm_ResetDescriptorPool(VkDevice h, VkDescriptorPool pool,
                                                                     VkDescriptorPoolResetFlags flags) {
    rmi_vk_device_resources_t *d = rmi_vk_device_resources_from(h);
    if (!d)
        return VK_ERROR_DEVICE_LOST;
    struct rmi_vk_mixed_request q = {0};
    q.op = RVM_RESET_POOL;
    q.flags = flags;
    q.object = (uintptr_t)pool;
    return rmi_vk_device_resources_result(rvm_call(d, &q, NULL, 1));
}
static inline PFN_vkVoidFunction rmi_vk_mixed_get_proc(const char *name) {
    if (!name)
        return NULL;
#define RVM_PROC(x)                                                                                            \
    if (!strcmp(name, "vk" #x)) {                                                                              \
        PFN_vk##x f = rvm_##x;                                                                                 \
        return (PFN_vkVoidFunction)f;                                                                          \
    }
    RVM_PROC(CreateDescriptorSetLayout)
    RVM_PROC(DestroyDescriptorSetLayout) RVM_PROC(CreateDescriptorPool) RVM_PROC(DestroyDescriptorPool)
        RVM_PROC(ResetDescriptorPool) RVM_PROC(AllocateDescriptorSets) RVM_PROC(FreeDescriptorSets)
            RVM_PROC(UpdateDescriptorSets) RVM_PROC(CreatePipelineLayout) RVM_PROC(DestroyPipelineLayout)
#undef RVM_PROC
                return NULL;
}
#endif
