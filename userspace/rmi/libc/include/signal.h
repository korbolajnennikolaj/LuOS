// SPDX-License-Identifier: MIT
// Copyright (c) 2026 korbolajnennikolaj
#ifndef RMI_SIGNAL_H
#define RMI_SIGNAL_H

#ifdef __cplusplus
extern "C" {
#endif

#ifndef __pid_t_defined
#define __pid_t_defined
typedef int pid_t;
#endif

typedef volatile int sig_atomic_t;

#define SIGKILL 9
#define SIGTERM 15

/* Only SIGKILL is implemented for a positive process id. Other signals
 * and process group selections return EOPNOTSUPP. */
int kill(pid_t pid, int sig);

#ifdef __cplusplus
}
#endif
#endif
