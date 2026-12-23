// SPDX-License-Identifier: MIT
// Copyright (c) 2026 korbolajnennikolaj

#ifndef RMI_TIME_H
#define RMI_TIME_H

#ifdef __cplusplus
extern "C" {
#endif

#include <stdint.h>
#include <stddef.h>

#define CLOCKS_PER_SEC 1000000

typedef int64_t time_t;
typedef uint64_t clock_t;
typedef int clockid_t;
#define CLOCK_REALTIME 0
#define CLOCK_MONOTONIC 1
#define CLOCK_MONOTONIC_RAW 4
struct timespec { time_t tv_sec; long tv_nsec; };
int clock_gettime(clockid_t id, struct timespec *out);

struct tm {
    int tm_sec;
    int tm_min;
    int tm_hour;
    int tm_mday;
    int tm_mon;
    int tm_year;
    int tm_wday;
    int tm_yday;
    int tm_isdst;
};

time_t time(time_t *out);
clock_t clock(void);
double difftime(time_t end, time_t start);
struct tm *gmtime(const time_t *t);
struct tm *gmtime_r(const time_t *t, struct tm *out);
struct tm *localtime_r(const time_t *t, struct tm *out);
time_t mktime(struct tm *tm);
struct tm *localtime(const time_t *t);
size_t strftime(char *buf, size_t cap, const char *fmt, const struct tm *tm);

uint64_t uptime_ms(void);
uint64_t monotonic_ns(void);
uint64_t realtime_ns(void);
int sleep_ms(uint64_t ms);
int usleep(uint64_t us);
char *time_date(char *buf, unsigned int cap);

#ifdef __cplusplus
}
#endif

#endif
