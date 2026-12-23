#include "components/Memory/heap.h"
/* SPDX-License-Identifier: MIT */
/* Distinct from the historical four-vec4 shader profile. Neither entry
 * point accepts the other profile's layouts or sets. New shader/pipeline
 * admission must verify compatible resource shape before binding these. */
#define MD_LAYOUTS 64u
#define MD_POOLS 32u
#define MD_SETS 256u
#define MD_PIPE_LAYOUTS 64u
#define MD_KINDS 3u
#define MD_STAGES (VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT)
struct md_binding {
    uint8_t binding, type, count, stages, first;
};
struct md_layout {
    struct basis b;
    unsigned refs, nb, slots, kind[MD_KINDS];
    struct md_binding binding[RMI_VK_MIXED_ITEMS];
};
struct md_pool {
    struct basis b;
    unsigned capacity, sets, free_flags, max[MD_KINDS], used[MD_KINDS];
};
struct md_slot {
    int64_t resource, sampler;
    uint32_t type, image_layout;
    uint64_t offset, range;
};
struct md_set {
    struct basis b;
    int64_t pool, layout;
    unsigned refs;
    struct md_slot slot[RMI_VK_MIXED_SLOTS];
};
struct md_pipe {
    struct basis b;
    unsigned refs, count, ranges;
    int64_t layout[RMI_VK_MIXED_SETS];
    VkPushConstantRange push[2];
};
static struct md_layout md_layouts[MD_LAYOUTS];
static struct md_pool md_pools[MD_POOLS];
static struct md_set md_sets[MD_SETS];
static struct md_pipe md_pipes[MD_PIPE_LAYOUTS];
static const uint32_t md_types[] = {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                                    VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER};
static int md_kind(uint32_t t) {
    for (unsigned i = 0; i < MD_KINDS; i++)
        if (md_types[i] == t)
            return (int)i;
    return -1;
}
#define MD_FIND(fn, tp, arr)                                                                                   \
    static struct tp *fn(const struct gpu_vk_session_view *v, int64_t id) {                                    \
        for (unsigned i = 0; i < sizeof(arr) / sizeof(arr[0]); i++)                                            \
            if (match(&arr[i].b, v, id))                                                                       \
                return arr + i;                                                                                \
        return NULL;                                                                                           \
    }
MD_FIND(md_layout_find, md_layout, md_layouts)
MD_FIND(md_pool_find, md_pool, md_pools)
MD_FIND(md_set_find, md_set, md_sets)
MD_FIND(md_pipe_find, md_pipe, md_pipes)
#undef MD_FIND
static int md_limits(const struct gpu_vk_session_view *v, VkPhysicalDeviceLimits *limits, bool *uncertain) {
    VkPhysicalDeviceProperties p = {0};
    struct mesa_dc *d = mesa_dc_new();
    if (!d)
        return RMI_ERR_NOMEM;
    uint32_t o = mesa_dc_out(d, sizeof(p));
    if (mesa_dc_call(d, "vkGetPhysicalDeviceProperties", 2, (uint64_t[]){v->physical, o}, 2, 0) < 0) {
        mesa_dc_free(d);
        return RMI_ERR_NOMEM;
    }
    int r = run(d, false, &p, sizeof(p), uncertain);
    if (!r)
        *limits = p.limits;
    return r;
}
static int md_create_result(struct mesa_dc *d, const char *name, uint64_t device, uint32_t info,
                            uint64_t *native, bool *uncertain) {
    uint32_t out = mesa_dc_out(d, 8);
    if (mesa_dc_call(d, name, 4, (uint64_t[]){device, info, 0, out}, 10, 0) < 0) {
        mesa_dc_free(d);
        return RMI_ERR_NOMEM;
    }
    int r = run(d, true, native, 8, uncertain);
    if (!r && !*native) {
        *uncertain = true;
        return RMI_ERR_IO;
    }
    return r;
}
static int md_layout_create(const struct gpu_vk_session_view *v, const struct rmi_vk_mixed_request *q,
                            int64_t *out, bool *uncertain) {
    if (q->flags || q->count > RMI_VK_MIXED_ITEMS)
        return RMI_ERR_NOIMPL;
    unsigned at = 0;
    while (at < MD_LAYOUTS && md_layouts[at].b.token)
        at++;
    if (at == MD_LAYOUTS || serial == INT64_MAX)
        return RMI_ERR_NOSPACE;
    struct md_layout desc = {0};
    VkDescriptorSetLayoutBinding host[RMI_VK_MIXED_ITEMS] = {0};
    for (unsigned i = 0; i < q->count; i++) {
        const struct rmi_vk_mixed_item *a = q->item + i;
        int k = md_kind(a->type);
        if (a->binding > 255 || k < 0 || !a->stages || (a->stages & ~MD_STAGES) || !a->count ||
            a->count > RMI_VK_MIXED_SLOTS - desc.slots)
            return RMI_ERR_INVAL;
        for (unsigned j = 0; j < i; j++)
            if (desc.binding[j].binding == a->binding)
                return RMI_ERR_INVAL;
        desc.binding[i] = (struct md_binding){a->binding, a->type, a->count, a->stages, desc.slots};
        desc.kind[k] += a->count;
        desc.slots += a->count;
        desc.nb++;
        host[i] = (VkDescriptorSetLayoutBinding){.binding = a->binding,
                                                 .descriptorType = a->type,
                                                 .descriptorCount = a->count,
                                                 .stageFlags = a->stages};
    }
    struct mesa_dc *d = mesa_dc_new();
    if (!d)
        return RMI_ERR_NOMEM;
    VkDescriptorSetLayoutCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
                                          .bindingCount = desc.nb};
    uint32_t info = mesa_dc_in(d, &ci, sizeof(ci));
    if (desc.nb) {
        uint32_t b = mesa_dc_in(d, host, desc.nb * sizeof(*host));
        mesa_dc_fix(d, info + offsetof(VkDescriptorSetLayoutCreateInfo, pBindings), b);
    }
    uint64_t native = 0;
    int r = md_create_result(d, "vkCreateDescriptorSetLayout", v->device, info, &native, uncertain);
    if (!r) {
        desc.b = basis(v, native);
        md_layouts[at] = desc;
        *out = desc.b.token;
    }
    return r;
}
static int md_pool_create(const struct gpu_vk_session_view *v, const struct rmi_vk_mixed_request *q,
                          int64_t *out, bool *uncertain) {
    if (q->count > MD_KINDS || !q->capacity || q->capacity > 2048 ||
        (q->flags & ~VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT))
        return RMI_ERR_NOIMPL;
    unsigned at = 0;
    while (at < MD_POOLS && md_pools[at].b.token)
        at++;
    if (at == MD_POOLS || serial == INT64_MAX)
        return RMI_ERR_NOSPACE;
    struct md_pool spec = {.capacity = q->capacity, .free_flags = q->flags};
    VkDescriptorPoolSize host[MD_KINDS] = {0};
    for (unsigned i = 0; i < q->count; i++) {
        const struct rmi_vk_mixed_item *a = q->item + i;
        int k = md_kind(a->type);
        if (k < 0 || !a->count || a->count > 8192 || spec.max[k])
            return RMI_ERR_INVAL;
        spec.max[k] = a->count;
        host[i] = (VkDescriptorPoolSize){.type = a->type, .descriptorCount = a->count};
    }
    VkDescriptorPoolCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
                                     .flags = q->flags,
                                     .maxSets = q->capacity,
                                     .poolSizeCount = q->count};
    struct mesa_dc *d = mesa_dc_new();
    if (!d)
        return RMI_ERR_NOMEM;
    uint32_t info = mesa_dc_in(d, &ci, sizeof(ci));
    if (q->count) {
        uint32_t b = mesa_dc_in(d, host, q->count * sizeof(*host));
        mesa_dc_fix(d, info + offsetof(VkDescriptorPoolCreateInfo, pPoolSizes), b);
    }
    uint64_t native = 0;
    int r = md_create_result(d, "vkCreateDescriptorPool", v->device, info, &native, uncertain);
    if (!r) {
        spec.b = basis(v, native);
        md_pools[at] = spec;
        *out = spec.b.token;
    }
    return r;
}
static void md_unref_slot(const struct gpu_vk_session_view *v, const struct md_slot *slot) {
    if (!slot->resource)
        return;
    if (slot->type == VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER)
        gpu_vk_resource_sample_unref_locked(v, slot->resource, slot->sampler);
    else
        gpu_vk_resource_buffer_unref_locked(v, slot->resource);
}
static void md_forget(const struct gpu_vk_session_view *v, struct md_set *s) {
    struct md_pool *p = md_pool_find(v, s->pool);
    struct md_layout *l = md_layout_find(v, s->layout);
    if (l) {
        for (unsigned j = 0; j < l->slots; j++)
            md_unref_slot(v, s->slot + j);
        if (l->refs)
            l->refs--;
        if (p) {
            p->sets--;
            for (unsigned k = 0; k < MD_KINDS; k++)
                p->used[k] -= l->kind[k];
        }
    }
    memset(s, 0, sizeof(*s));
}
static int md_alloc(const struct gpu_vk_session_view *v, const struct rmi_vk_mixed_request *q, int64_t *out,
                    bool *uncertain) {
    unsigned n = q->count;
    if (!n || n > RMI_VK_MIXED_SETS)
        return RMI_ERR_INVAL;
    struct md_pool *pool = md_pool_find(v, q->object);
    if (!pool)
        return RMI_ERR_NOENT;
    unsigned need[MD_KINDS] = {0}, at[RMI_VK_MIXED_SETS], found = 0;
    struct md_layout *ls[RMI_VK_MIXED_SETS];
    uint64_t handles[RMI_VK_MIXED_SETS];
    if (n > pool->capacity - pool->sets || serial > INT64_MAX - n)
        return RMI_ERR_NOSPACE;
    for (unsigned i = 0; i < MD_SETS && found < n; i++)
        if (!md_sets[i].b.token)
            at[found++] = i;
    if (found < n)
        return RMI_ERR_NOSPACE;
    for (unsigned i = 0; i < n; i++) {
        ls[i] = md_layout_find(v, q->item[i].resource);
        if (!ls[i])
            return RMI_ERR_NOENT;
        handles[i] = ls[i]->b.native;
        for (unsigned k = 0; k < MD_KINDS; k++)
            need[k] += ls[i]->kind[k];
    }
    for (unsigned k = 0; k < MD_KINDS; k++)
        if (need[k] > pool->max[k] - pool->used[k])
            return RMI_ERR_NOSPACE;
    struct mesa_dc *d = mesa_dc_new();
    if (!d)
        return RMI_ERR_NOMEM;
    VkDescriptorSetAllocateInfo ai = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
                                      .descriptorPool = pool->b.native,
                                      .descriptorSetCount = n};
    uint32_t layouts = mesa_dc_in(d, handles, n * 8), info = mesa_dc_in(d, &ai, sizeof(ai)),
             res = mesa_dc_out(d, n * 8);
    mesa_dc_fix(d, info + offsetof(VkDescriptorSetAllocateInfo, pSetLayouts), layouts);
    if (mesa_dc_call(d, "vkAllocateDescriptorSets", 3, (uint64_t[]){v->device, info, res}, 6, 0) < 0) {
        mesa_dc_free(d);
        return RMI_ERR_NOMEM;
    }
    memset(handles, 0, sizeof(handles));
    int r = run(d, true, handles, n * 8, uncertain);
    if (r)
        return r;
    for (unsigned i = 0; i < n; i++)
        if (!handles[i]) {
            *uncertain = true;
            return RMI_ERR_IO;
        }
    for (unsigned i = 0; i < n; i++) {
        struct md_set *s = md_sets + at[i];
        s->b = basis(v, handles[i]);
        s->layout = ls[i]->b.token;
        s->pool = pool->b.token;
        ls[i]->refs++;
        out[i] = s->b.token;
    }
    pool->sets += n;
    for (unsigned k = 0; k < MD_KINDS; k++)
        pool->used[k] += need[k];
    return RMI_OK;
}
static int md_free(const struct gpu_vk_session_view *v, const struct rmi_vk_mixed_request *q, bool *uncertain) {
    unsigned n = q->count;
    if (n > RMI_VK_MIXED_SETS)
        return RMI_ERR_INVAL;
    struct md_pool *p = md_pool_find(v, q->object);
    if (!p)
        return RMI_ERR_NOENT;
    if (!(p->free_flags & VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT))
        return RMI_ERR_INVAL;
    unsigned m = 0;
    struct md_set *sets[RMI_VK_MIXED_SETS];
    uint64_t handles[RMI_VK_MIXED_SETS];
    for (unsigned i = 0; i < n; i++) {
        if (!q->item[i].resource)
            continue;
        struct md_set *s = md_set_find(v, q->item[i].resource);
        if (!s || s->pool != p->b.token)
            return RMI_ERR_NOENT;
        if (s->refs)
            return RMI_ERR_BUSY;
        for (unsigned j = 0; j < m; j++)
            if (sets[j] == s)
                return RMI_ERR_INVAL;
        sets[m] = s;
        handles[m++] = s->b.native;
    }
    if (!m)
        return RMI_OK;
    struct mesa_dc *d = mesa_dc_new();
    if (!d)
        return RMI_ERR_NOMEM;
    uint32_t arr = mesa_dc_in(d, handles, m * 8);
    if (mesa_dc_call(d, "vkFreeDescriptorSets", 4, (uint64_t[]){v->device, p->b.native, m, arr}, 8, 0) < 0) {
        mesa_dc_free(d);
        return RMI_ERR_NOMEM;
    }
    int r = run(d, true, NULL, 0, uncertain);
    if (!r)
        for (unsigned i = 0; i < m; i++)
            md_forget(v, sets[i]);
    return r;
}
static int md_pool_end(const struct gpu_vk_session_view *v, struct md_pool *p, bool reset, bool *uncertain) {
    for (unsigned j = 0; j < MD_SETS; j++)
        if (md_sets[j].pool == p->b.token && md_sets[j].refs)
            return RMI_ERR_BUSY;
    int r;
    if (reset) {
        struct mesa_dc *d = mesa_dc_new();
        if (!d)
            return RMI_ERR_NOMEM;
        if (mesa_dc_call(d, "vkResetDescriptorPool", 3, (uint64_t[]){v->device, p->b.native, 0}, 0, 0) < 0) {
            mesa_dc_free(d);
            return RMI_ERR_NOMEM;
        }
        r = run(d, true, NULL, 0, uncertain);
    } else
        r = destroy("vkDestroyDescriptorPool", v->device, p->b.native, uncertain);
    if (!r) {
        for (unsigned j = 0; j < MD_SETS; j++)
            if (md_sets[j].pool == p->b.token)
                md_forget(v, md_sets + j);
        if (!reset)
            memset(p, 0, sizeof(*p));
    }
    return r;
}
struct md_write_batch {
    struct md_slot *dst[RMI_VK_MIXED_ITEMS], value[RMI_VK_MIXED_ITEMS];
    VkWriteDescriptorSet w[RMI_VK_MIXED_ITEMS];
    VkDescriptorBufferInfo bi[RMI_VK_MIXED_ITEMS];
    VkDescriptorImageInfo im[RMI_VK_MIXED_ITEMS];
};
static int md_write(const struct gpu_vk_session_view *v, const struct rmi_vk_mixed_request *q,
                    bool *uncertain) {
    if (q->count > RMI_VK_MIXED_ITEMS)
        return RMI_ERR_INVAL;
    if (!q->count)
        return RMI_OK;
    VkPhysicalDeviceLimits limits;
    int r = md_limits(v, &limits, uncertain);
    if (r)
        return r;
    struct md_write_batch *batch = kmalloc(sizeof(*batch));
    if (!batch)
        return RMI_ERR_NOMEM;
    memset(batch, 0, sizeof(*batch));
    unsigned held = 0;
    for (unsigned i = 0; i < q->count; i++) {
        const struct rmi_vk_mixed_item *item = q->item + i;
        struct md_set *s = md_set_find(v, item->set);
        if (!s) {
            r = RMI_ERR_NOENT;
            goto done;
        }
        if (s->refs) {
            r = RMI_ERR_BUSY;
            goto done;
        }
        struct md_layout *l = md_layout_find(v, s->layout);
        if (!l) {
            r = RMI_ERR_NOENT;
            goto done;
        }
        unsigned b = 0;
        while (b < l->nb && l->binding[b].binding != item->binding)
            b++;
        if (b == l->nb || item->element >= l->binding[b].count || l->binding[b].type != item->type) {
            r = RMI_ERR_INVAL;
            goto done;
        }
        struct md_slot *dst = s->slot + l->binding[b].first + item->element;
        for (unsigned j = 0; j < i; j++)
            if (batch->dst[j] == dst) {
                r = RMI_ERR_INVAL;
                goto done;
            }
        batch->dst[i] = dst;
        batch->value[i] = (struct md_slot){.type = item->type,
                                           .resource = item->resource,
                                           .sampler = item->sampler,
                                           .image_layout = item->image_layout,
                                           .offset = item->offset};
        batch->w[i] = (VkWriteDescriptorSet){.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                                             .dstSet = s->b.native,
                                             .dstBinding = item->binding,
                                             .dstArrayElement = item->element,
                                             .descriptorCount = 1,
                                             .descriptorType = item->type};
        if (item->type == VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER) {
            uint64_t view = 0, sampler = 0;
            r = gpu_vk_resource_sample_ref_locked(v, item->resource, item->sampler, item->image_layout, &view,
                                                  &sampler);
            if (r)
                goto done;
            batch->im[i] = (VkDescriptorImageInfo){
                .sampler = sampler, .imageView = view, .imageLayout = item->image_layout};
        } else {
            bool storage = item->type == VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            if (storage && !v->robust_buffer_access) {
                r = RMI_ERR_NOIMPL;
                goto done;
            }
            uint64_t align =
                storage ? limits.minStorageBufferOffsetAlignment : limits.minUniformBufferOffsetAlignment;
            uint64_t max = storage ? limits.maxStorageBufferRange : limits.maxUniformBufferRange;
            if (!align || (align & (align - 1)) || !max) {
                r = RMI_ERR_IO;
                *uncertain = true;
                goto done;
            }
            if (item->offset % align) {
                r = RMI_ERR_INVAL;
                goto done;
            }
            uint64_t native = 0, len = 0;
            r = gpu_vk_resource_descriptor_buffer_ref_locked(v, item->resource,
                                                             storage ? VK_BUFFER_USAGE_STORAGE_BUFFER_BIT
                                                                     : VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
                                                             item->offset, item->range, max, &len, &native);
            if (r)
                goto done;
            batch->bi[i] = (VkDescriptorBufferInfo){.buffer = native, .offset = item->offset, .range = len};
            batch->value[i].range = len;
        }
        held++;
    }
    struct mesa_dc *d = mesa_dc_new();
    if (!d) {
        r = RMI_ERR_NOMEM;
        goto done;
    }
    uint32_t w = mesa_dc_in(d, batch->w, q->count * sizeof(batch->w[0])),
             bi = mesa_dc_in(d, batch->bi, q->count * sizeof(batch->bi[0])),
             im = mesa_dc_in(d, batch->im, q->count * sizeof(batch->im[0]));
    for (unsigned i = 0; i < q->count; i++) {
        bool is_image = batch->value[i].type == VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        mesa_dc_fix(d,
                    w + i * sizeof(VkWriteDescriptorSet) +
                        (is_image ? offsetof(VkWriteDescriptorSet, pImageInfo)
                                  : offsetof(VkWriteDescriptorSet, pBufferInfo)),
                    is_image ? im + i * sizeof(VkDescriptorImageInfo)
                             : bi + i * sizeof(VkDescriptorBufferInfo));
    }
    if (mesa_dc_call(d, "vkUpdateDescriptorSets", 5, (uint64_t[]){v->device, q->count, w, 0, 0}, 4, 0) < 0) {
        mesa_dc_free(d);
        r = RMI_ERR_NOMEM;
        goto done;
    }
    r = run(d, false, NULL, 0, uncertain);
    if (!r) {
        for (unsigned i = 0; i < q->count; i++) {
            md_unref_slot(v, batch->dst[i]);
            *batch->dst[i] = batch->value[i];
        }
        held = 0;
    }
done:
    while (held)
        md_unref_slot(v, batch->value + --held);
    kfree(batch);
    return r;
}
static int md_pipe_create(const struct gpu_vk_session_view *v, const struct rmi_vk_mixed_request *q,
                          int64_t *out, bool *uncertain) {
    if (q->count > RMI_VK_MIXED_SETS || q->ranges > 2 || q->flags)
        return RMI_ERR_NOIMPL;
    unsigned at = 0;
    while (at < MD_PIPE_LAYOUTS && md_pipes[at].b.token)
        at++;
    if (at == MD_PIPE_LAYOUTS || serial == INT64_MAX)
        return RMI_ERR_NOSPACE;
    VkPhysicalDeviceLimits limits;
    int rc = md_limits(v, &limits, uncertain);
    if (rc)
        return rc;
    if (q->count > limits.maxBoundDescriptorSets)
        return RMI_ERR_NOIMPL;
    uint32_t total[MD_KINDS] = {0}, stage[2][MD_KINDS] = {{0}},
             stagebits[2] = {VK_SHADER_STAGE_VERTEX_BIT, VK_SHADER_STAGE_FRAGMENT_BIT};
    uint64_t handles[RMI_VK_MIXED_SETS];
    struct md_layout *ls[RMI_VK_MIXED_SETS];
    struct md_pipe pipe = {.count = q->count, .ranges = q->ranges};
    for (unsigned i = 0; i < q->count; i++) {
        struct md_layout *l = md_layout_find(v, q->item[i].resource);
        if (!l)
            return RMI_ERR_NOENT;
        ls[i] = l;
        handles[i] = l->b.native;
        pipe.layout[i] = l->b.token;
        for (unsigned j = 0; j < l->nb; j++) {
            const struct md_binding *b = l->binding + j;
            int k = md_kind(b->type);
            if (k < 0)
                return RMI_ERR_INVAL;
            total[k] += b->count;
            for (unsigned s = 0; s < 2; s++)
                if (b->stages & stagebits[s])
                    stage[s][k] += b->count;
        }
    }
    if (total[0] > limits.maxDescriptorSetUniformBuffers || total[1] > limits.maxDescriptorSetStorageBuffers ||
        total[2] > limits.maxDescriptorSetSampledImages || total[2] > limits.maxDescriptorSetSamplers)
        return RMI_ERR_NOIMPL;
    for (unsigned s = 0; s < 2; s++)
        if (stage[s][0] > limits.maxPerStageDescriptorUniformBuffers ||
            stage[s][1] > limits.maxPerStageDescriptorStorageBuffers ||
            stage[s][2] > limits.maxPerStageDescriptorSampledImages ||
            stage[s][2] > limits.maxPerStageDescriptorSamplers ||
            stage[s][0] + stage[s][1] + stage[s][2] > limits.maxPerStageResources)
            return RMI_ERR_NOIMPL;
    uint32_t assigned = 0;
    for (unsigned i = 0; i < q->ranges; i++) {
        const struct rmi_vk_mixed_item *a = q->item + q->count + i;
        if (!a->stages || (a->stages & ~MD_STAGES) || (a->stages & assigned) || !a->range || (a->range & 3) ||
            (a->offset & 3) || a->offset > limits.maxPushConstantsSize ||
            a->range > limits.maxPushConstantsSize - a->offset)
            return RMI_ERR_INVAL;
        assigned |= a->stages;
        pipe.push[i] = (VkPushConstantRange){
            .stageFlags = a->stages, .offset = (uint32_t)a->offset, .size = (uint32_t)a->range};
    }
    VkPipelineLayoutCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
                                     .setLayoutCount = q->count,
                                     .pushConstantRangeCount = q->ranges};
    struct mesa_dc *d = mesa_dc_new();
    if (!d)
        return RMI_ERR_NOMEM;
    uint32_t info = mesa_dc_in(d, &ci, sizeof(ci));
    if (q->count) {
        uint32_t b = mesa_dc_in(d, handles, q->count * 8);
        mesa_dc_fix(d, info + offsetof(VkPipelineLayoutCreateInfo, pSetLayouts), b);
    }
    if (q->ranges) {
        uint32_t b = mesa_dc_in(d, pipe.push, q->ranges * sizeof(pipe.push[0]));
        mesa_dc_fix(d, info + offsetof(VkPipelineLayoutCreateInfo, pPushConstantRanges), b);
    }
    uint64_t native = 0;
    rc = md_create_result(d, "vkCreatePipelineLayout", v->device, info, &native, uncertain);
    if (!rc) {
        pipe.b = basis(v, native);
        md_pipes[at] = pipe;
        for (unsigned i = 0; i < pipe.count; i++)
            ls[i]->refs++;
        *out = pipe.b.token;
    }
    return rc;
}
static void md_forget_pipe(const struct gpu_vk_session_view *v, struct md_pipe *p) {
    for (unsigned i = 0; i < p->count; i++) {
        struct md_layout *l = md_layout_find(v, p->layout[i]);
        if (l && l->refs)
            l->refs--;
    }
    memset(p, 0, sizeof(*p));
}
int gpu_vk_mixed_dispatch(int owner, int64_t session, const struct rmi_vk_mixed_request *q, int64_t out[8],
                          unsigned *num) {
    if (!q || !out || !num || q->version != 1 || q->count > RMI_VK_MIXED_ITEMS || q->reserved[0] ||
        q->reserved[1] || q->ranges > RMI_VK_MIXED_ITEMS - q->count)
        return RMI_ERR_INVAL;
    struct gpu_vk_session_view v;
    int r = enter(owner, session, &v);
    if (r)
        return r;
    bool uncertain = false;
    *num = 1;
    out[0] = 0;
    switch (q->op) {
    case RVM_LAYOUT:
        r = md_layout_create(&v, q, out, &uncertain);
        break;
    case RVM_POOL:
        r = md_pool_create(&v, q, out, &uncertain);
        break;
    case RVM_ALLOC:
        r = md_alloc(&v, q, out, &uncertain);
        if (!r)
            *num = q->count;
        break;
    case RVM_FREE:
        r = md_free(&v, q, &uncertain);
        break;
    case RVM_WRITE:
        r = md_write(&v, q, &uncertain);
        break;
    case RVM_PIPE_LAYOUT:
        r = md_pipe_create(&v, q, out, &uncertain);
        break;
    case RVM_DROP_PIPE_LAYOUT: {
        struct md_pipe *p = md_pipe_find(&v, q->object);
        if (!p) {
            r = RMI_ERR_NOENT;
            break;
        }
        if (p->refs) {
            r = RMI_ERR_BUSY;
            break;
        }
        r = destroy("vkDestroyPipelineLayout", v.device, p->b.native, &uncertain);
        if (!r)
            md_forget_pipe(&v, p);
        break;
    }
    case RVM_DROP_LAYOUT: {
        struct md_layout *l = md_layout_find(&v, q->object);
        if (!l) {
            r = RMI_ERR_NOENT;
            break;
        }
        if (l->refs) {
            r = RMI_ERR_BUSY;
            break;
        }
        r = destroy("vkDestroyDescriptorSetLayout", v.device, l->b.native, &uncertain);
        if (!r)
            memset(l, 0, sizeof(*l));
        break;
    }
    case RVM_RESET_POOL:
    case RVM_DROP_POOL: {
        struct md_pool *p = md_pool_find(&v, q->object);
        if (!p) {
            r = RMI_ERR_NOENT;
            break;
        }
        if (q->flags) {
            r = RMI_ERR_INVAL;
            break;
        }
        r = md_pool_end(&v, p, q->op == RVM_RESET_POOL, &uncertain);
        break;
    }
    default:
        r = RMI_ERR_NOIMPL;
        break;
    }
    return leave(r, uncertain);
}
#include "gpu_vk_profile_shaders.inc"
#include "gpu_vk_profile_pipelines.inc"
static bool mixed_drop(int owner, int64_t session, bool host, bool *uncertain) {
    host=md_graphics_drop(owner,session,host,uncertain);
    for (unsigned i = 0; i < MD_PIPE_LAYOUTS; i++) {
        struct md_pipe *p = md_pipes + i;
        if (!p->b.token || p->b.owner != owner || p->b.session != session)
            continue;
        struct gpu_vk_session_view v = {.owner = owner, .session = session, .device = p->b.device};
        if (host && (p->refs || destroy("vkDestroyPipelineLayout", v.device, p->b.native, uncertain)))
            host = false;
        md_forget_pipe(&v, p);
    }
    for (unsigned i = 0; i < MD_POOLS; i++) {
        struct md_pool *p = md_pools + i;
        if (!p->b.token || p->b.owner != owner || p->b.session != session)
            continue;
        struct gpu_vk_session_view v = {.owner = owner, .session = session, .device = p->b.device};
        for (unsigned j = 0; j < MD_SETS; j++)
            if (md_sets[j].pool == p->b.token && md_sets[j].refs)
                host = false;
        if (host && destroy("vkDestroyDescriptorPool", v.device, p->b.native, uncertain))
            host = false;
        for (unsigned j = 0; j < MD_SETS; j++)
            if (md_sets[j].pool == p->b.token)
                md_forget(&v, md_sets + j);
        memset(p, 0, sizeof(*p));
    }
    for (unsigned i = 0; i < MD_LAYOUTS; i++) {
        struct md_layout *l = md_layouts + i;
        if (!l->b.token || l->b.owner != owner || l->b.session != session)
            continue;
        if (host && (l->refs || destroy("vkDestroyDescriptorSetLayout", l->b.device, l->b.native, uncertain)))
            host = false;
        memset(l, 0, sizeof(*l));
    }
    host=md_module_drop(owner,session,host,uncertain);
    return host && !*uncertain;
}

/* Command recording retains exact layout + set objects. The transfer
 * recorder releases them on reset, free or revoke, before descriptor pool
 * cleanup. No native object reference crosses the app boundary. */
int gpu_vk_mixed_pipeline_ref_locked(const struct gpu_vk_session_view *v, int64_t token, uint32_t stages,
                                     uint32_t offset, uint32_t size, bool acquire, uint64_t *native) {
    if (!v || !native)
        return RMI_ERR_INVAL;
    struct md_pipe *p = md_pipe_find(v, token);
    if (!p)
        return RMI_ERR_NOENT;
    if (stages || offset || size) {
        if (!size || !stages || (stages & ~MD_STAGES) || (offset & 3) || (size & 3) ||
            offset > UINT32_MAX - size)
            return RMI_ERR_INVAL;
        for (uint32_t pos = offset; pos < offset + size; pos += 4) {
            uint32_t allowed = 0;
            for (unsigned j = 0; j < p->ranges; j++) {
                const VkPushConstantRange *r = p->push + j;
                if (pos >= r->offset && pos - r->offset < r->size)
                    allowed |= r->stageFlags;
            }
            if (allowed != stages)
                return RMI_ERR_INVAL;
        }
    }
    if (acquire) {
        if (p->refs == UINT32_MAX)
            return RMI_ERR_TOOBIG;
        p->refs++;
    }
    *native = p->b.native;
    return RMI_OK;
}
int gpu_vk_mixed_set_ref_locked(const struct gpu_vk_session_view *v, int64_t pipeline, uint32_t index,
                                int64_t token, bool acquire, uint64_t *native) {
    if (!v || !native)
        return RMI_ERR_INVAL;
    struct md_pipe *p = md_pipe_find(v, pipeline);
    struct md_set *s = md_set_find(v, token);
    if (!p || !s)
        return RMI_ERR_NOENT;
    if (index >= p->count || p->layout[index] != s->layout)
        return RMI_ERR_INVAL;
    struct md_layout *l = md_layout_find(v, s->layout);
    if (!l)
        return RMI_ERR_NOENT;
    for (unsigned i = 0; i < l->slots; i++)
        if (!s->slot[i].resource)
            return RMI_ERR_INVAL;
    if (acquire) {
        if (s->refs == UINT32_MAX)
            return RMI_ERR_TOOBIG;
        s->refs++;
    }
    *native = s->b.native;
    return RMI_OK;
}
void gpu_vk_mixed_pipeline_unref_locked(const struct gpu_vk_session_view *v, int64_t token) {
    struct md_pipe *p = md_pipe_find(v, token);
    if (p && p->refs)
        p->refs--;
}
void gpu_vk_mixed_set_unref_locked(const struct gpu_vk_session_view *v, int64_t token) {
    struct md_set *s = md_set_find(v, token);
    if (s && s->refs)
        s->refs--;
}
