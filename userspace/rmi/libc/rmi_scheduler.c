// SPDX-License-Identifier: MIT
// Copyright (c) 2026 korbolajnennikolaj

// rmi_scheduler.c — the kernel "scheduler" space (see rmi/scheduler.h).

#include "rmi_libc.h"
#include <rmi/scheduler.h>

#include <errno.h>
#include <string.h>

/* The kernel answers `snapshot` with at most 12000 bytes of text. */
#define SNAPSHOT_MAX (12u * 1024u)
/* The kernel answers `core_info` with one line of at most 256 bytes. */
#define CORE_LINE_MAX 512

static rmi_space_t sp_scheduler;

static rmi_space_t scheduler_space(void) {
    return rmi_libc_space(&sp_scheduler, "scheduler");
}

/* Reads one integer variable of the scheduler space; -1 on error. */
static long long counter(const char *name) {
    rmi_space_t sp = scheduler_space();
    rmi_value_t v;
    int r;

    if (!sp) {
        errno = ENOENT;
        return -1;
    }
    r = rmi_get(sp, name, &v);
    if (r != RMI_OK) return rmi_libc_fail(r);
    if (v.type != RMI_INT) {
        errno = EIO;
        return -1;
    }
    return v.u.i;
}

int rmi_scheduler_tasks(void) {
    return (int)counter("tasks");
}

int rmi_scheduler_cores(void) {
    return (int)counter("cores");
}

long long rmi_scheduler_ticks(void) {
    return counter("ticks");
}

int rmi_scheduler_snapshot(char *buf, size_t size) {
    rmi_space_t sp = scheduler_space();

    if (!sp) {
        errno = ENOENT;
        return -1;
    }
    return rmi_libc_text(sp, "snapshot", NULL, 0, buf, size);
}

int rmi_scheduler_task_info(struct rmi_scheduler_task *tasks, int max) {
    static char text[SNAPSHOT_MAX];
    int len, count = 0;
    char *p;

    if (max < 0 || (max > 0 && !tasks)) {
        errno = EINVAL;
        return -1;
    }
    len = rmi_scheduler_snapshot(text, sizeof(text));
    if (len < 0) return -1;

    p = text;
    while (*p && count < max) {
        long long tid;
        size_t i;
        int nl;

        /* cut the line at its newline: the field parser reads up to the
         * terminator of the string */
        for (i = 0; p[i] && p[i] != '\n'; i++) {}
        nl = p[i] == '\n';
        if (nl) p[i] = '\0';
        tid = rmi_field_int(p, "tid", -1);
        if (tid >= 0) {
            struct rmi_scheduler_task *t = &tasks[count];
            memset(t, 0, sizeof(*t));
            t->tid = (unsigned int)tid;
            t->state = (int)rmi_field_int(p, "state", 0);
            t->priority = (int)rmi_field_int(p, "prio", 0);
            t->core = (int)rmi_field_int(p, "core", -1);
            t->run_ticks = (unsigned long long)rmi_field_int(p, "ticks", 0);
            t->switches = (unsigned long long)rmi_field_int(p, "switches", 0);
            rmi_field_copy(t->name, sizeof(t->name), p, "name");
            count++;
        }
        p += i;
        if (!nl) break;
        p++; /* step over the newline that was turned into a terminator */
    }
    return count;
}

int rmi_scheduler_core_info(int core, struct rmi_scheduler_core *info) {
    static char line[CORE_LINE_MAX];
    rmi_space_t sp;
    rmi_value_t a[1];
    int len;

    if (!info || core < 0) {
        errno = EINVAL;
        return -1;
    }
    memset(info, 0, sizeof(*info));
    sp = scheduler_space();
    if (!sp) {
        errno = ENOENT;
        return -1;
    }
    memset(a, 0, sizeof(a));
    a[0].type = RMI_INT;
    a[0].u.i = core;
    len = rmi_libc_text(sp, "core_info", a, 1, line, sizeof(line));
    if (len < 0) return -1;

    info->core = (int)rmi_field_int(line, "core", core);
    info->running = (int)rmi_field_int(line, "running", 0);
    info->busy_ticks = (unsigned long long)rmi_field_int(line, "busy", 0);
    info->idle_ticks = (unsigned long long)rmi_field_int(line, "idle", 0);
    info->steals = (unsigned long long)rmi_field_int(line, "steals", 0);
    info->switches = (unsigned long long)rmi_field_int(line, "switches", 0);
    return 0;
}

int rmi_scheduler_yield(void) {
    rmi_space_t sp = scheduler_space();
    rmi_value_t ret[1];
    int nret = 0, r;

    if (!sp) {
        errno = ENOENT;
        return -1;
    }
    memset(ret, 0, sizeof(ret));
    r = rmi_call(sp, "yield", NULL, 0, ret, 1, &nret);
    if (r != RMI_OK) return rmi_libc_fail(r);
    return 0;
}
