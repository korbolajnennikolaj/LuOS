// SPDX-License-Identifier: MIT
// Copyright (c) 2026 korbolajnennikolaj

#include "components/RMI/rmi_spaces.h"
#include "components/Memory/heap.h"
#include "components/logger.h"
#include "kernel/scheduler/spinlock.h"

#include <stdio.h>
#include <string.h>

struct dump_ctx {
    char *buf;
    size_t cap;
    size_t used;
};

static int ret_int(rmi_value_t *ret, int cap, int64_t v) {
    if (cap < 1) return RMI_ERR_TOOBIG;
    rmi_value_clear(&ret[0]);
    ret[0].type = RMI_INT;
    ret[0].u.i = v;
    return 1;
}

static int ret_str(rmi_value_t *ret, int cap, const char *s) {
    if (cap < 1) return RMI_ERR_TOOBIG;
    int r = rmi_value_set_str(&ret[0], s);
    return r == RMI_OK ? 1 : r;
}

static int64_t arg_int(const rmi_value_t *a, int n, int i, int64_t def) {
    if (!a || i >= n || i < 0) return def;
    if (a[i].type == RMI_INT || a[i].type == RMI_BOOL) return a[i].u.i;
    if (a[i].type == RMI_FLOAT) return (int64_t)a[i].u.f;
    return def;
}

static const char *arg_str(const rmi_value_t *a, int n, int i, const char *def) {
    if (!a || i >= n || i < 0 || a[i].type != RMI_STR || !a[i].u.s) return def;
    return a[i].u.s;
}

static struct dump_ctx *g_dump;
static spinlock_t dump_lock = SPINLOCK_INIT;

static void dump_append(const char *message, size_t length) {
    if (!g_dump || !message || !length) return;
    if (g_dump->used + length + 1 >= g_dump->cap) length = g_dump->cap - g_dump->used - 1;
    if (!length) return;
    memcpy(g_dump->buf + g_dump->used, message, length);
    g_dump->used += length;
    g_dump->buf[g_dump->used] = '\0';
}

static int lget_used(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    (void)a;
    (void)n;
    return ret_int(ret, cap, (int64_t)logger_buffer_used());
}

static int lget_messages(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    (void)a;
    (void)n;
    return ret_int(ret, cap, (int64_t)logger_message_count());
}

static int lget_dropped(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    (void)a;
    (void)n;
    return ret_int(ret, cap, (int64_t)logger_dropped_bytes());
}

static int lfn_dump(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    size_t count = (size_t)arg_int(a, n, 0, 64);
    if (count > 1024) count = 1024;
    char *buf = kmalloc(60000);
    if (!buf) return RMI_ERR_NOMEM;
    buf[0] = '\0';
    struct dump_ctx dc = { buf, 60000, 0 };
    uint64_t f = spin_lock_irqsave(&dump_lock);
    g_dump = &dc;
    logger_dump_last_to_text(count, dump_append);
    g_dump = NULL;
    spin_unlock_irqrestore(&dump_lock, f);
    int r = ret_str(ret, cap, buf);
    kfree(buf);
    return r;
}

static int lfn_log(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    const char *level = arg_str(a, n, 0, "info");
    const char *msg = arg_str(a, n, 1, "");
    enum logger_level_t lv;
    if (!logger_level_from_name(level, &lv)) lv = LOGGER_LEVEL_INFO;
    logger_printf(lv, "rmi", "%s", msg);
    return ret_int(ret, cap, 0);
}

static int lfn_set_level(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    int output = (int)arg_int(a, n, 0, 0);
    const char *level = arg_str(a, n, 1, "info");
    enum logger_level_t lv;
    if (output < 0 || output >= LOGGER_OUTPUT_COUNT || !logger_level_from_name(level, &lv)) return RMI_ERR_INVAL;
    logger_set_level((enum logger_output_t)output, lv);
    return ret_int(ret, cap, 0);
}

static int lfn_level_name(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    int level = (int)arg_int(a, n, 0, 0);
    if (level < 0 || level > 3) return RMI_ERR_INVAL;
    return ret_str(ret, cap, logger_level_name((enum logger_level_t)level));
}

static const struct rmi_sym_def logger_syms[] = {
    RMI_VAR_GETTER("buffer_used", RMI_INT, RMI_ACCESS_PUBLIC_READ, lget_used, NULL),
    RMI_VAR_GETTER("messages", RMI_INT, RMI_ACCESS_PUBLIC_READ, lget_messages, NULL),
    RMI_VAR_GETTER("dropped", RMI_INT, RMI_ACCESS_PUBLIC_READ, lget_dropped, NULL),
    RMI_FUNC_DEF("dump", RMI_ACCESS_PUBLIC_READ, lfn_dump, NULL, "(count:int) -> str"),
    RMI_FUNC_DEF("log", RMI_ACCESS_PUBLIC_RW, lfn_log, NULL, "(level:str, message:str) -> int"),
    RMI_FUNC_DEF("set_level", RMI_ACCESS_PUBLIC_RW, lfn_set_level, NULL, "(output:int, level:str) -> int"),
    RMI_FUNC_DEF("level_name", RMI_ACCESS_PUBLIC_READ, lfn_level_name, NULL, "(level:int) -> str"),
    RMI_SYM_LAST,
};

RMI_SPACE_REGISTER(logger, "kernel log buffer", RMI_ACCESS_PUBLIC_READ, logger_syms);
