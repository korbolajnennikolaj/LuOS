/* SPDX-License-Identifier: MIT */
/* Retained objects are deduplicated across binds. Recording is allowed
 * outside the rendering scope, as specified by Vulkan. A successful bind
 * alone does not grant any shader/draw capability. */
static bool cmd_has_token(const int64_t *tokens, unsigned n, int64_t token) {
    for (unsigned i = 0; i < n; i++)
        if (tokens[i] == token)
            return true;
    return false;
}
static int cmd_md_layout(const struct gpu_vk_session_view *v, struct transfer_command *c, int64_t layout,
                         uint32_t stages, uint32_t offset, uint32_t size, uint64_t *native) {
    bool pin = !cmd_has_token(c->md_layout, c->md_layout_count, layout);
    if (pin && c->md_layout_count == REFS)
        return RMI_ERR_TOOBIG;
    int r = gpu_vk_mixed_pipeline_ref_locked(v, layout, stages, offset, size, pin, native);
    if (!r && pin)
        c->md_layout[c->md_layout_count++] = layout;
    return r;
}
static int cmd_md_record(const struct gpu_vk_session_view *v, struct transfer_command *c, const uint64_t *a,
                         unsigned argc, bool bind, bool *unsafe) {
    if (!c || c->phase != T_RECORDING || argc < 5 || !a[1] || a[1] > INT64_MAX)
        return RMI_ERR_INVAL;
    unsigned old_sets = c->md_set_count, old_layout = c->md_layout_count;
    uint64_t native = 0;
    int r = RMI_OK;
    struct mesa_dc *d = NULL;
    if (bind) {
        if (a[2] >= RMI_VK_MIXED_SETS || !a[3] || a[3] > RMI_VK_MIXED_SETS - a[2] || argc != 4 + a[3])
            return RMI_ERR_INVAL;
        r = cmd_md_layout(v, c, (int64_t)a[1], 0, 0, 0, &native);
        if (r)
            return r;
        uint64_t sets[RMI_VK_MIXED_SETS] = {0};
        for (unsigned i = 0; i < a[3]; i++) {
            int64_t t = (int64_t)a[4 + i];
            bool pin = !cmd_has_token(c->md_set, c->md_set_count, t);
            if (pin && c->md_set_count == REFS) {
                r = RMI_ERR_TOOBIG;
                goto fail;
            }
            r = gpu_vk_mixed_set_ref_locked(v, (int64_t)a[1], (uint32_t)a[2] + i, t, pin, sets + i);
            if (r)
                goto fail;
            if (pin)
                c->md_set[c->md_set_count++] = t;
        }
        d = mesa_dc_new();
        if (!d) {
            r = RMI_ERR_NOMEM;
            goto fail;
        }
        uint32_t list = mesa_dc_in(d, sets, (uint32_t)a[3] * 8);
        if (mesa_dc_call(
                d, "vkCmdBindDescriptorSets", 8,
                (uint64_t[]){c->native, VK_PIPELINE_BIND_POINT_GRAPHICS, native, a[2], a[3], list, 0, 0},
                1u << 5, 0) < 0) {
            r = RMI_ERR_NOMEM;
            goto fail;
        }
    } else {
        if (a[2] > UINT32_MAX || a[3] > UINT32_MAX || !a[4] || a[4] > 256 || (a[4] & 3) ||
            argc != 5 + (a[4] + 7) / 8)
            return RMI_ERR_INVAL;
        r = cmd_md_layout(v, c, (int64_t)a[1], (uint32_t)a[2], (uint32_t)a[3], (uint32_t)a[4], &native);
        if (r)
            return r;
        d = mesa_dc_new();
        if (!d) {
            r = RMI_ERR_NOMEM;
            goto fail;
        }
        uint32_t bytes = mesa_dc_in(d, a + 5, (uint32_t)a[4]);
        if (mesa_dc_call(d, "vkCmdPushConstants", 6, (uint64_t[]){c->native, native, a[2], a[3], a[4], bytes},
                         1u << 5, 0) < 0) {
            r = RMI_ERR_NOMEM;
            goto fail;
        }
    }
    r = native_run(d, false, NULL, 0, unsafe);
    d = NULL;
    if(!r){
        if(bind){
            if(c->g.set_layout!=(int64_t)a[1])memset(c->g.sets,0,sizeof(c->g.sets));
            c->g.set_layout=(int64_t)a[1];for(unsigned j=0;j<a[3];j++)c->g.sets[a[2]+j]=(int64_t)a[4+j];
        }else{
            if(c->g.push_layout!=(int64_t)a[1])memset(c->g.initialized,0,sizeof(c->g.initialized));
            c->g.push_layout=(int64_t)a[1];unsigned n=(unsigned)a[4]/4,o=(unsigned)a[3]/4;
            if(o<64&&n<=64-o){uint64_t m=(n==64?UINT64_MAX:((1ull<<n)-1))<<o;
                if(a[2]&VK_SHADER_STAGE_VERTEX_BIT)c->g.initialized[0]|=m;
                if(a[2]&VK_SHADER_STAGE_FRAGMENT_BIT)c->g.initialized[1]|=m;}
        }
    }
    if (!r || *unsafe)
        return r;
fail:
    if (d)
        mesa_dc_free(d);
    while (c->md_set_count > old_sets)
        gpu_vk_mixed_set_unref_locked(v, c->md_set[--c->md_set_count]);
    while (c->md_layout_count > old_layout)
        gpu_vk_mixed_pipeline_unref_locked(v, c->md_layout[--c->md_layout_count]);
    return r;
}
