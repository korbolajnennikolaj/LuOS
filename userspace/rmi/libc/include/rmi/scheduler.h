// SPDX-License-Identifier: MIT
// Copyright (c) 2026 korbolajnennikolaj

// rmi/scheduler.h — the kernel "scheduler" space for C programs: the
// tasks of the kernel scheduler, the CPU cores and their load.
//
// The functions follow the C library convention: -1 on failure with
// `errno` set.

#ifndef RMI_SCHEDULER_H
#define RMI_SCHEDULER_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Size of the name field of a task record (longer names are cut). */
#define RMI_SCHEDULER_NAME_MAX 32

/* One scheduled task (thread) of the kernel. */
struct rmi_scheduler_task {
    unsigned int tid;             /* task id */
    char name[RMI_SCHEDULER_NAME_MAX];
    int state;                    /* scheduler state: 0 = ready, 1 = running, ... */
    int priority;
    int core;                     /* core the task ran on last, -1 when it never ran */
    unsigned long long run_ticks; /* timer ticks while the task ran */
    unsigned long long switches;  /* context switches into the task */
};

/* The load of one CPU core. */
struct rmi_scheduler_core {
    int core;
    int running;                  /* tasks ready or running on the core */
    unsigned long long busy_ticks;
    unsigned long long idle_ticks;
    unsigned long long steals;    /* tasks taken over from another core */
    unsigned long long switches;  /* context switches on the core */
};

/* Number of tasks in the kernel scheduler. */
int rmi_scheduler_tasks(void);

/* Number of CPU cores the scheduler uses. */
int rmi_scheduler_cores(void);

/* The tick counter of the scheduler. */
long long rmi_scheduler_ticks(void);

/* Copies the scheduler snapshot into `buf` as text, one
 * "tid=.. name=.. state=.. prio=.. core=.. ticks=.. switches=.." line
 * per task. Like snprintf(): at most size - 1 characters and a
 * terminator are written and the length of the whole text is returned
 * (size or more when it was cut). `buf` may be NULL with size 0 to
 * query the length. */
int rmi_scheduler_snapshot(char *buf, size_t size);

/* Fills up to `max` task records from the scheduler snapshot. Returns
 * the number of records filled, -1 on error. */
int rmi_scheduler_task_info(struct rmi_scheduler_task *tasks, int max);

/* Reads the load of CPU core `core` (0 to rmi_scheduler_cores() - 1)
 * into `info`. Returns 0, or -1 with errno = EINVAL for an unknown
 * core. */
int rmi_scheduler_core_info(int core, struct rmi_scheduler_core *info);

/* Gives the CPU to the scheduler. */
int rmi_scheduler_yield(void);

#ifdef __cplusplus
}
#endif

#endif
