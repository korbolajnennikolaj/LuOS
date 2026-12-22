/* SPDX-License-Identifier: MIT */
#ifndef LUOS_USER_RMI_VK_WAIT_H
#define LUOS_USER_RMI_VK_WAIT_H

#include "rmi.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

/* One complete fence array per driver invocation. This bound derives from
 * the 22,976-byte GPU batch payload, minus its eight-byte VK header. */
#define RMI_VK_WAIT_MAX_FENCES 2871u
#define RMI_VK_WAIT_SLICE_NS 1000000000ULL
#define RMI_VK_WAIT_SUCCESS 0
#define RMI_VK_WAIT_TIMEOUT 2

static inline void rmi_vk_wait_write_le(uint8_t *p, uint64_t n, unsigned bytes) {
    for (unsigned i = 0; i < bytes; ++i) p[i] = (uint8_t)(n >> (8u * i));
}

static inline int rmi_vk_wait_now(rmi_space_t time_sp, uint64_t *ns) {
    rmi_value_t ret = {0};
    int r = rmi_get(time_sp, "monotonic_ns", &ret);
    if (r != RMI_OK) return r;
    if (ret.type != RMI_INT) return RMI_ERR_PROTO;
    *ns = (uint64_t)ret.u.i;
    return RMI_OK;
}

/* Returns an RMI status only. On RMI_OK, *vk_result is the native VkResult
 * (including VK_TIMEOUT or VK_ERROR_DEVICE_LOST). On transport failure it
 * is unchanged. The Vulkan device and fences are remote handle values from
 * the same GPU client. No Vulkan loader or header is required. */
static inline int rmi_vk_wait_for_fences(int client, uint64_t device, uint32_t count,
                                       const uint64_t *fences, uint32_t wait_all,
                                       uint64_t timeout_ns, int32_t *vk_result) {
    if (client < 0 || !device || !count || !fences || !vk_result || wait_all > 1) return RMI_ERR_INVAL;
    if (count > RMI_VK_WAIT_MAX_FENCES) return RMI_ERR_TOOBIG;
    rmi_space_t gpu_sp = rmi_import(RMI_NAMED, "gpu");
    if (!gpu_sp) return RMI_ERR_NOENT;
    rmi_space_t time_sp = 0;
    uint64_t start = 0, last = 0;
    const int finite = timeout_ns != UINT64_MAX;
    if (finite && timeout_ns) {
        time_sp = rmi_import(RMI_NAMED, "time");
        if (!time_sp) return RMI_ERR_NOENT;
        int r = rmi_vk_wait_now(time_sp, &start);
        if (r != RMI_OK) return r;
        last = start;
    }

    /* Wire arguments: INT(device), INT(count), BYTES(fences), INT(waitAll), INT(timeout). */
    const uint32_t array_bytes = count * 8u;
    const uint32_t wire_bytes = 41u + array_bytes;
    uint8_t *wire = (uint8_t *)malloc(wire_bytes);
    if (!wire) return RMI_ERR_NOMEM;
    wire[0] = 0; rmi_vk_wait_write_le(wire + 1, device, 8);
    wire[9] = 0; rmi_vk_wait_write_le(wire + 10, count, 8);
    wire[18] = 3; rmi_vk_wait_write_le(wire + 19, array_bytes, 4);
    for (uint32_t i = 0; i < count; ++i) rmi_vk_wait_write_le(wire + 23 + 8u * i, fences[i], 8);
    wire[23 + array_bytes] = 0; rmi_vk_wait_write_le(wire + 24 + array_bytes, wait_all, 8);
    wire[32 + array_bytes] = 0;
    int status = RMI_OK;
    int32_t native = RMI_VK_WAIT_TIMEOUT;
    for (;;) {
        uint64_t remaining = timeout_ns;
        if (finite && timeout_ns) {
            uint64_t now;
            status = rmi_vk_wait_now(time_sp, &now);
            if (status != RMI_OK) break;
            if (now < last) { status = RMI_ERR_IO; break; }
            last = now;
            uint64_t elapsed = now - start;
            remaining = elapsed < timeout_ns ? timeout_ns - elapsed : 0;
        }
        uint64_t slice = remaining < RMI_VK_WAIT_SLICE_NS ? remaining : RMI_VK_WAIT_SLICE_NS;
        rmi_vk_wait_write_le(wire + 33 + array_bytes, slice, 8);
        rmi_value_t args[3] = {0}, ret = {0};
        args[0].type = RMI_INT; args[0].u.i = client;
        args[1].type = RMI_STR; args[1].u.s = "vkWaitForFences";
        args[2].type = RMI_BYTES; args[2].u.b.data = wire; args[2].u.b.len = wire_bytes;
        int nret = 0;
        status = rmi_call(gpu_sp, "call_vk", args, 3, &ret, 1, &nret);
        if (status != RMI_OK) break;
        if (nret != 1 || ret.type != RMI_BYTES || ret.u.b.len != 8 || !ret.u.b.data) {
            status = RMI_ERR_PROTO;
            break;
        }
        uint32_t bits = 0;
        for (unsigned i = 0; i < 4; ++i) bits |= (uint32_t)ret.u.b.data[i] << (8u * i);
        memcpy(&native, &bits, sizeof(native));
        if (native != RMI_VK_WAIT_TIMEOUT || !remaining || timeout_ns == 0) break;
        /* Between slices the RMI call has completed and the Mesa worker is
         * available for other clients. Do not retry transport errors. */
        if (finite) {
            uint64_t now;
            status = rmi_vk_wait_now(time_sp, &now);
            if (status != RMI_OK) break;
            if (now < last) { status = RMI_ERR_IO; break; }
            last = now;
            if (now - start >= timeout_ns) break;
        }
    }
    free(wire);
    if (status == RMI_OK) *vk_result = native;
    return status;
}

#ifdef __cplusplus
}
#endif
#endif
