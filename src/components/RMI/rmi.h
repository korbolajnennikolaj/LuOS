// SPDX-License-Identifier: MIT
// Copyright (c) 2026 korbolajnennikolaj

#ifndef LUOS_RMI_H
#define LUOS_RMI_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define RMI_VERSION_STRING "RMI 1.0 (LuOS 0.11.16)"
#define RMI_PROTO_VERSION 1u

#define RMI_NAME_MAX 64
#define RMI_PATH_MAX 256
#define RMI_SIG_MAX 128
#define RMI_MAX_ARGS 16
#define RMI_MAX_RET 8
#define RMI_MAX_BYTES (1u << 20)
#define RMI_MAX_SPACES 64
#define RMI_WAIT_FOREVER 0xFFFFFFFFu

typedef uint64_t rmi_space_t;
typedef uint64_t rmi_principal_t;

typedef enum rmi_space_kind {
    RMI_NAMED = 1,
    RMI_GLOBAL = 2,
    RMI_FILE = 3,
} rmi_space_kind_t;

typedef enum rmi_lang {
    RMI_LANG_NONE = 0,
    RMI_LANG_C = 1,
    RMI_LANG_RUST = 2,
    RMI_LANG_LUA = 3,
    RMI_LANG_PYTHON = 4,
    RMI_LANG_CPP = 5,
} rmi_lang_t;

typedef enum rmi_type {
    RMI_NIL = 0,
    RMI_BOOL = 1,
    RMI_INT = 2,
    RMI_FLOAT = 3,
    RMI_STR = 4,
    RMI_BYTES = 5,
} rmi_type_t;

typedef enum rmi_sym_kind {
    RMI_SYM_FUNC = 1,
    RMI_SYM_VAR = 2,
    RMI_SYM_EVENT = 3,
} rmi_sym_kind_t;

typedef enum rmi_host_kind {
    RMI_HOST_NONE = 0,
    RMI_HOST_KERNEL = 1,
    RMI_HOST_SCRIPT = 2,
    RMI_HOST_BINARY = 3,
} rmi_host_t;

#define RMI_OWNER_READ 0x01
#define RMI_OWNER_WRITE 0x02
#define RMI_PUBLIC_READ 0x04
#define RMI_PUBLIC_WRITE 0x08
#define RMI_ACCESS_PRIVATE (RMI_OWNER_READ | RMI_OWNER_WRITE)
#define RMI_ACCESS_PUBLIC_READ (RMI_ACCESS_PRIVATE | RMI_PUBLIC_READ)
#define RMI_ACCESS_PUBLIC_WRITE (RMI_ACCESS_PRIVATE | RMI_PUBLIC_WRITE)
#define RMI_ACCESS_PUBLIC_RW (RMI_ACCESS_PRIVATE | RMI_PUBLIC_READ | RMI_PUBLIC_WRITE)

#define RMI_SYM_DYNAMIC 0x01
#define RMI_SYM_ASYNC 0x02
#define RMI_SYM_SHARED 0x04
#define RMI_SYM_DIRECT_VIEW 0x10 /* owner opted into durable ring-3 mappings */
#define RMI_SYM_UNDECLARED 0x08

#define RMI_OK 0
#define RMI_ERR_INVAL (-1)
#define RMI_ERR_NOMEM (-2)
#define RMI_ERR_NOENT (-3)
#define RMI_ERR_EXIST (-4)
#define RMI_ERR_ACCESS (-5)
#define RMI_ERR_NOIMPL (-6)
#define RMI_ERR_BUSY (-7)
#define RMI_ERR_IO (-8)
#define RMI_ERR_TOOBIG (-9)
#define RMI_ERR_TIMEOUT (-10)
#define RMI_ERR_CALLBACK (-11)
#define RMI_ERR_NOTLOADED (-12)
#define RMI_ERR_PROTO (-13)
#define RMI_ERR_NOSPACE (-14)
#define RMI_ERR_PERM (-15)
#define RMI_ERR_INTR (-16)
#define RMI_ERR_NOSYS (-17)
#define RMI_ERR_LOOP (-18)
#define RMI_ERR_AGAIN (-19)
#define RMI_ERR_CLOSED (-20)
#define RMI_ERR_XDEV (-21)
#define RMI_ERR_NOTDIR (-22)
#define RMI_ERR_ISDIR (-23)
#define RMI_ERR_NOTEMPTY (-24)
#define RMI_ERR_ROFS (-25)
#define RMI_ERR_NAMETOOLONG (-26)
#define RMI_ERR_BADFD (-27)

typedef struct rmi_value {
    uint8_t type;
    union {
        int64_t i;
        double f;
        const char *s;
        struct {
            const uint8_t *data;
            uint32_t len;
        } b;
    } u;
} rmi_value_t;

typedef int (*rmi_fn_t)(void *ctx, const rmi_value_t *args, int nargs, rmi_value_t *ret, int nret_cap);

typedef void (*rmi_event_fn_t)(void *ctx, const rmi_value_t *args, int nargs);

struct rmi_space_info {
    char name[RMI_NAME_MAX];
    char path[RMI_PATH_MAX];
    char impl[RMI_PATH_MAX];
    int kind;
    int lang;
    int default_access;
    int nsyms;
    int loaded;
    rmi_principal_t owner;
};

struct rmi_sym_info {
    char name[RMI_NAME_MAX];
    char sig[RMI_SIG_MAX];
    int kind;
    int type;
    int access;
    int host;
    int flags;
    int subscribers;
};

void rmi_value_clear(rmi_value_t *v);
int rmi_value_dup(const rmi_value_t *src, rmi_value_t *dst);
void rmi_value_free(rmi_value_t *v);
int rmi_value_set_str(rmi_value_t *v, const char *s);
int rmi_value_set_bytes(rmi_value_t *v, const void *data, uint32_t len);
int rmi_value_type_from_name(const char *name);
const char *rmi_type_name(int type);
int rmi_value_parse(const char *text, rmi_type_t type, rmi_value_t *out);
int rmi_value_format(const rmi_value_t *v, char *buf, size_t cap);
const char *rmi_strerror(int err);
const char *rmi_version(void);

rmi_space_t rmi_import(rmi_space_kind_t kind, const char *name_or_path);
rmi_space_t rmi_import_depth(rmi_space_kind_t kind, const char *name_or_path, int depth);
#define RMI_IMPORT_DEPTH_MAX 8
#define RMI_ACCESS_MASK (RMI_OWNER_READ | RMI_OWNER_WRITE | RMI_PUBLIC_READ | RMI_PUBLIC_WRITE)
int rmi_unload(rmi_space_t sp);
int rmi_list(rmi_space_kind_t kind, rmi_space_t *out, int max);
int rmi_info(rmi_space_t sp, struct rmi_space_info *info);
int rmi_symbols(rmi_space_t sp, struct rmi_sym_info *out, int max);
int rmi_lookup(rmi_space_t sp, const char *name, struct rmi_sym_info *out);
int rmi_load(rmi_space_t sp);
int rmi_errno(void);

int rmi_get(rmi_space_t sp, const char *name, rmi_value_t *out);
int rmi_set(rmi_space_t sp, const char *name, const rmi_value_t *v);
int rmi_var(rmi_space_t sp, const char *name, rmi_type_t type, const rmi_value_t *init, int access);
int rmi_buffer(rmi_space_t sp, const char *name, uint32_t size);
int rmi_access_get(rmi_space_t sp, const char *name);
int rmi_access_set(rmi_space_t sp, const char *name, int access);

int rmi_call(rmi_space_t sp, const char *fn, const rmi_value_t *args, int nargs, rmi_value_t *ret,
             int nret_cap, int *nret);
int rmi_export(rmi_space_t sp, const char *fn, rmi_fn_t impl, void *ctx, const char *sig);
int64_t rmi_call_async(rmi_space_t sp, const char *fn, const rmi_value_t *args, int nargs, rmi_event_fn_t done,
                       void *ctx);
int rmi_future_wait(int64_t future, uint32_t timeout_ms);
int rmi_future_wait_ret(int64_t future, uint32_t timeout_ms, rmi_value_t *ret, int nret_cap, int *nret);
int rmi_future_cancel(int64_t future);

int rmi_subscribe(rmi_space_t sp, const char *event, rmi_event_fn_t cb, void *ctx);
int rmi_unsubscribe(rmi_space_t sp, const char *event, int sub_id);
int rmi_publish(rmi_space_t sp, const char *event, const rmi_value_t *args, int nargs);
int rmi_poll(uint32_t timeout_ms);

int rmi_describe(rmi_space_t sp, char *buf, size_t cap);
rmi_space_t rmi_parse(const char *name, const char *text, const char *base_dir);
rmi_space_t rmi_parse_depth(const char *name, const char *text, const char *base_dir, int depth);
const char *rmi_check(const char *text);
void rmi_arena_reset(void);

rmi_space_t rmi_attach(const char *name);
int rmi_serve(rmi_space_t sp, uint32_t timeout_ms);
int rmi_serve_forever(rmi_space_t sp);
int rmi_map(rmi_space_t sp, const char *name);

void *rmi_buffer_ptr(rmi_space_t sp, const char *name, uint32_t *size_out);
uint64_t rmi_buffer_phys(rmi_space_t sp, const char *name, uint32_t index);

#ifndef RMI_NO_API_OBJECT
struct rmi_api {
    rmi_space_t (*import)(rmi_space_kind_t kind, const char *name_or_path);
    int (*unload)(rmi_space_t sp);
    int (*get)(rmi_space_t sp, const char *name, rmi_value_t *out);
    int (*set)(rmi_space_t sp, const char *name, const rmi_value_t *v);
    int (*call)(rmi_space_t sp, const char *fn, const rmi_value_t *args, int nargs, rmi_value_t *ret, int nret_cap,
                int *nret);
#ifdef __cplusplus
    int (*export_fn)(rmi_space_t sp, const char *fn, rmi_fn_t impl, void *ctx, const char *sig);
#else
    int (*export)(rmi_space_t sp, const char *fn, rmi_fn_t impl, void *ctx, const char *sig);
#endif
    int (*subscribe)(rmi_space_t sp, const char *event, rmi_event_fn_t cb, void *ctx);
    int (*publish)(rmi_space_t sp, const char *event, const rmi_value_t *args, int nargs);
    int (*describe)(rmi_space_t sp, char *buf, size_t cap);
    const char *(*strerror)(int err);
};
extern const struct rmi_api rmi;
#endif

#ifdef __cplusplus
}
#endif

#endif
