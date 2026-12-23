/* SPDX-License-Identifier: MIT */
/* Guarded private read for the checked indexed recorder. It may read a
 * retained object, unlike application IO. Shared/mapped backing is excluded. Mixed allocations have nonoverlapping
 * physical granularity pages; read only the verified buffer subrange. The caller must hold an immutable command lease
 * excluding previously recorded and future GPU writes to this buffer. */
int gpu_vk_resource_index_read_locked(const struct gpu_vk_session_view *v, int64_t id, uint32_t usage,
                                      uint64_t off, void *dst, uint32_t n, bool *uncertain) {
    if (!dst || !uncertain || !n || n > GPU_VK_RESOURCE_CHUNK ||
        (usage != VK_BUFFER_USAGE_INDEX_BUFFER_BIT && usage != VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT))
        return RMI_ERR_INVAL;
    struct vres_buffer *b = find_buffer(v, id);
    if (!b || !b->refs || (b->usage & usage) != usage || !range(b->size, off, n))
        return RMI_ERR_INVAL;
    struct vres_memory *m = find_memory(v, b->memory);
    if (!m || m->shared || m->user_proc || b->offset > UINT64_MAX - off ||
        !range(m->size, b->offset + off, n))
        return RMI_ERR_NOIMPL;
    uint8_t *result = kmalloc(n + 8);
    if (!result)
        return RMI_ERR_NOMEM;
    uint64_t addr = 0;
    int r = map(v->device, m->native, m->size, &addr, uncertain);
    if (r) {
        kfree(result);
        return r;
    }
    uint64_t magic = 0xae769ca15b3f2047ull, echo = 0;
    memset(result, 0, n + 8);
    struct mesa_dc *dc = mesa_dc_new();
    if (!dc)
        r = RMI_ERR_NOMEM;
    else {
        uint32_t out = mesa_dc_out(dc, n), in = mesa_dc_in(dc, &magic, 8), mark = mesa_dc_out(dc, 8);
        if (mesa_dc_call(dc, "memcpy", 3, (uint64_t[]){out, addr + b->offset + off, n}, 1, 0) < 0 ||
            mesa_dc_call(dc, "memcpy", 3, (uint64_t[]){mark, in, 8}, 3, 0) < 0) {
            mesa_dc_free(dc);
            r = RMI_ERR_NOMEM;
        } else {
            r = run(dc, false, result, n + 8, uncertain);
            memcpy(&echo, result + n, 8);
            if (!r && magic != echo) {
                r = RMI_ERR_IO;
                *uncertain = true;
            }
        }
    }
    if (!*uncertain) {
        int ur = unmap(v->device, m->native, uncertain);
        if (!r)
            r = ur;
    }
    if (!r)
        memcpy(dst, result, n);
    kfree(result);
    return r;
}
