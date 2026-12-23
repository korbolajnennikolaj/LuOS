// SPDX-License-Identifier: MIT
// Copyright (c) 2026 korbolajnennikolaj

#ifndef LUOS_RMI_PROTO_H
#define LUOS_RMI_PROTO_H

#include "rmi.h"

#include <stdint.h>

#define RMI_DOORBELL_NR 0x4C554F53ULL

#define RMI_MSG_VERSION 1u
#define RMI_MSG_BUF_MAX (64u * 1024u)
#define RMI_PROTO_NAME_MAX RMI_NAME_MAX
#define RMI_PROTO_PATH_MAX RMI_PATH_MAX

enum rmi_op {
    RMI_OP_INFO = 0,
    RMI_OP_LIST = 1,
    RMI_OP_IMPORT = 2,
    RMI_OP_UNLOAD = 3,
    RMI_OP_LOAD = 4,
    RMI_OP_INFO_SPACE = 5,
    RMI_OP_SYMBOLS = 6,
    RMI_OP_GET = 7,
    RMI_OP_SET = 8,
    RMI_OP_VAR = 9,
    RMI_OP_BUFFER = 10,
    RMI_OP_ACCESS = 11,
    RMI_OP_CALL = 12,
    RMI_OP_CALL_ASYNC = 13,
    RMI_OP_FUTURE_WAIT = 14,
    RMI_OP_EXPORT = 15,
    RMI_OP_ATTACH = 16,
    RMI_OP_DETACH = 17,
    RMI_OP_RECV = 18,
    RMI_OP_REPLY = 19,
    RMI_OP_PUBLISH = 20,
    RMI_OP_SUBSCRIBE = 21,
    RMI_OP_UNSUBSCRIBE = 22,
    RMI_OP_POLL_EVENT = 23,
    RMI_OP_DESCRIBE = 24,
    RMI_OP_PARSE = 25,
    RMI_OP_CHECK = 26,
    RMI_OP_MAP = 27,
    RMI_OP_BUFFER_PTR = 28,
    RMI_OP_VM_MAP = 29,
    RMI_OP_VM_UNMAP = 30,
    RMI_OP_EXIT = 31,
    RMI_OP_SLEEP = 32,
    RMI_OP_YIELD = 33,
    RMI_OP_SCRIPT_ATTACH = 34,
    RMI_OP_SCRIPT_SERVE = 35,
    RMI_OP_FUTURE_CANCEL = 36,
    /* Opt-in raw byte stream operations. Result is returned in the syscall
     * register; the request descriptor is read-only for these operations. */
    RMI_OP_STREAM_CREATE = 37,
    RMI_OP_STREAM_ACCEPT = 38,
    RMI_OP_STREAM_WRITE = 39,
    RMI_OP_STREAM_READ = 40,
    RMI_OP_STREAM_CLOSE = 41,
    RMI_OP_SHARED_VIEW = 48, /* metadata only; returns a full-width scalar */
    RMI_OP_GPU_DMA_VIEW = 49,
    RMI_OP_THREAD_CREATE = 50, /* entry, initial rsp, argument, FS base -> tid */
    RMI_OP_THREAD_EXIT = 51,
    RMI_OP_THREAD_JOIN = 52, /* tid -> original argument; consumes completion */
    RMI_OP_FUTEX_WAIT = 53, /* aligned word, expected; relative timeout_ms (0: forever) */
    RMI_OP_FUTEX_WAKE = 54, /* aligned word, maximum -> number woken */
    RMI_OP_THREAD_TLS = 55,
    RMI_OP_THREAD_SELF = 56,
    RMI_OP_THREAD_CANCEL = 57, /* cooperative request */
    RMI_OP_THREAD_CANCELLED = 58,
    RMI_OP_THREAD_INIT_TLS = 59, /* initial thread only: install private static TLS once */
    RMI_OP__MAX
};

enum rmi_shared_op { RMI_SHARED_CREATE = 0, RMI_SHARED_RO = 1, RMI_SHARED_RW = 2 };
enum rmi_gpu_dma_op { RMI_GPU_DMA_ALLOC=0, RMI_GPU_DMA_MAP, RMI_GPU_DMA_BEGIN, RMI_GPU_DMA_END, RMI_GPU_DMA_RELEASE, RMI_GPU_DMA_SIZE, RMI_GPU_DMA_PITCH };
#define RMI_SHARED_PAGE 4096u

struct rmi_msg {
    uint32_t op;
    uint32_t ver;
    uint64_t space;
    char name[RMI_PROTO_NAME_MAX];
    char path[RMI_PROTO_PATH_MAX];
    uint64_t buf;
    uint32_t buf_len;
    uint32_t buf_cap;
    int32_t status;
    uint32_t timeout_ms;
    uint64_t aux[4];
};

#define RMI_STREAM_CAPACITY (16u * 1024u)
#define RMI_STREAM_READER 1u
#define RMI_STREAM_WRITER 2u
#define RMI_STREAM_ABORT_WRITER 3u

#define RMI_WIRE_HDR 1u
#define RMI_WIRE_LIST_HDR 2u

#ifdef __cplusplus
extern "C" {
#endif

int rmi_wire_size(const rmi_value_t *v, int n);
int rmi_wire_encode(uint8_t *buf, uint32_t cap, const rmi_value_t *v, int n);
int rmi_wire_decode(const uint8_t *buf, uint32_t len, rmi_value_t *v, int max, int *n);

#ifdef __cplusplus
}
#endif

#endif
