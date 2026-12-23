// SPDX-License-Identifier: MIT
// Copyright (c) 2026 korbolajnennikolaj

#include "components/RMI/rmi_spaces.h"
#include "components/logger.h"
#include "drivers/Timer/rtc_driver.h"
#include "drivers/Timer/tsc_driver.h"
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

static uint64_t uptime_ms(void) {
    struct tsc_driver *tsc = return_tsc_driver();
    if (tsc && tsc->get_tsc_uptime_ms) return tsc->get_tsc_uptime_ms();
    return scheduler_ticks();
}

static uint64_t tsc_ticks_per_ms(void) {
    struct tsc_driver *tsc = return_tsc_driver();
    if (tsc && tsc->get_tsc_ticks_per_ms) return tsc->get_tsc_ticks_per_ms();
    return 0;
}

static uint64_t rdtsc64(void) {
    uint32_t lo, hi;
    __asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi));
    return ((uint64_t)hi << 32) | lo;
}

static uint64_t monotonic_ns(void) {
    uint64_t tpm = tsc_ticks_per_ms();
    uint64_t t = rdtsc64();
    uint64_t now = tpm ? (t / tpm) * 1000000ULL + ((t % tpm) * 1000000ULL) / tpm
                       : (uint64_t)scheduler_ticks() * 1000000ULL;
    /* Preserve monotonic observations across migration between CPUs even if
     * their counters differ slightly. Concurrent calls may share a value. */
    static uint64_t last;
    uint64_t seen=__atomic_load_n(&last,__ATOMIC_ACQUIRE);
    while(now>seen&&!__atomic_compare_exchange_n(&last,&seen,now,0,__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE)) { }
    return now>seen?now:seen;
}

static int64_t days_from_civil(int64_t y, unsigned m, unsigned d) {
    y -= m <= 2;
    int64_t era = (y >= 0 ? y : y - 399) / 400;
    unsigned yoe = (unsigned)(y - era * 400);
    unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + (int64_t)doe - 719468;
}

static uint64_t realtime_ns(void) {
    static uint64_t epoch_at_boot_ns;
    uint64_t epoch=__atomic_load_n(&epoch_at_boot_ns,__ATOMIC_ACQUIRE);
    if (!epoch) {
        struct rtc_driver *rtc = return_rtc_driver();
        struct system_time *t = (rtc && rtc->get_rtc_time) ? rtc->get_rtc_time() : NULL;
        uint64_t secs = 1767225600ULL;
        if (t && t->year >= 1970) {
            /* rtc_driver already returns the four-digit year. */
            unsigned yr = t->year;
            secs = (uint64_t)days_from_civil((int64_t)yr, t->month, t->day) * 86400ULL +
                   (uint64_t)t->hours * 3600ULL + (uint64_t)t->minutes * 60ULL + (uint64_t)t->seconds;
        }
        uint64_t candidate=secs*1000000000ULL-monotonic_ns();
        if(__atomic_compare_exchange_n(&epoch_at_boot_ns,&epoch,candidate,0,__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE))epoch=candidate;
    }
    return epoch + monotonic_ns();
}

static int tget_uptime(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    (void)a;
    (void)n;
    return ret_int(ret, cap, (int64_t)uptime_ms());
}

static int tget_monotonic(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    (void)a;
    (void)n;
    return ret_int(ret, cap, (int64_t)monotonic_ns());
}

static int tget_realtime(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    (void)a;
    (void)n;
    return ret_int(ret, cap, (int64_t)realtime_ns());
}

static int tget_date(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    (void)a;
    (void)n;
    struct rtc_driver *rtc = return_rtc_driver();
    struct system_time *t = (rtc && rtc->get_rtc_time) ? rtc->get_rtc_time() : NULL;
    char line[64];
    if (!t) {
        snprintf(line, sizeof(line), "no clock");
    } else {
        /* rtc_driver already returns the four-digit year. */
        unsigned yr = t->year;
        snprintf(line, sizeof(line), "%04u-%02u-%02u %02u:%02u:%02u", yr, t->month, t->day, t->hours, t->minutes,
                 t->seconds);
    }
    return ret_str(ret, cap, line);
}

static int tfn_sleep_ms(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    int64_t ms = arg_int(a, n, 0, 0);
    if (ms < 0) ms = 0;
    if (ms > 3600000) ms = 3600000;
    scheduler_sleep_ms((uint64_t)ms);
    return ret_int(ret, cap, 0);
}

static int tfn_sleep_ns(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    int64_t ns = arg_int(a, n, 0, 0);
    if (ns < 0) ns = 0;
    uint64_t ms = ((uint64_t)ns + 999999ULL) / 1000000ULL;
    if (ms > 3600000) ms = 3600000;
    scheduler_sleep_ms(ms);
    return ret_int(ret, cap, 0);
}

static int tfn_yield(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    (void)a;
    (void)n;
    scheduler_yield();
    return ret_int(ret, cap, 0);
}

static int tfn_clock(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    (void)a;
    (void)n;
    uint64_t ns = realtime_ns();
    char line[64];
    snprintf(line, sizeof(line), "%llu %llu", (unsigned long long)(ns / 1000000000ULL),
             (unsigned long long)(ns % 1000000000ULL));
    return ret_str(ret, cap, line);
}

static const struct rmi_sym_def time_syms[] = {
    RMI_VAR_GETTER("uptime_ms", RMI_INT, RMI_ACCESS_PUBLIC_READ, tget_uptime, NULL),
    RMI_VAR_GETTER("monotonic_ns", RMI_INT, RMI_ACCESS_PUBLIC_READ, tget_monotonic, NULL),
    RMI_VAR_GETTER("realtime_ns", RMI_INT, RMI_ACCESS_PUBLIC_READ, tget_realtime, NULL),
    RMI_FUNC_DEF("date", RMI_ACCESS_PUBLIC_READ, tget_date, NULL, "() -> str"),
    RMI_FUNC_DEF("clock", RMI_ACCESS_PUBLIC_READ, tfn_clock, NULL, "() -> str"),
    RMI_FUNC_DEF("sleep_ms", RMI_ACCESS_PUBLIC_RW, tfn_sleep_ms, NULL, "(ms:int) -> int"),
    RMI_FUNC_DEF("sleep_ns", RMI_ACCESS_PUBLIC_RW, tfn_sleep_ns, NULL, "(ns:int) -> int"),
    RMI_FUNC_DEF("yield", RMI_ACCESS_PUBLIC_RW, tfn_yield, NULL, "() -> int"),
    RMI_SYM_LAST,
};

RMI_SPACE_REGISTER(time, "clock, uptime and sleeping", RMI_ACCESS_PUBLIC_READ, time_syms);
