/* SPDX-License-Identifier: MIT */
/* A recorded buffer may be replayed. Keep intent reservations until reset,
 * free, or guarded owner revocation, not just until its first submission.
 * The whole private buffer is frozen; independent disjoint buffers may proceed. */
static bool index_conflict(const struct gpu_vk_session_view *v, int64_t token, bool seeking_write) {
    for (unsigned i = 0; i < POOLS; i++) {
        struct transfer_pool *p = pools + i;
        if (p->owner != v->owner || p->session != v->session || p->device != v->device)
            continue;
        for (unsigned j = 0; j < COMMANDS; j++) {
            struct transfer_command *c = p->commands + j;
            const int64_t *t = seeking_write ? c->frozen : c->writes;
            unsigned n = seeking_write ? c->frozen_n : c->writes_n;
            for (unsigned k = 0; k < n; k++)
                if (t[k] == token)
                    return true;
        }
    }
    return false;
}
static bool index_known(const int64_t *t, unsigned n, int64_t id) {
    while (n--)
        if (t[n] == id)
            return true;
    return false;
}
static int index_write_check(const struct gpu_vk_session_view *v, struct transfer_command *c, int64_t token) {
    if (index_conflict(v, token, true))
        return RMI_ERR_BUSY;
    return c->writes_n < REFS || index_known(c->writes, c->writes_n, token) ? RMI_OK : RMI_ERR_TOOBIG;
}
static void index_write_commit(struct transfer_command *c, int64_t id) {
    if (!index_known(c->writes, c->writes_n, id))
        c->writes[c->writes_n++] = id;
}
static int index_freeze(const struct gpu_vk_session_view *v, struct transfer_command *c, int64_t id,
                        uint32_t usage, uint64_t off, uint64_t bytes, uint64_t *native) {
    if (index_conflict(v, id, false))
        return RMI_ERR_BUSY;
    bool pin = !index_known(c->frozen, c->frozen_n, id);
    if (pin && c->frozen_n == REFS)
        return RMI_ERR_TOOBIG;
    int rc = gpu_vk_resource_buffer_ref_locked(v, id, usage, off, bytes, native);
    if (rc)
        return rc;
    if (pin)
        c->frozen[c->frozen_n++] = id;
    else
        gpu_vk_resource_buffer_unref_locked(v, id);
    return RMI_OK;
}
static void index_unfreeze(const struct gpu_vk_session_view *v, struct transfer_command *c, unsigned before) {
    while (c->frozen_n > before)
        gpu_vk_resource_buffer_unref_locked(v, c->frozen[--c->frozen_n]);
}
