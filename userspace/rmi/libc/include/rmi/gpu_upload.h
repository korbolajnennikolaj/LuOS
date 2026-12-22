// SPDX-License-Identifier: MIT
#ifndef LUOS_USER_RMI_GPU_UPLOAD_H
#define LUOS_USER_RMI_GPU_UPLOAD_H

#include "rmi.h"

#ifdef __cplusplus
extern "C" {
#endif

#define RMI_GPU_GL_UPLOAD_CHUNK (16u * 1024u)

typedef struct rmi_gpu_upload_result {
    size_t confirmed_bytes; /* contiguous prefix without a reported GL error */
    uint32_t gl_error;     /* first reported error, or 0 */
    int uncertain_chunk;  /* failed chunk may already have modified destination */
} rmi_gpu_upload_result_t;

/* Write into an existing allocated buffer. These helpers use synchronous
 * individual calls with a bounded 16 KiB staging block; no allocation grows
 * with the transfer size. They do not allocate GL storage, bind or map it,
 * promise zero-copy, wait for GPU execution or support texture/PBO layouts.
 *
 * Caller must serialize the RMI/GL context and retain source bytes in owned
 * storage independent of the RMI result arena throughout the operation.
 * For the bound variant the target's binding must remain unchanged.
 * A pre-existing GL error is consumed and causes refusal before writing.
 * On error, already-confirmed prefix is retained and uncertain_chunk flags
 * that the next chunk may or may not have executed (never retried silently).
 * Result is required; return RMI_OK or a negative RMI_ERR_*.
 * The named variant requires actual glNamedBufferSubData support.
 */
int rmi_gpu_gl_buffer_upload(rmi_space_t gpu, int client, uint32_t target,
    uint64_t offset, const void *data, size_t bytes, rmi_gpu_upload_result_t *result);
int rmi_gpu_gl_named_buffer_upload(rmi_space_t gpu, int client, uint32_t buffer,
    uint64_t offset, const void *data, size_t bytes, rmi_gpu_upload_result_t *result);

#ifdef __cplusplus
}
#endif
#endif
