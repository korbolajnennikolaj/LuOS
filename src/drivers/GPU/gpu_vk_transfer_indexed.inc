/* SPDX-License-Identifier: MIT */
static int graph_index_bind(const struct gpu_vk_session_view *v, struct transfer_command *c, const uint64_t *a,
                            bool *unsafe) {
    if (a[3] != VK_INDEX_TYPE_UINT16 && a[3] != VK_INDEX_TYPE_UINT32)
        return RMI_ERR_NOIMPL;
    unsigned width = a[3] == VK_INDEX_TYPE_UINT16 ? 2 : 4;
    int64_t id = (int64_t)a[1];
    if ((a[2] & (width - 1)) || c->refs == REFS)
        return RMI_ERR_INVAL;
    uint64_t native = 0;
    int rc = gpu_vk_resource_buffer_ref_locked(v, id, VK_BUFFER_USAGE_INDEX_BUFFER_BIT, a[2], width, &native);
    if (rc)
        return rc;
    c->pinned[c->refs++] = id;
    rc = simple("vkCmdBindIndexBuffer", 4, (uint64_t[]){c->native, native, a[2], a[3]}, false, unsafe);
    if (!rc) {
        c->g.index = id;
        c->g.index_offset = a[2];
        c->g.index_width = width;
    } else if (!*unsafe)
        gpu_vk_resource_buffer_unref_locked(v, c->pinned[--c->refs]);
    return rc;
}
static int graph_indexed(const struct gpu_vk_session_view *v, struct transfer_command *c, const uint64_t *a,
                         bool is_indirect, bool *unsafe) {
    if (!c->rendering || !c->g.index || !c->g.current)
        return RMI_ERR_INVAL;
    unsigned before = c->frozen_n;
    uint64_t indirect = 0, indirect_off = 0, native = 0;
    VkDrawIndexedIndirectCommand draw = {0};
    int rc = RMI_OK;
    if (is_indirect) {
        if (a[3] != 1 || a[2] % 4 || a[4] % 4 || a[4] < sizeof(draw) || a[4] > UINT32_MAX)
            return RMI_ERR_NOIMPL;
        indirect_off = a[2];
        rc = index_freeze(v, c, (int64_t)a[1], VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT, indirect_off, sizeof(draw),
                          &indirect);
        if (rc)
            return rc;
        rc = gpu_vk_resource_index_read_locked(v, (int64_t)a[1], VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT,
                                               indirect_off, &draw, sizeof(draw), unsafe);
        if (rc)
            goto fail;
        if (draw.firstInstance && !v->indirect_first_instance) {
            rc = RMI_ERR_NOIMPL;
            goto fail;
        }
    } else {
        for (unsigned j = 1; j <= 5; j++)
            if (a[j] > UINT32_MAX) {
                rc = RMI_ERR_INVAL;
                goto fail;
            }
        draw = (VkDrawIndexedIndirectCommand){.indexCount = (uint32_t)a[1],
                                              .instanceCount = (uint32_t)a[2],
                                              .firstIndex = (uint32_t)a[3],
                                              .vertexOffset = (int32_t)(uint32_t)a[4],
                                              .firstInstance = (uint32_t)a[5]};
    }
    if (draw.indexCount > 65536 || draw.instanceCount > 65536 || draw.firstInstance > INT32_MAX ||
        draw.instanceCount > (uint32_t)INT32_MAX - draw.firstInstance ||
        (uint64_t)draw.indexCount * draw.instanceCount > 1048576u - c->indexed_invocations) {
        rc = RMI_ERR_TOOBIG;
        goto fail;
    }
    unsigned width = c->g.index_width;
    uint64_t rel = (uint64_t)draw.firstIndex * width, span = (uint64_t)draw.indexCount * width;
    if (rel > UINT64_MAX - c->g.index_offset) {
        rc = RMI_ERR_INVAL;
        goto fail;
    }
    uint64_t start = c->g.index_offset + rel;
    uint32_t max_vertex = 0, low = UINT32_MAX, high = 0;
    bool hit = false;
    uint32_t block[GPU_VK_RESOURCE_CHUNK / 4];
    if (span) {
        rc = index_freeze(v, c, c->g.index, VK_BUFFER_USAGE_INDEX_BUFFER_BIT, start, span, &native);
        if (rc)
            goto fail;
        /* Range, usage, owner, immutability, native buffer and current lease
         * were checked above. The same section appears in multiple shadow
         * cascades and again in the scene; scan immutable raw bytes once. */
        for (unsigned k = 0; k < c->nranges; ++k) {
            const struct frozen_range *q = c->ranges + k;
            if (q->id == c->g.index && q->start == start && q->count == draw.indexCount && q->width == width) {
                low = q->min; high = q->max; hit = true; break;
            }
        }
        if (!hit) {
            if (draw.indexCount > 262144u - c->g.checked_indices) { rc = RMI_ERR_TOOBIG; goto fail; }
            c->g.checked_indices += draw.indexCount; /* even failed scans consume the CPU budget */
        }
        for (uint64_t pos = 0; !hit && pos < span;) {
            uint32_t bytes = span - pos > sizeof(block) ? sizeof(block) : (uint32_t)(span - pos);
            rc = gpu_vk_resource_index_read_locked(v, c->g.index, VK_BUFFER_USAGE_INDEX_BUFFER_BIT, start + pos,
                                                   block, bytes, unsafe);
            if (rc)
                goto fail;
            const uint8_t *raw = (const uint8_t *)block;
            for (unsigned j = 0; j < bytes; j += width) {
                uint32_t value = 0;
                memcpy(&value, raw + j, width);
                if (value < low) low = value;
                if (value > high) high = value;
            }
            pos += bytes;
        }
        if ((int64_t)low + draw.vertexOffset < 0 || (int64_t)high + draw.vertexOffset > INT32_MAX) {
            rc = RMI_ERR_INVAL; goto fail;
        }
        max_vertex = (uint32_t)((int64_t)high + draw.vertexOffset);
    }
    uint64_t vals[] = {a[0], draw.indexCount, draw.instanceCount, 0, draw.firstInstance};
    rc = graph_draw(v, c, vals, unsafe, &draw, max_vertex, indirect, indirect_off);
    if (!rc) {
        c->indexed_invocations += draw.indexCount * draw.instanceCount;
        if (span && !hit && c->nranges < FROZEN_RANGE_CACHE) {
            c->ranges[c->nranges++] = (struct frozen_range){c->g.index,start,draw.indexCount,width,low,high};
        }
        return RMI_OK;
    }
fail:
    if (!*unsafe)
        index_unfreeze(v, c, before);
    return rc;
}
