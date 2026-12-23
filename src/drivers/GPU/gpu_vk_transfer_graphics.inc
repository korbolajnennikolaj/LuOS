/* SPDX-License-Identifier: MIT */
/* All dispatch and resource operations below run under the entered Vulkan
 * session guard. None accept a native host handle or client pointer. */
static int graph_bind(const struct gpu_vk_session_view *v, struct transfer_command *c, int64_t id,
                      bool *unsafe) {
    bool pin = !cmd_has_token(c->graphics, c->graphics_count, id);
    if (pin && c->graphics_count == REFS)
        return RMI_ERR_TOOBIG;
    uint64_t h = 0;
    uint32_t topology = 0;
    int r = gpu_vk_profile_pipeline_ref_locked(v, id, pin, &h, &topology);
    if (r)
        return r;
    if (pin)
        c->graphics[c->graphics_count++] = id;
    r = simple("vkCmdBindPipeline", 3, (uint64_t[]){c->native, VK_PIPELINE_BIND_POINT_GRAPHICS, h}, false,
               unsafe);
    if (!r) {
        c->g.current = id;
        c->g.topology = topology;
    } else if (pin && !*unsafe) {
        c->graphics_count--;
        gpu_vk_profile_pipeline_unref_locked(v, id);
    }
    return r;
}
static int graph_vertex(const struct gpu_vk_session_view *v, struct transfer_command *c, const uint64_t *a,
                        unsigned n, bool *unsafe) {
    if (n < 5 || a[1] >= 4 || !a[2] || a[2] > 4 - a[1] || n != 3 + 2 * a[2] || c->refs + a[2] > REFS)
        return RMI_ERR_INVAL;
    unsigned start = c->refs;
    int r = 0;
    uint64_t native[4], offset[4];
    for (unsigned j = 0; j < a[2]; j++) {
        int64_t id = (int64_t)a[3 + 2 * j];
        offset[j] = a[4 + 2 * j];
        if ((offset[j] & 3) || !id) {
            r = RMI_ERR_INVAL;
            goto fail;
        }
        r = gpu_vk_resource_buffer_ref_locked(v, id, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, offset[j], 1,
                                              native + j);
        if (r)
            goto fail;
        c->pinned[c->refs++] = id;
    }
    struct mesa_dc *d = mesa_dc_new();
    if (!d) {
        r = RMI_ERR_NOMEM;
        goto fail;
    }
    uint32_t b = mesa_dc_in(d, native, (uint32_t)a[2] * 8), o = mesa_dc_in(d, offset, (uint32_t)a[2] * 8);
    if (mesa_dc_call(d, "vkCmdBindVertexBuffers", 5, (uint64_t[]){c->native, a[1], a[2], b, o}, 24, 0) < 0) {
        mesa_dc_free(d);
        r = RMI_ERR_NOMEM;
        goto fail;
    }
    r = native_run(d, false, NULL, 0, unsafe);
    if (r)
        goto fail;
    for (unsigned j = 0; j < a[2]; j++) {
        c->g.vb[a[1] + j] = (int64_t)a[3 + 2 * j];
        c->g.off[a[1] + j] = offset[j];
    }
    return RMI_OK;
fail:
    if (!*unsafe)
        while (c->refs > start)
            gpu_vk_resource_buffer_unref_locked(v, c->pinned[--c->refs]);
    return r;
}
/* Accept bounded integral viewport extents and normal (0..1) depth only.
 * Validate IEEE754 bit encodings without touching kernel FPU state. */
static uint32_t graph_float_size(uint64_t f) {
    if (f < 0x3f800000u || f > 0x46800000u)
        return 0;
    unsigned exp = (unsigned)(f >> 23) - 127, shift = 23 - exp;
    uint32_t m = 0x800000u | ((uint32_t)f & 0x7fffffu);
    return (m & ((1u << shift) - 1)) ? 0 : m >> shift;
}
static int graph_viewport(struct transfer_command *c, const uint64_t *a, bool vp, bool *unsafe) {
    uint32_t x = 0, y = 0, w = 0, h = 0, bits[6] = {0};
    VkRect2D rect = {0};
    uint32_t size;
    const void *data;
    if (vp) {
        /* A standard Y-flipped Vulkan 1.1+ viewport covers exactly the
         * same [0,width) x [0,height) framebuffer rectangle: y=height,
         * height=-height. Keep the rectangle checks and forward the native
         * sign; the front-face convention must not be changed in the SDK. */
        const bool flip = (a[4] & 0x80000000ULL) != 0;
        const uint64_t magnitude = flip ? (a[4] ^ 0x80000000ULL) : a[4];
        if (a[1] || a[2] != (flip ? magnitude : 0) || a[5] || a[6] != 0x3f800000u ||
            !(w = graph_float_size(a[3])) || !(h = graph_float_size(magnitude)))
            return RMI_ERR_NOIMPL;
        for (unsigned j = 0; j < 6; j++)
            bits[j] = (uint32_t)a[1 + j];
        size = sizeof(bits);
        data = bits;
    } else {
        if (a[1] > 16384 || a[2] > 16384 || a[3] > 16384 - a[1] || a[4] > 16384 - a[2])
            return RMI_ERR_INVAL;
        x = (uint32_t)a[1];
        y = (uint32_t)a[2];
        w = (uint32_t)a[3];
        h = (uint32_t)a[4];
        rect = (VkRect2D){{(int32_t)x, (int32_t)y}, {w, h}};
        size = sizeof(rect);
        data = &rect;
    }
    struct mesa_dc *d = mesa_dc_new();
    if (!d)
        return RMI_ERR_NOMEM;
    uint32_t at = mesa_dc_in(d, data, size);
    if (mesa_dc_call(d, vp ? "vkCmdSetViewport" : "vkCmdSetScissor", 4, (uint64_t[]){c->native, 0, 1, at}, 8,
                     0) < 0) {
        mesa_dc_free(d);
        return RMI_ERR_NOMEM;
    }
    int r = native_run(d, false, NULL, 0, unsafe);
    if (!r) {
        if (vp) {
            c->g.vw = w;
            c->g.vh = h;
        } else {
            c->g.scissor = true;
            c->g.sx = x;
            c->g.sy = y;
            c->g.sw = w;
            c->g.sh = h;
        }
    }
    return r;
}
static int graph_draw(const struct gpu_vk_session_view *v, struct transfer_command *c, const uint64_t *a,
                      bool *unsafe, const VkDrawIndexedIndirectCommand *indexed, uint32_t max_vertex,
                      uint64_t indirect, uint64_t indirect_offset) {
    if (c->g.draws >= 4096)
        return RMI_ERR_TOOBIG;
    if (!c->rendering || !c->g.current || !c->g.scope || !c->g.vw || !c->g.vh || !c->g.scissor)
        return RMI_ERR_INVAL;
    if (a[1] > 65536 || a[2] > 65536 || a[3] > INT32_MAX || a[4] > INT32_MAX || a[1] > INT32_MAX - a[3] ||
        a[2] > INT32_MAX - a[4])
        return RMI_ERR_TOOBIG;
    if (c->g.vw > c->g.rx + c->g.rw || c->g.vh > c->g.ry + c->g.rh || c->g.sx < c->g.rx || c->g.sy < c->g.ry ||
        c->g.sx + c->g.sw > c->g.rx + c->g.rw || c->g.sy + c->g.sh > c->g.ry + c->g.rh)
        return RMI_ERR_INVAL;
    /* Vertex shader invocation and potential per-pixel coverage are distinct
     * budgets. Only complete primitives can cover samples. The topology
     * comes from the admitted bound pipeline, never from a draw operand. */
    uint64_t vertices = a[1] * a[2], per_instance;
    switch (c->g.topology) {
    case VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST: per_instance = a[1] / 3; break;
    case VK_PRIMITIVE_TOPOLOGY_LINE_LIST: per_instance = a[1] / 2; break;
    case VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP: per_instance = a[1] > 2 ? a[1] - 2 : 0; break;
    default: return RMI_ERR_NOIMPL;
    }
    uint64_t primitives = per_instance * a[2], area = (uint64_t)c->g.sw * c->g.sh,
             work = primitives * (area ? area : 1);
    if (vertices > 262144 || work > 268435456ull - c->g.work)
        return RMI_ERR_TOOBIG;
    struct gpu_vk_draw_interface d;
    int r = gpu_vk_profile_draw_interface_locked(v, c->g.current, c->g.set_layout, c->g.sets, &d, unsafe);
    if (r)
        return r;
    if (d.colors != c->g.colors || d.depth != c->g.depth || memcmp(d.color, c->g.fmt, d.colors * 4))
        return RMI_ERR_INVAL;
    for (unsigned j = 0; j < 2; j++)
        if (d.push[j]) {
            unsigned words = (d.push[j] + 3) / 4;
            uint64_t mask = words == 64 ? UINT64_MAX : ((1ull << words) - 1);
            if (c->g.push_layout != d.layout || (c->g.initialized[j] & mask) != mask)
                return RMI_ERR_INVAL;
        }
    for (unsigned j = 0; j < 4; j++)
        if (d.footprint[j]) {
            if (!c->g.vb[j])
                return RMI_ERR_INVAL;
            uint64_t last = d.rate[j] ? (a[4] + (a[2] ? a[2] - 1 : 0))
                                      : (indexed ? max_vertex : (a[3] + (a[1] ? a[1] - 1 : 0)));
            uint64_t size = last * d.stride[j] + d.footprint[j], native = 0;
            r = gpu_vk_resource_buffer_ref_locked(v, c->g.vb[j], VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, c->g.off[j],
                                                  size, &native);
            if (r)
                return r;
            gpu_vk_resource_buffer_unref_locked(v, c->g.vb[j]);
        }
    unsigned before = c->images;
    for (unsigned j = 0; j < d.samples; j++) {
        for (unsigned k = 0; k < c->g.attached; k++)
            if (d.sample[j].image == c->g.image[k]) {
                r = RMI_ERR_INVAL;
                goto fail;
            }
        struct gpu_vk_image_state st;
        struct cmd_image *im = cmd_image_get(v, c, d.sample[j].image, &st, &r);
        if (!im)
            goto fail;
        if (im->after != d.sample[j].layout) {
            r = RMI_ERR_INVAL;
            goto fail;
        }
    }
    if (indirect)
        r = simple("vkCmdDrawIndexedIndirect", 5,
                   (uint64_t[]){c->native, indirect, indirect_offset, 1, sizeof(VkDrawIndexedIndirectCommand)},
                   false, unsafe);
    else if (indexed)
        r = simple("vkCmdDrawIndexed", 6,
                   (uint64_t[]){c->native, indexed->indexCount, indexed->instanceCount, indexed->firstIndex,
                                (uint32_t)indexed->vertexOffset, indexed->firstInstance},
                   false, unsafe);
    else
        r = simple("vkCmdDraw", 5, (uint64_t[]){c->native, a[1], a[2], a[3], a[4]}, false, unsafe);
    if (!r) {
        c->g.work += work;
        c->g.draws++;
        return RMI_OK;
    }
fail:
    if (!*unsafe)
        while (c->images > before)
            gpu_vk_resource_image_unref_locked(v, c->image[--c->images].token);
    return r;
}
