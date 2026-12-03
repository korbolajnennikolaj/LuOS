// SPDX-License-Identifier: MIT
// Copyright (c) 2026 korbolajnennikolaj

#include "components/RMI/rmi_spaces.h"
#include "components/Memory/heap.h"
#include "kernel/scheduler/scheduler.h"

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

static int64_t arg_int(const rmi_value_t *a, int n, int i, int64_t def) {
    if (!a || i >= n || i < 0) return def;
    if (a[i].type == RMI_INT || a[i].type == RMI_BOOL) return a[i].u.i;
    if (a[i].type == RMI_FLOAT) return (int64_t)a[i].u.f;
    return def;
}

static void count_task(struct task *t, void *ctx) {
    (void)t;
    (*(int64_t *)ctx)++;
}

static int sget_tasks(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    (void)a;
    (void)n;
    int64_t count = 0;
    scheduler_for_each_task(count_task, &count);
    return ret_int(ret, cap, count);
}

static int sget_cores(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    (void)a;
    (void)n;
    return ret_int(ret, cap, (int64_t)scheduler_core_count());
}

static int sget_ticks(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    (void)a;
    (void)n;
    return ret_int(ret, cap, (int64_t)scheduler_ticks());
}

static int sfn_snapshot(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    (void)a;
    (void)n;
    struct sched_task_info *info = kmalloc(sizeof(*info) * 128);
    if (!info) return RMI_ERR_NOMEM;
    int count = scheduler_snapshot(info, 128);
    char *buf = kmalloc(12000);
    if (!buf) {
        kfree(info);
        return RMI_ERR_NOMEM;
    }
    size_t o = 0;
    buf[0] = '\0';
    for (int i = 0; i < count && o + 256 < 12000; i++) {
        int w = snprintf(buf + o, 12000 - o, "tid=%u name=%s state=%d prio=%d core=%d ticks=%llu switches=%llu\n",
                         info[i].tid, info[i].name, info[i].state, info[i].priority, info[i].core,
                         (unsigned long long)info[i].run_ticks, (unsigned long long)info[i].switches);
        if (w > 0) o += (size_t)w;
    }
    int r = ret_str(ret, cap, buf);
    kfree(buf);
    kfree(info);
    return r;
}

static int sfn_core_info(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    int core = (int)arg_int(a, n, 0, 0);
    struct sched_core_info ci;
    memset(&ci, 0, sizeof(ci));
    if (core < 0 || core >= scheduler_core_count() || scheduler_core_info(core, &ci)) return RMI_ERR_INVAL;
    char line[256];
    snprintf(line, sizeof(line), "core=%d running=%d busy=%llu idle=%llu steals=%llu switches=%llu", core,
             ci.nr_running, (unsigned long long)ci.busy_ticks, (unsigned long long)ci.idle_ticks,
             (unsigned long long)ci.steals, (unsigned long long)ci.switches);
    return ret_str(ret, cap, line);
}

static int sfn_yield(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    (void)a;
    (void)n;
    scheduler_yield();
    return ret_int(ret, cap, 0);
}

static const struct rmi_sym_def scheduler_syms[] = {
    RMI_VAR_GETTER("tasks", RMI_INT, RMI_ACCESS_PUBLIC_READ, sget_tasks, NULL),
    RMI_VAR_GETTER("cores", RMI_INT, RMI_ACCESS_PUBLIC_READ, sget_cores, NULL),
    RMI_VAR_GETTER("ticks", RMI_INT, RMI_ACCESS_PUBLIC_READ, sget_ticks, NULL),
    RMI_FUNC_DEF("snapshot", RMI_ACCESS_PUBLIC_READ, sfn_snapshot, NULL, "() -> str"),
    RMI_FUNC_DEF("core_info", RMI_ACCESS_PUBLIC_READ, sfn_core_info, NULL, "(core:int) -> str"),
    RMI_FUNC_DEF("yield", RMI_ACCESS_PUBLIC_RW, sfn_yield, NULL, "() -> int"),
    RMI_SYM_LAST,
};

RMI_SPACE_REGISTER(scheduler, "task scheduler and CPU load", RMI_ACCESS_PUBLIC_READ, scheduler_syms);
