/* SPDX-License-Identifier: MIT */
#include "../../../userspace/rmi/libc/include/rmi/vk_profile_pipeline_wire.h"
#define MD_GRAPHICS 64u
struct md_graphics {
    struct basis b;
    unsigned refs;
    struct rmi_vk_profile_pipeline spec;
    struct luos_shader_info vertex, fragment;
    uint32_t stride[RMI_VK_PROFILE_BINDINGS], footprint[RMI_VK_PROFILE_BINDINGS], rate[RMI_VK_PROFILE_BINDINGS];
};
static struct md_graphics md_graphics[MD_GRAPHICS];
static struct md_graphics *md_graphics_find(const struct gpu_vk_session_view *v, int64_t t) {
    for (unsigned i = 0; i < MD_GRAPHICS; i++)
        if (match(&md_graphics[i].b, v, t))
            return md_graphics + i;
    return NULL;
}
/* Return native interface shape and storage size for bounded vertex fetch. */
static uint32_t vertex_format(uint32_t f, unsigned *bytes) {
    switch (f) {
#define ATTR(fmt, s, n, b)                                                                                     \
    case VK_FORMAT_##fmt:                                                                                      \
        *bytes = b;                                                                                            \
        return (s) | ((n) << 4)
        ATTR(R32_SFLOAT, 1, 1, 4);
        ATTR(R32G32_SFLOAT, 1, 2, 8);
        ATTR(R32G32B32_SFLOAT, 1, 3, 12);
        ATTR(R32G32B32A32_SFLOAT, 1, 4, 16);
        ATTR(R32_SINT, 2, 1, 4);
        ATTR(R32G32_SINT, 2, 2, 8);
        ATTR(R32G32B32_SINT, 2, 3, 12);
        ATTR(R32G32B32A32_SINT, 2, 4, 16);
        ATTR(R32_UINT, 3, 1, 4);
        ATTR(R32G32_UINT, 3, 2, 8);
        ATTR(R16G16_UINT, 3, 2, 4);
        ATTR(R32G32B32_UINT, 3, 3, 12);
        ATTR(R32G32B32A32_UINT, 3, 4, 16);
        ATTR(R8G8B8A8_UNORM, 1, 4, 4);
#undef ATTR
    default:
        *bytes = 0;
        return 0;
    }
}
static bool md_color(uint32_t f, uint32_t *scalar) {
    switch (f) {
    case VK_FORMAT_R8_UNORM:
    case VK_FORMAT_R16_SFLOAT:
    case VK_FORMAT_R32_SFLOAT:
    case VK_FORMAT_R8G8B8A8_UNORM:
    case VK_FORMAT_R8G8B8A8_SRGB:
    case VK_FORMAT_B8G8R8A8_UNORM:
    case VK_FORMAT_B8G8R8A8_SRGB:
    case VK_FORMAT_R16G16B16A16_SFLOAT:
    case VK_FORMAT_R32G32_SFLOAT:
    case VK_FORMAT_R32G32B32A32_SFLOAT:
        *scalar = 1;
        return true;
    case VK_FORMAT_R32_UINT:
        *scalar = 3;
        return true;
    default:
        return false;
    }
}
static bool md_blend_factor(uint32_t f) {
    return f <= VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA && f != VK_BLEND_FACTOR_SRC_ALPHA_SATURATE;
}
static int md_format_feature(const struct gpu_vk_session_view *v, uint32_t format, bool buffer,
                             uint64_t required, bool *uncertain) {
    struct mesa_dc *d = mesa_dc_new();
    if (!d)
        return RMI_ERR_NOMEM;
    if (required >> 32) {
        /* This profile does not enable the pre-1.3 optional format-feature-
         * flags2 extension; unsupported endpoints must not receive its chain. */
        if (v->api_version < 0x00403000u) {
            mesa_dc_free(d);
            return RMI_ERR_NOIMPL;
        }
        /* A comparison sampler needs the 64-bit depth-comparison feature
         * of this particular physical image format (Vulkan 1.3). */
        struct props2 { uint32_t type, pad; uint64_t next; uint32_t flags[3], tail; };
        struct props3 { uint32_t type, pad; uint64_t next, flags[3]; };
        struct props2 p2 = {.type = VK_STRUCTURE_TYPE_FORMAT_PROPERTIES_2};
        struct props3 p3 = {.type = VK_STRUCTURE_TYPE_FORMAT_PROPERTIES_3};
        uint32_t root = mesa_dc_in(d, &p2, sizeof(p2)), ext = mesa_dc_in(d, &p3, sizeof(p3));
        mesa_dc_fix(d, root + offsetof(struct props2, next), ext);
        uint32_t out = mesa_dc_out(d, 8);
        if (mesa_dc_call(d, "vkGetPhysicalDeviceFormatProperties2", 3,
                         (uint64_t[]){v->physical, format, root}, 4, 0) < 0 ||
            mesa_dc_call(d, "memcpy", 3, (uint64_t[]){out, ext + offsetof(struct props3, flags) +
                         (buffer ? 2u : 1u) * 8u, 8}, 3, 0) < 0) {
            mesa_dc_free(d);
            return RMI_ERR_NOMEM;
        }
        uint64_t flags = 0;
        int rc = run(d, false, &flags, sizeof(flags), uncertain);
        return rc ? rc : ((flags & required) == required ? RMI_OK : RMI_ERR_NOIMPL);
    }
    uint32_t props[3] = {0}, at = mesa_dc_out(d, sizeof(props));
    if (mesa_dc_call(d, "vkGetPhysicalDeviceFormatProperties", 3, (uint64_t[]){v->physical, format, at}, 4, 0) <
        0) {
        mesa_dc_free(d);
        return RMI_ERR_NOMEM;
    }
    int rc = run(d, false, props, sizeof(props), uncertain);
    return rc ? rc : ((props[buffer ? 2 : 1] & required) == required ? RMI_OK : RMI_ERR_NOIMPL);
}
static bool md_layout_covers(const struct gpu_vk_session_view *v, const struct md_pipe *p,
                             const struct luos_shader_info *s) {
    if (s->push_bytes) {
        bool covered = false;
        for (unsigned i = 0; i < p->ranges; i++)
            if ((p->push[i].stageFlags & s->stage) && !p->push[i].offset && p->push[i].size >= s->push_bytes)
                covered = true;
        if (!covered)
            return false;
    }
    for (unsigned i = 0; i < s->resources; i++) {
        const struct luos_shader_resource *required = s->resource + i;
        if (required->set >= p->count)
            return false;
        struct md_layout *sl = md_layout_find(v, p->layout[required->set]);
        if (!sl)
            return false;
        unsigned j = 0;
        while (j < sl->nb && sl->binding[j].binding != required->binding)
            j++;
        if (j == sl->nb || sl->binding[j].type != required->type || sl->binding[j].count < 1 ||
            !(sl->binding[j].stages & s->stage))
            return false;
    }
    return true;
}
int gpu_vk_profile_pipeline_create(int owner, int64_t session, const struct rmi_vk_profile_pipeline *w,
                                   int64_t *token) {
    if (!token || !w || (w->version != 1 && w->version != 2) || w->reserved || w->bias_reserved || w->bias_enable>1 ||
        (w->bias_enable && (!w->depth_format || (w->bias_constant&0x7fffffff)>0x41800000u || (w->bias_slope&0x7fffffff)>0x41800000u)) ||
        (!w->bias_enable && (w->bias_constant || w->bias_slope)) || w->attrs > RMI_VK_PROFILE_ATTRS ||
        w->bindings > RMI_VK_PROFILE_BINDINGS || (!w->colors && !w->depth_format) || (!w->fragment && w->colors) || w->colors > RMI_VK_PROFILE_COLORS ||
        w->depth_test > 1 || w->depth_write > 1 || w->depth_compare > VK_COMPARE_OP_ALWAYS ||
        (w->topology != VK_PRIMITIVE_TOPOLOGY_LINE_LIST &&
         w->topology != VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST &&
         w->topology != VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP) ||
        (w->cull & ~VK_CULL_MODE_FRONT_AND_BACK) || w->front > VK_FRONT_FACE_CLOCKWISE)
        return RMI_ERR_INVAL;
    *token = 0;
    struct gpu_vk_session_view v;
    int rc = enter(owner, session, &v);
    if (rc)
        return rc;
    if (!v.dynamic_rendering || !v.robust_buffer_access)
        return leave(RMI_ERR_NOIMPL, false);
    struct md_module *vs = md_module_find(&v, w->vertex), *fs = md_module_find(&v, w->fragment);
    struct md_pipe *pipe = md_pipe_find(&v, w->layout);
    if (!vs || (w->fragment && !fs) || !pipe)
        return leave(RMI_ERR_NOENT, false);
    if (vs->info.stage != VK_SHADER_STAGE_VERTEX_BIT || (fs && fs->info.stage != VK_SHADER_STAGE_FRAGMENT_BIT) ||
        !md_layout_covers(&v, pipe, &vs->info) || (fs && !md_layout_covers(&v, pipe, &fs->info)))
        return leave(RMI_ERR_INVAL, false);
    unsigned at = 0;
    while (at < MD_GRAPHICS && md_graphics[at].b.token)
        at++;
    if (at == MD_GRAPHICS || serial == INT64_MAX)
        return leave(RMI_ERR_NOSPACE, false);
    for (unsigned i = 0; i < LUOS_BOUNDED_IO; i++) {
        if (fs && fs->info.input[i] && fs->info.input[i] != vs->info.output[i])
            return leave(RMI_ERR_INVAL, false);
        if (fs && fs->info.output[i] && i >= w->colors)
            return leave(RMI_ERR_INVAL, false);
    }
    bool uncertain = false;
    VkPhysicalDeviceLimits limits;
    rc = md_limits(&v, &limits, &uncertain);
    if (rc)
        return leave(rc, uncertain);
    if (w->bindings > limits.maxVertexInputBindings || w->attrs > limits.maxVertexInputAttributes ||
        w->colors > limits.maxColorAttachments)
        return leave(RMI_ERR_NOIMPL, false);
    VkVertexInputBindingDescription bind[RMI_VK_PROFILE_BINDINGS] = {0};
    uint32_t bm = 0, am = 0;
    uint32_t stride[RMI_VK_PROFILE_BINDINGS] = {0}, rate[RMI_VK_PROFILE_BINDINGS] = {0},
             end[RMI_VK_PROFILE_BINDINGS] = {0};
    for (unsigned j = 0; j < w->bindings; j++) {
        const struct rmi_vk_profile_binding *b = w->binding + j;
        if (b->binding >= RMI_VK_PROFILE_BINDINGS || b->binding >= limits.maxVertexInputBindings ||
            (bm & (1u << b->binding)) || (b->stride & 3) || b->stride > limits.maxVertexInputBindingStride ||
            b->rate > VK_VERTEX_INPUT_RATE_INSTANCE)
            return leave(RMI_ERR_INVAL, false);
        bm |= 1u << b->binding;
        stride[b->binding] = b->stride;
        rate[b->binding] = b->rate;
        bind[j] =
            (VkVertexInputBindingDescription){.binding = b->binding, .stride = b->stride, .inputRate = b->rate};
    }
    VkVertexInputAttributeDescription attrs[RMI_VK_PROFILE_ATTRS] = {0};
    for (unsigned j = 0; j < w->attrs; j++) {
        const struct rmi_vk_profile_attr *a = w->attr + j;
        unsigned bytes = 0;
        uint32_t sh = vertex_format(a->format, &bytes);
        if (!sh || a->location >= LUOS_BOUNDED_IO || a->location >= limits.maxVertexInputAttributes ||
            (am & (1u << a->location)) || a->binding >= RMI_VK_PROFILE_BINDINGS || !(bm & (1u << a->binding)) ||
            (vs->info.input[a->location] && vs->info.input[a->location] != sh) || (a->offset & 3) ||
            a->offset > limits.maxVertexInputAttributeOffset || a->offset > UINT32_MAX - bytes)
            return leave(RMI_ERR_INVAL, false);
        rc = md_format_feature(&v, a->format, true, VK_FORMAT_FEATURE_VERTEX_BUFFER_BIT, &uncertain);
        if (rc)
            return leave(rc, uncertain);
        am |= 1u << a->location;
        /* Unused vertex attributes are legal. Conservatively charge their
         * bounds too, even when the compiler optimized their input away. */
        if (end[a->binding] < a->offset + bytes)
            end[a->binding] = a->offset + bytes;
        attrs[j] = (VkVertexInputAttributeDescription){
            .location = a->location, .binding = a->binding, .format = a->format, .offset = a->offset};
    }
    for (unsigned i = 0; i < LUOS_BOUNDED_IO; i++)
        if (vs->info.input[i] && !(am & (1u << i)))
            return leave(RMI_ERR_INVAL, false);
    VkPipelineColorBlendAttachmentState blends[RMI_VK_PROFILE_COLORS] = {0};
    uint32_t colors[RMI_VK_PROFILE_COLORS];
    for (unsigned i = 0; i < w->colors; i++) {
        const struct rmi_vk_profile_blend *b = w->blend + i;
        uint32_t scalar = 0;
        if (!md_color(w->color_format[i], &scalar) || b->enable > 1 || (b->mask & ~15) ||
            b->op > VK_BLEND_OP_MAX || b->op_alpha > VK_BLEND_OP_MAX || !md_blend_factor(b->src) ||
            !md_blend_factor(b->dst) || !md_blend_factor(b->src_alpha) || !md_blend_factor(b->dst_alpha) ||
            (fs->info.output[i] && (fs->info.output[i] & 15) != scalar) ||
            (i && memcmp(b, w->blend, sizeof(*b))))
            return leave(RMI_ERR_NOIMPL, false);
        rc = md_format_feature(&v, w->color_format[i], false,
                               VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT |
                                   (b->enable ? VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BLEND_BIT : 0),
                               &uncertain);
        if (rc)
            return leave(rc, uncertain);
        colors[i] = w->color_format[i];
        blends[i] = (VkPipelineColorBlendAttachmentState){.blendEnable = b->enable,
                                                          .srcColorBlendFactor = b->src,
                                                          .dstColorBlendFactor = b->dst,
                                                          .colorBlendOp = b->op,
                                                          .srcAlphaBlendFactor = b->src_alpha,
                                                          .dstAlphaBlendFactor = b->dst_alpha,
                                                          .alphaBlendOp = b->op_alpha,
                                                          .colorWriteMask = b->mask};
    }
    if (w->depth_format) {
        if (w->depth_format != VK_FORMAT_D16_UNORM && w->depth_format != VK_FORMAT_D32_SFLOAT)
            return leave(RMI_ERR_NOIMPL, false);
        rc = md_format_feature(&v, w->depth_format, false, VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT,
                               &uncertain);
        if (rc)
            return leave(rc, uncertain);
    } else if (w->depth_write || w->depth_test)
        return leave(RMI_ERR_INVAL, false);
    VkPipelineShaderStageCreateInfo stages[2] = {{.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                                                  .stage = VK_SHADER_STAGE_VERTEX_BIT,
                                                  .module = vs->b.native},
                                                 {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                                                  .stage = VK_SHADER_STAGE_FRAGMENT_BIT,
                                                  .module = fs?fs->b.native:0}};
    VkPipelineVertexInputStateCreateInfo vi = {.sType =
                                                   VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
                                               .vertexBindingDescriptionCount = w->bindings,
                                               .vertexAttributeDescriptionCount = w->attrs};
    VkPipelineInputAssemblyStateCreateInfo ia = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, .topology = w->topology};
    VkPipelineViewportStateCreateInfo vp = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, .viewportCount = 1, .scissorCount = 1};
    VkPipelineRasterizationStateCreateInfo rs = {.sType =
                                                     VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
                                                 .polygonMode = VK_POLYGON_MODE_FILL,
                                                 .cullMode = w->cull,
                                                 .frontFace = w->front,
                                                 .lineWidth = 1.0f};
    rs.depthBiasEnable=w->bias_enable; memcpy(&rs.depthBiasConstantFactor,&w->bias_constant,4);memcpy(&rs.depthBiasSlopeFactor,&w->bias_slope,4);
    VkPipelineMultisampleStateCreateInfo ms = {.sType =
                                                   VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
                                               .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT};
    VkPipelineDepthStencilStateCreateInfo ds = {.sType =
                                                    VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO,
                                                .depthTestEnable = w->depth_test,
                                                .depthWriteEnable = w->depth_write,
                                                .depthCompareOp = w->depth_compare};
    VkPipelineColorBlendStateCreateInfo cb = {.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
                                              .attachmentCount = w->colors};
    uint32_t dynamic[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dy = {.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
                                           .dynamicStateCount = 2};
    VkPipelineRenderingCreateInfo render = {.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO,
                                            .colorAttachmentCount = w->colors,
                                            .depthAttachmentFormat = w->depth_format};
    VkGraphicsPipelineCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
                                       .stageCount = fs?2u:1u,
                                       .layout = pipe->b.native,
                                       .basePipelineIndex = -1};
    struct mesa_dc *d = mesa_dc_new();
    if (!d)
        return leave(RMI_ERR_NOMEM, false);
    uint32_t info = mesa_dc_in(d, &ci, sizeof(ci));
#define INS(member, type, obj)                                                                                 \
    uint32_t member = mesa_dc_in(d, &obj, sizeof(obj));                                                        \
    mesa_dc_fix(d, info + offsetof(VkGraphicsPipelineCreateInfo, type), member)
    INS(si, pStages, stages);
    INS(vii, pVertexInputState, vi);
    INS(iai, pInputAssemblyState, ia);
    INS(vpi, pViewportState, vp);
    INS(rsi, pRasterizationState, rs);
    INS(msi, pMultisampleState, ms);
    INS(dsi, pDepthStencilState, ds);
    INS(cbi, pColorBlendState, cb);
    INS(dyi, pDynamicState, dy);
    INS(ri, pNext, render);
#undef INS
    uint32_t name = mesa_dc_in(d, "main", 5);
    for (unsigned i = 0; i < ci.stageCount; i++)
        mesa_dc_fix(d, si + i * sizeof(stages[0]) + offsetof(VkPipelineShaderStageCreateInfo, pName), name);
    if (w->bindings) {
        uint32_t b = mesa_dc_in(d, bind, w->bindings * sizeof(bind[0]));
        mesa_dc_fix(d, vii + offsetof(VkPipelineVertexInputStateCreateInfo, pVertexBindingDescriptions), b);
    }
    if (w->attrs) {
        uint32_t a = mesa_dc_in(d, attrs, w->attrs * sizeof(attrs[0]));
        mesa_dc_fix(d, vii + offsetof(VkPipelineVertexInputStateCreateInfo, pVertexAttributeDescriptions), a);
    }
    uint32_t dyn = mesa_dc_in(d, dynamic, sizeof(dynamic));
    if(w->colors){
        uint32_t bs=mesa_dc_in(d,blends,w->colors*sizeof(blends[0])),co=mesa_dc_in(d,colors,w->colors*sizeof(colors[0]));
        mesa_dc_fix(d,cbi+offsetof(VkPipelineColorBlendStateCreateInfo,pAttachments),bs);
        mesa_dc_fix(d,ri+offsetof(VkPipelineRenderingCreateInfo,pColorAttachmentFormats),co);
    }
    mesa_dc_fix(d, dyi + offsetof(VkPipelineDynamicStateCreateInfo, pDynamicStates), dyn);
    uint32_t o = mesa_dc_out(d, 8);
    if (mesa_dc_call(d, "vkCreateGraphicsPipelines", 6, (uint64_t[]){v.device, 0, 1, info, 0, o},
                     (1u << 3) | (1u << 5), 0) < 0) {
        mesa_dc_free(d);
        return leave(RMI_ERR_NOMEM, false);
    }
    uint64_t native = 0;
    rc = run(d, true, &native, 8, &uncertain);
    if (rc)
        return leave(rc, uncertain);
    if (!native)
        return leave(RMI_ERR_IO, true);
    struct md_graphics *g = md_graphics + at;
    g->b = basis(&v, native);
    g->spec = *w;
    g->vertex = vs->info;
    if(fs)g->fragment=fs->info;else memset(&g->fragment,0,sizeof(g->fragment));
    memcpy(g->stride, stride, sizeof(stride));
    memcpy(g->rate, rate, sizeof(rate));
    memcpy(g->footprint, end, sizeof(end));
    pipe->refs++;
    *token = g->b.token;
    return leave(RMI_OK, false);
}
int gpu_vk_profile_pipeline_destroy(int owner, int64_t session, int64_t token) {
    struct gpu_vk_session_view v;
    int rc = enter(owner, session, &v);
    if (rc)
        return rc;
    struct md_graphics *g = md_graphics_find(&v, token);
    if (!g)
        return leave(RMI_ERR_NOENT, false);
    if (g->refs)
        return leave(RMI_ERR_BUSY, false);
    bool uncertain = false;
    rc = destroy("vkDestroyPipeline", v.device, g->b.native, &uncertain);
    if (!rc) {
        gpu_vk_mixed_pipeline_unref_locked(&v, g->spec.layout);
        memset(g, 0, sizeof(*g));
    }
    return leave(rc, uncertain);
}
static bool md_graphics_drop(int owner, int64_t session, bool host, bool *uncertain) {
    for (unsigned i = 0; i < MD_GRAPHICS; i++) {
        struct md_graphics *g = md_graphics + i;
        if (!g->b.token || g->b.owner != owner || g->b.session != session)
            continue;
        struct gpu_vk_session_view v = {.owner = owner, .session = session, .device = g->b.device};
        if (host && (g->refs || destroy("vkDestroyPipeline", g->b.device, g->b.native, uncertain)))
            host = false;
        gpu_vk_mixed_pipeline_unref_locked(&v, g->spec.layout);
        memset(g, 0, sizeof(*g));
    }
    return host;
}
int gpu_vk_profile_pipeline_ref_locked(const struct gpu_vk_session_view *v, int64_t id, bool pin,
                                       uint64_t *native, uint32_t *topology) {
    struct md_graphics *g = md_graphics_find(v, id);
    if (!g || !native || !topology)
        return RMI_ERR_NOENT;
    if (pin) {
        if (g->refs == UINT32_MAX)
            return RMI_ERR_TOOBIG;
        g->refs++;
    }
    *native = g->b.native;
    *topology = g->spec.topology;
    return RMI_OK;
}
void gpu_vk_profile_pipeline_unref_locked(const struct gpu_vk_session_view *v, int64_t id) {
    struct md_graphics *g = md_graphics_find(v, id);
    if (g && g->refs)
        g->refs--;
}
/* Resolve shader resources from immutable reflected metadata and actual held descriptor sets.
 * The command recorder separately verifies tracked image layouts, attachment aliasing and vertex fetch bounds.
 */
int gpu_vk_profile_draw_interface_locked(const struct gpu_vk_session_view *v, int64_t id, int64_t bound_layout,
                                         const int64_t *set, struct gpu_vk_draw_interface *d, bool *uncertain) {
    struct md_graphics *g = md_graphics_find(v, id);
    if (!g || !g->refs || !set || !d)
        return RMI_ERR_NOENT;
    struct md_pipe *p = md_pipe_find(v, g->spec.layout);
    if (!p)
        return RMI_ERR_NOENT;
    memset(d, 0, sizeof(*d));
    d->native = g->b.native;
    d->layout = p->b.token;
    d->colors = g->spec.colors;
    d->depth = g->spec.depth_format;
    memcpy(d->color, g->spec.color_format, sizeof(d->color));
    memcpy(d->stride, g->stride, sizeof(d->stride));
    memcpy(d->rate, g->rate, sizeof(d->rate));
    memcpy(d->footprint, g->footprint, sizeof(d->footprint));
    const struct luos_shader_info *stages[2] = {&g->vertex, &g->fragment};
    for (unsigned k = 0; k < 2; k++) {
        const struct luos_shader_info *sh = stages[k];
        d->push[k] = sh->push_bytes;
        if (sh->resources && p->b.token != bound_layout)
            return RMI_ERR_INVAL;
        for (unsigned j = 0; j < sh->resources; j++) {
            const struct luos_shader_resource *r = sh->resource + j;
            if (r->set >= p->count)
                return RMI_ERR_INVAL;
            struct md_set *ss = md_set_find(v, set[r->set]);
            if (!ss || !ss->refs || ss->layout != p->layout[r->set])
                return RMI_ERR_INVAL;
            struct md_layout *sl = md_layout_find(v, ss->layout);
            if (!sl)
                return RMI_ERR_NOENT;
            unsigned b = 0;
            while (b < sl->nb && sl->binding[b].binding != r->binding)
                b++;
            if (b == sl->nb || sl->binding[b].type != r->type || !(sl->binding[b].stages & sh->stage))
                return RMI_ERR_INVAL;
            const struct md_slot *slot = ss->slot + sl->binding[b].first;
            if (!slot->resource || slot->type != r->type)
                return RMI_ERR_INVAL;
            if (r->type == VK_DESCRIPTOR_TYPE_STORAGE_BUFFER) {
                /* Only read-only, fully initialized trailing arrays admitted
                 * by the canonical shader pass. An empty or partial element
                 * must not reach robust-access index clamping. */
                if (!v->robust_buffer_access || !r->min_size || slot->range < r->min_size ||
                    r->shape > 4096 || r->min_size < r->shape || r->min_size-r->shape > 65536 ||
                    (r->shape && (slot->range-r->min_size) % r->shape))
                    return RMI_ERR_INVAL;
            } else if (r->type == VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER) {
                if (!r->min_size || slot->range < r->min_size)
                    return RMI_ERR_INVAL;
            } else if (r->type == VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER) {
                uint32_t fmt = 0, features = 0;
                int64_t image = 0;
                int rc = gpu_vk_resource_sample_shape_locked(v, slot->resource, slot->sampler, r->shape, &image,
                                                             &fmt, &features);
                if (rc)
                    return rc;
                /* Shape bit 32 is set only on a verified comparison sampler and depth view. */
                uint64_t required = features | ((r->shape & 32u) ? 0x200000000ULL : 0);
                rc = md_format_feature(v, fmt, false, required, uncertain);
                if (rc)
                    return rc;
                unsigned n = d->samples;
                if (n >= 32)
                    return RMI_ERR_TOOBIG;
                d->sample[n].image = image;
                d->sample[n].layout = slot->image_layout;
                d->samples++;
            } else
                return RMI_ERR_NOIMPL;
        }
    }
    return RMI_OK;
}
