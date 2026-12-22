// SPDX-License-Identifier: MIT
#include "rmi/gpu_upload.h"
#include <stdlib.h>
#include <string.h>

enum { ARG_INT = 0, ARG_BYTES = 3, CHUNK_HEADER = 32 };

static uint8_t *put_scalar(uint8_t *p, uint64_t x) {
    *p++ = ARG_INT;
    for (unsigned i = 0; i < 8; ++i) *p++ = (uint8_t)(x >> (8u*i));
    return p;
}

static int gl_call(rmi_space_t gpu, int client, const char *name,
                   const void *encoded, uint32_t len, rmi_value_t *ret) {
    rmi_value_t args[] = {
        {.type = RMI_INT, .u.i = client},
        {.type = RMI_STR, .u.s = name},
        {.type = RMI_BYTES, .u.b = {.data = encoded, .len = len}},
    };
    int count = 0;
    int r = rmi_call(gpu, "call_gl", args, 3, ret, 1, &count);
    if (r != RMI_OK) return r;
    if (count != 1 || ret->type != RMI_BYTES || (ret->u.b.len && !ret->u.b.data))
        return RMI_ERR_PROTO;
    return RMI_OK;
}

/* Require an actual scalar response; call_gl_int would silently turn a
 * missing result into zero, which would incorrectly acknowledge writes. */
static int get_error(rmi_space_t gpu, int client, uint32_t *error) {
    rmi_value_t ret = {0};
    int r = gl_call(gpu, client, "glGetError", NULL, 0, &ret);
    if (r == RMI_OK) {
        if (ret.u.b.len != 8) r = RMI_ERR_PROTO;
        else {
            uint64_t code = 0;
            memcpy(&code, ret.u.b.data, sizeof(code));
            if (code > UINT32_MAX) r = RMI_ERR_PROTO;
            else { *error = (uint32_t)code; if (code) r = RMI_ERR_IO; }
        }
    }
    rmi_value_free(&ret);
    return r;
}

static int upload(rmi_space_t gpu, int client, const char *name, uint32_t key,
    uint64_t offset, const void *data, size_t bytes, rmi_gpu_upload_result_t *result) {
    if (!result) return RMI_ERR_INVAL;
    *result = (rmi_gpu_upload_result_t){0};
    if (!gpu || client < 0 || !key || (bytes && !data)) return RMI_ERR_INVAL;
    if (offset > INT64_MAX || bytes > (uint64_t)INT64_MAX - offset ||
        (bytes && (uintptr_t)data > UINTPTR_MAX - (bytes - 1))) return RMI_ERR_TOOBIG;
    if (!bytes) return RMI_OK;

    uint8_t *wire = malloc(CHUNK_HEADER + RMI_GPU_GL_UPLOAD_CHUNK);
    if (!wire) return RMI_ERR_NOMEM;

    int r = get_error(gpu, client, &result->gl_error);
    if (r != RMI_OK) { free(wire); return r; }

    while (result->confirmed_bytes < bytes) {
        size_t pos = result->confirmed_bytes;
        size_t remain = bytes - pos;
        uint32_t n = remain > RMI_GPU_GL_UPLOAD_CHUNK ? RMI_GPU_GL_UPLOAD_CHUNK : (uint32_t)remain;
        uint8_t *p = put_scalar(wire, key);
        p = put_scalar(p, offset + pos);
        p = put_scalar(p, n);
        *p++ = ARG_BYTES;
        for (unsigned i = 0; i < 4; ++i) *p++ = (uint8_t)(n >> (8u*i));
        memcpy(p, (const uint8_t *)data + pos, n);

        rmi_value_t ret = {0};
        result->uncertain_chunk = 1;
        r = gl_call(gpu, client, name, wire, CHUNK_HEADER + n, &ret);
        if (r == RMI_OK && ret.u.b.len != 0) r = RMI_ERR_PROTO;
        rmi_value_free(&ret);
        if (r != RMI_OK) break;
        r = get_error(gpu, client, &result->gl_error);
        if (r != RMI_OK) break;
        result->confirmed_bytes += n;
        result->uncertain_chunk = 0;
    }
    free(wire);
    return r;
}

int rmi_gpu_gl_buffer_upload(rmi_space_t gpu, int client, uint32_t target,
    uint64_t offset, const void *data, size_t bytes, rmi_gpu_upload_result_t *result) {
    return upload(gpu, client, "glBufferSubData", target, offset, data, bytes, result);
}
int rmi_gpu_gl_named_buffer_upload(rmi_space_t gpu, int client, uint32_t buffer,
    uint64_t offset, const void *data, size_t bytes, rmi_gpu_upload_result_t *result) {
    return upload(gpu, client, "glNamedBufferSubData", buffer, offset, data, bytes, result);
}
