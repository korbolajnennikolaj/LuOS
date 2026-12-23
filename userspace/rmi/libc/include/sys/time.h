// SPDX-License-Identifier: MIT
#ifndef RMI_SYS_TIME_H
#define RMI_SYS_TIME_H
#include <time.h>
#ifdef __cplusplus
extern "C" {
#endif
struct timeval { time_t tv_sec; long tv_usec; };
/* Legacy timezone output is unsupported; pass NULL. */
int gettimeofday(struct timeval *out,void *timezone);
#ifdef __cplusplus
}
#endif
#endif
