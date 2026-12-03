// SPDX-License-Identifier: MIT
// Copyright (c) 2026 korbolajnennikolaj

#include "components/RMI/rmi_spaces.h"
#include "components/Memory/heap.h"
#include "kernel/programs/programs.h"

#include <stdio.h>
#include <string.h>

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

static const char *arg_str(const rmi_value_t *a, int n, int i, const char *def) {
    if (!a || i >= n || i < 0 || a[i].type != RMI_STR || !a[i].u.s) return def;
    return a[i].u.s;
}

static int svc_count(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    (void)a;
    (void)n;
    return ret_int(ret, cap, (int64_t)services_count);
}

static const char *state_name(int state) {
    switch (state) {
        case SERVICE_STATE_STOPPED: return "stopped";
        case SERVICE_STATE_STARTING: return "starting";
        case SERVICE_STATE_RUNNING: return "running";
        case SERVICE_STATE_NEEDS_RESTART: return "needs_restart";
        case SERVICE_STATE_FAILED: return "failed";
        default: return "unknown";
    }
}

static int svc_list(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    (void)a;
    (void)n;
    char buf[8192];
    size_t o = 0;
    buf[0] = '\0';
    for (int i = 0; i < services_count && o + 256 < sizeof(buf); i++) {
        service_t *s = services_list[i];
        if (!s) continue;
        int w = snprintf(buf + o, sizeof(buf) - o, "name=%s id=%u state=%s prio=%u restarts=%u\n", s->name, s->id,
                         state_name(s->state), s->priority, s->restart_count);
        if (w > 0) o += (size_t)w;
    }
    return ret_str(ret, cap, buf);
}

static int svc_state(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    const char *name = arg_str(a, n, 0, NULL);
    if (!name) return RMI_ERR_INVAL;
    service_t *s = get_service_by_name(name);
    if (!s) return RMI_ERR_NOENT;
    char line[256];
    snprintf(line, sizeof(line), "name=%s id=%u state=%s prio=%u restarts=%u", s->name, s->id, state_name(s->state),
             s->priority, s->restart_count);
    return ret_str(ret, cap, line);
}

static int svc_start(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    const char *name = arg_str(a, n, 0, NULL);
    if (!name) return RMI_ERR_INVAL;
    service_t *s = get_service_by_name(name);
    if (!s) return RMI_ERR_NOENT;
    return service_request_start(s->id) ? RMI_ERR_IO : ret_int(ret, cap, 0);
}

static int svc_stop(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    const char *name = arg_str(a, n, 0, NULL);
    if (!name) return RMI_ERR_INVAL;
    service_t *s = get_service_by_name(name);
    if (!s) return RMI_ERR_NOENT;
    return service_request_stop(s->id) ? RMI_ERR_IO : ret_int(ret, cap, 0);
}

static int svc_restart(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    const char *name = arg_str(a, n, 0, NULL);
    if (!name) return RMI_ERR_INVAL;
    service_t *s = get_service_by_name(name);
    if (!s) return RMI_ERR_NOENT;
    return service_request_restart(s->id) ? RMI_ERR_IO : ret_int(ret, cap, 0);
}

static const struct rmi_sym_def service_syms[] = {
    RMI_VAR_GETTER("count", RMI_INT, RMI_ACCESS_PUBLIC_READ, svc_count, NULL),
    RMI_FUNC_DEF("list", RMI_ACCESS_PUBLIC_READ, svc_list, NULL, "() -> str"),
    RMI_FUNC_DEF("state", RMI_ACCESS_PUBLIC_READ, svc_state, NULL, "(name:str) -> str"),
    RMI_FUNC_DEF("start", RMI_ACCESS_PUBLIC_RW, svc_start, NULL, "(name:str) -> int"),
    RMI_FUNC_DEF("stop", RMI_ACCESS_PRIVATE, svc_stop, NULL, "(name:str) -> int"),
    RMI_FUNC_DEF("restart", RMI_ACCESS_PRIVATE, svc_restart, NULL, "(name:str) -> int"),
    RMI_SYM_LAST,
};

RMI_SPACE_REGISTER(service, "service manager", RMI_ACCESS_PUBLIC_READ, service_syms);
