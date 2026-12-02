// SPDX-License-Identifier: MIT
// Copyright (c) 2026 korbolajnennikolaj

#include "components/RMI/rmi_spaces.h"
#include "components/Memory/heap.h"
#include "components/Memory/pmm.h"
#include "components/logger.h"
#include "drivers/Timer/rtc_driver.h"
#include "drivers/Timer/tsc_driver.h"
#include "kernel/kernel_info.h"
#include "kernel/scheduler/scheduler.h"

#include <cpuid.h>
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

static int64_t arg_int(const rmi_value_t *args, int nargs, int i, int64_t def) {
    if (!args || i >= nargs || i < 0) return def;
    if (args[i].type == RMI_INT || args[i].type == RMI_BOOL) return args[i].u.i;
    if (args[i].type == RMI_FLOAT) return (int64_t)args[i].u.f;
    return def;
}

static uint64_t uptime_ms(void) {
    struct tsc_driver *tsc = return_tsc_driver();
    return tsc && tsc->get_tsc_uptime_ms ? tsc->get_tsc_uptime_ms() : scheduler_ticks();
}

static void count_task(struct task *t, void *ctx) {
    (void)t;
    (*(int64_t *)ctx)++;
}

static int kfn_version(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    (void)a;
    (void)n;
    return ret_str(ret, cap, KERNEL_VERSION);
}

static int kfn_uptime_ms(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    (void)a;
    (void)n;
    return ret_int(ret, cap, (int64_t)uptime_ms());
}

static int kfn_sleep(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    (void)ret;
    (void)cap;
    int64_t ms = arg_int(a, n, 0, 0);
    if (ms < 0) ms = 0;
    scheduler_sleep_ms((uint64_t)ms);
    return 0;
}

static int kfn_yield(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    (void)a;
    (void)n;
    (void)ret;
    (void)cap;
    scheduler_yield();
    return 0;
}

static int kfn_cpu_vendor(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    (void)a;
    (void)n;
    char vendor[13];
    memset(vendor, 0, sizeof(vendor));
    if (has_cpuid()) cpuid_get_vendor(vendor);
    vendor[12] = '\0';
    return ret_str(ret, cap, vendor);
}

static int kfn_time(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    (void)a;
    (void)n;
    struct rtc_driver *rtc = return_rtc_driver();
    struct system_time *t = rtc && rtc->get_rtc_time ? rtc->get_rtc_time() : NULL;
    char line[64];
    if (!t) {
        snprintf(line, sizeof(line), "no clock");
    } else {
        unsigned yr = t->year + (t->century ? (unsigned)t->century * 100u : 0u);
        snprintf(line, sizeof(line), "%04u-%02u-%02u %02u:%02u:%02u", yr, t->month, t->day, t->hours, t->minutes,
                 t->seconds);
    }
    return ret_str(ret, cap, line);
}

static void join_args(const rmi_value_t *a, int n, char *out, size_t cap) {
    size_t o = 0;
    out[0] = '\0';
    for (int i = 0; i < n && o + 2 < cap; i++) {
        if (i) out[o++] = ' ';
        char item[256];
        if (rmi_value_format(&a[i], item, sizeof(item)) != RMI_OK) item[0] = '\0';
        size_t len = strnlen(item, sizeof(item));
        if (len > cap - o - 1) len = cap - o - 1;
        memcpy(out + o, item, len);
        o += len;
    }
    out[o] = '\0';
}

static int kfn_print(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    (void)ret;
    (void)cap;
    char line[512];
    join_args(a, n, line, sizeof(line));
    printf("%s\n", line);
    return 0;
}

static int kfn_log(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    (void)ret;
    (void)cap;
    char line[512];
    join_args(a, n, line, sizeof(line));
    LOG_INFO("rmi: %s", line);
    return 0;
}

static int kget_uptime(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    (void)a;
    (void)n;
    return ret_int(ret, cap, (int64_t)uptime_ms());
}

static int kget_ticks(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    (void)a;
    (void)n;
    return ret_int(ret, cap, (int64_t)scheduler_ticks());
}

static int kget_cores(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    (void)a;
    (void)n;
    return ret_int(ret, cap, scheduler_core_count());
}

static int kget_tasks(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    (void)a;
    (void)n;
    int64_t count = 0;
    scheduler_for_each_task(count_task, &count);
    return ret_int(ret, cap, count);
}

static int kget_ram_mb(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    (void)a;
    (void)n;
    return ret_int(ret, cap, (int64_t)(pmm_total_pages() * PAGE_SIZE / (1024 * 1024)));
}

static const struct rmi_sym_def kernel_syms[] = {
    RMI_VAR_DEF("name", RMI_STR, RMI_ACCESS_PUBLIC_READ, "LuOS"),
    RMI_VAR_DEF("version", RMI_STR, RMI_ACCESS_PUBLIC_READ, KERNEL_VERSION),
    RMI_VAR_DEF("compiled", RMI_STR, RMI_ACCESS_PUBLIC_READ, KERNEL_COMPILATION_DATE),
    RMI_VAR_GETTER("uptime_ms", RMI_INT, RMI_ACCESS_PUBLIC_READ, kget_uptime, NULL),
    RMI_VAR_GETTER("ticks", RMI_INT, RMI_ACCESS_PUBLIC_READ, kget_ticks, NULL),
    RMI_VAR_GETTER("cores", RMI_INT, RMI_ACCESS_PUBLIC_READ, kget_cores, NULL),
    RMI_VAR_GETTER("tasks", RMI_INT, RMI_ACCESS_PUBLIC_READ, kget_tasks, NULL),
    RMI_VAR_GETTER("ram_mb", RMI_INT, RMI_ACCESS_PUBLIC_READ, kget_ram_mb, NULL),
    RMI_FUNC_DEF("version", RMI_ACCESS_PUBLIC_READ, kfn_version, NULL, "() -> str"),
    RMI_FUNC_DEF("uptime_ms", RMI_ACCESS_PUBLIC_READ, kfn_uptime_ms, NULL, "() -> int"),
    RMI_FUNC_DEF("cpu_vendor", RMI_ACCESS_PUBLIC_READ, kfn_cpu_vendor, NULL, "() -> str"),
    RMI_FUNC_DEF("time", RMI_ACCESS_PUBLIC_READ, kfn_time, NULL, "() -> str"),
    RMI_FUNC_DEF("print", RMI_ACCESS_PUBLIC_READ, kfn_print, NULL, "(...)"),
    RMI_FUNC_DEF("log", RMI_ACCESS_PUBLIC_READ, kfn_log, NULL, "(...)"),
    RMI_FUNC_DEF("sleep", RMI_ACCESS_PUBLIC_READ, kfn_sleep, NULL, "(ms:int)"),
    RMI_FUNC_DEF("yield", RMI_ACCESS_PUBLIC_READ, kfn_yield, NULL, "()"),
    RMI_SYM_LAST,
};

RMI_SPACE_REGISTER(kernel, "kernel information and console", RMI_ACCESS_PUBLIC_READ, kernel_syms);
