/* SPDX-License-Identifier: MIT */
/* Included by gpu_vk_image_resources.inc; uses the same guarded resource
 * namespace, but samplers and views are always resolved in separate tables. */
#define VRES_SAMPLERS 32u
struct vres_sampler {
    int owner;
    int64_t session, token;
    uint64_t device, native;
    uint32_t refs;
    struct gpu_vk_sampler_spec spec;
};
static struct vres_sampler samplers[VRES_SAMPLERS];
static struct vres_sampler *find_sampler(const struct gpu_vk_session_view *v, int64_t t) {
    for (unsigned n = 0; t > 0 && n < VRES_SAMPLERS; n++) {
        struct vres_sampler *s = &samplers[n];
        if (s->token == t && s->owner == v->owner && s->session == v->session && s->device == v->device)
            return s;
    }
    return NULL;
}
int gpu_vk_resource_sampler_create(int owner, int64_t session, const struct gpu_vk_sampler_spec *i,
                                   int64_t *token) {
    if (!i || !token || i->mag > VK_FILTER_LINEAR || i->min > VK_FILTER_LINEAR ||
        i->mip > VK_SAMPLER_MIPMAP_MODE_LINEAR || i->u > VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER ||
        i->v > VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER || i->w > VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER ||
        i->compare > 1 || i->op > VK_COMPARE_OP_ALWAYS || i->border > VK_BORDER_COLOR_INT_OPAQUE_WHITE)
        return RMI_ERR_INVAL;
    /* Vulkan permits negative LOD clamps (Dear ImGui requests -1000..1000).
     * Compare finite IEEE bits in numerical order, including equal signed
     * zeros, without executing floating-point instructions in the kernel.
     * Preserve the actual float arguments when forwarding them to Vulkan. */
    uint32_t lo = i->min_lod, hi = i->max_lod;
    if ((lo & 0x7fffffffu) > 0x447a0000u || (hi & 0x7fffffffu) > 0x447a0000u)
        return RMI_ERR_INVAL; /* Outside +/-VK_LOD_CLAMP_NONE, NaN or infinity. */
    if (!(lo & 0x7fffffffu)) lo = 0;
    if (!(hi & 0x7fffffffu)) hi = 0;
    uint32_t lo_order = (lo >> 31) ? ~lo : lo ^ 0x80000000u;
    uint32_t hi_order = (hi >> 31) ? ~hi : hi ^ 0x80000000u;
    if (lo_order > hi_order)
        return RMI_ERR_INVAL;
    struct gpu_vk_session_view v;
    int r = enter(owner, session, &v);
    if (r)
        return r;
    struct vres_sampler *slot = NULL;
    for (unsigned n = 0; n < VRES_SAMPLERS; n++)
        if (!samplers[n].token) {
            slot = &samplers[n];
            break;
        }
    if (!slot || serial == INT64_MAX)
        return leave(RMI_ERR_NOSPACE, false);
    VkSamplerCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
                              .magFilter = i->mag,
                              .minFilter = i->min,
                              .mipmapMode = i->mip,
                              .addressModeU = i->u,
                              .addressModeV = i->v,
                              .addressModeW = i->w,
                              .compareEnable = i->compare,
                              .compareOp = i->op,
                              .borderColor = i->border};
    memcpy(&ci.minLod, &i->min_lod, 4);
    memcpy(&ci.maxLod, &i->max_lod, 4);
    uint64_t native = 0;
    bool uncertain = false;
    r = create("vkCreateSampler", v.device, &ci, sizeof(ci), &native, &uncertain);
    if (!r) {
        *slot = (struct vres_sampler){
            .owner = owner, .session = session, .token = ++serial, .device = v.device, .native = native,.spec=*i};
        *token = slot->token;
    }
    return leave(r, uncertain);
}
int gpu_vk_resource_sampler_destroy(int owner, int64_t session, int64_t token) {
    struct gpu_vk_session_view v;
    int r = enter(owner, session, &v);
    if (r)
        return r;
    struct vres_sampler *s = find_sampler(&v, token);
    if (!s)
        return leave(RMI_ERR_NOENT, false);
    if (s->refs)
        return leave(RMI_ERR_BUSY, false);
    bool uncertain = false;
    r = simple("vkDestroySampler", 3, (uint64_t[]){v.device, s->native, 0}, false, &uncertain);
    if (!r)
        memset(s, 0, sizeof(*s));
    return leave(r, uncertain);
}
static bool drop_samplers(int owner, int64_t session, bool host, bool *uncertain) {
    for (unsigned n = 0; n < VRES_SAMPLERS; n++) {
        struct vres_sampler *s = &samplers[n];
        if (!s->token || s->owner != owner || s->session != session)
            continue;
        if (host && (s->refs ||
                     simple("vkDestroySampler", 3, (uint64_t[]){s->device, s->native, 0}, false, uncertain)))
            host = false;
        memset(s, 0, sizeof(*s));
    }
    return host;
}
