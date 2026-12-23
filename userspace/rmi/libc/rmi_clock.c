// SPDX-License-Identifier: MIT
#include "rmi.h"
#include <errno.h>
#include <sys/time.h>
#include <time.h>

/* These exported functions use native RMI clocks, not Linux syscall numbers.
 * Their scalar/structure layout matches the static x86-64 GNU C++ profile. */
static int clock_read(clockid_t id,uint64_t *ns) {
    const char *name;
    if(id==CLOCK_REALTIME)name="realtime_ns";
    /* LuOS never disciplines the monotonic counter via NTP or RTC. */
    else if(id==CLOCK_MONOTONIC || id==CLOCK_MONOTONIC_RAW)name="monotonic_ns";
    else {errno=EINVAL;return -1;}
    rmi_space_t space=rmi_import(RMI_NAMED,"time");
    rmi_value_t v={0};
    if(!space||rmi_get(space,name,&v)!=RMI_OK||v.type!=RMI_INT||v.u.i<0) {
        errno=EIO;return -1;
    }
    *ns=(uint64_t)v.u.i;rmi_value_free(&v);return 0;
}
int clock_gettime(clockid_t id,struct timespec *out) {
    if(!out){errno=EFAULT;return -1;}
    uint64_t ns;if(clock_read(id,&ns))return -1;
    out->tv_sec=(time_t)(ns/1000000000ull);
    out->tv_nsec=(long)(ns%1000000000ull);return 0;
}
int gettimeofday(struct timeval *out,void *timezone) {
    if(!out){errno=EFAULT;return -1;}
    if(timezone){errno=EINVAL;return -1;}
    uint64_t ns;if(clock_read(CLOCK_REALTIME,&ns))return -1;
    out->tv_sec=(time_t)(ns/1000000000ull);
    out->tv_usec=(long)((ns%1000000000ull)/1000ull);return 0;
}
