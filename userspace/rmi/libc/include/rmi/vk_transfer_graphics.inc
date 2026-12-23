/* SPDX-License-Identifier: MIT */
static VKAPI_ATTR inline void VKAPI_CALL rmi_vk_transfer_CmdBindPipeline(VkCommandBuffer h,
                                                                         VkPipelineBindPoint point,
                                                                         VkPipeline p) {
    rmi_vk_transfer_command_t *c = rmi_vk_transfer_cmd(h);
    if (!c || c->status)
        return;
    if (point != VK_PIPELINE_BIND_POINT_GRAPHICS) {
        c->status = RMI_ERR_NOIMPL;
        return;
    }
    uint64_t a[] = {(uint64_t)c->token, (uintptr_t)p};
    c->status = rmi_vk_transfer_call(c->state, RVT_GRAPH_BIND, a, 2, NULL);
}
static VKAPI_ATTR inline void VKAPI_CALL rmi_vk_transfer_CmdBindVertexBuffers(VkCommandBuffer h, uint32_t first,
                                                                              uint32_t n, const VkBuffer *b,
                                                                              const VkDeviceSize *o) {
    rmi_vk_transfer_command_t *c = rmi_vk_transfer_cmd(h);
    if (!c || c->status)
        return;
    if (first >= 4 || !n || n > 4 - first || !b || !o) {
        c->status = RMI_ERR_INVAL;
        return;
    }
    uint64_t a[11] = {(uint64_t)c->token, first, n};
    for (unsigned j = 0; j < n; j++) {
        a[3 + 2 * j] = (uintptr_t)b[j];
        a[4 + 2 * j] = o[j];
    }
    c->status = rmi_vk_transfer_call(c->state, RVT_GRAPH_VERTEX, a, 3 + 2 * n, NULL);
}
static VKAPI_ATTR inline void VKAPI_CALL rmi_vk_transfer_CmdSetViewport(VkCommandBuffer h, uint32_t first,
                                                                        uint32_t n, const VkViewport *p) {
    rmi_vk_transfer_command_t *c = rmi_vk_transfer_cmd(h);
    if (!c || c->status)
        return;
    if (first || n != 1 || !p) {
        c->status = RMI_ERR_NOIMPL;
        return;
    }
    uint32_t bits[6];
    memcpy(bits, p, sizeof(bits));
    uint64_t a[7] = {(uint64_t)c->token};
    for (unsigned j = 0; j < 6; j++)
        a[1 + j] = bits[j];
    c->status = rmi_vk_transfer_call(c->state, RVT_GRAPH_VIEWPORT, a, 7, NULL);
}
static VKAPI_ATTR inline void VKAPI_CALL rmi_vk_transfer_CmdSetScissor(VkCommandBuffer h, uint32_t first,
                                                                       uint32_t n, const VkRect2D *p) {
    rmi_vk_transfer_command_t *c = rmi_vk_transfer_cmd(h);
    if (!c || c->status)
        return;
    if (first || n != 1 || !p) {
        c->status = RMI_ERR_NOIMPL;
        return;
    }
    uint64_t a[] = {(uint64_t)c->token, (uint32_t)p->offset.x, (uint32_t)p->offset.y, p->extent.width,
                    p->extent.height};
    c->status = rmi_vk_transfer_call(c->state, RVT_GRAPH_SCISSOR, a, 5, NULL);
}
static VKAPI_ATTR inline void VKAPI_CALL rmi_vk_transfer_CmdDraw(VkCommandBuffer h, uint32_t vc, uint32_t ic,
                                                                 uint32_t fv, uint32_t fi) {
    rmi_vk_transfer_command_t *c = rmi_vk_transfer_cmd(h);
    if (!c || c->status)
        return;
    uint64_t a[] = {(uint64_t)c->token, vc, ic, fv, fi};
    c->status = rmi_vk_transfer_call(c->state, RVT_GRAPH_DRAW, a, 5, NULL);
}

static VKAPI_ATTR inline void VKAPI_CALL rmi_vk_transfer_CmdBindIndexBuffer(VkCommandBuffer h, VkBuffer buff,
                                                                            VkDeviceSize off,
                                                                            VkIndexType type) {
    rmi_vk_transfer_command_t *c = rmi_vk_transfer_cmd(h);
    if (!c || c->status)
        return;
    uint64_t a[] = {(uint64_t)c->token, (uintptr_t)buff, off, type};
    c->status = rmi_vk_transfer_call(c->state, RVT_GRAPH_INDEX, a, 4, NULL);
}
static VKAPI_ATTR inline void VKAPI_CALL rmi_vk_transfer_CmdDrawIndexed(VkCommandBuffer h, uint32_t count,
                                                                        uint32_t n, uint32_t first,
                                                                        int32_t base, uint32_t instance) {
    rmi_vk_transfer_command_t *c = rmi_vk_transfer_cmd(h);
    if (!c || c->status)
        return;
    uint64_t a[] = {(uint64_t)c->token, count, n, first, (uint32_t)base, instance};
    c->status = rmi_vk_transfer_call(c->state, RVT_GRAPH_INDEXED, a, 6, NULL);
}
static VKAPI_ATTR inline void VKAPI_CALL rmi_vk_transfer_CmdDrawIndexedIndirect(VkCommandBuffer h,
                                                                                VkBuffer buff, VkDeviceSize off,
                                                                                uint32_t count,
                                                                                uint32_t stride) {
    rmi_vk_transfer_command_t *c = rmi_vk_transfer_cmd(h);
    if (!c || c->status)
        return;
    uint64_t a[] = {(uint64_t)c->token, (uintptr_t)buff, off, count, stride};
    c->status = rmi_vk_transfer_call(c->state, RVT_GRAPH_INDIRECT, a, 5, NULL);
}
