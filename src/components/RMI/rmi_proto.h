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
    RMI_OP__MAX
};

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
