// SPDX-License-Identifier: MIT
// Copyright (c) 2026 korbolajnennikolaj
#ifndef RMI_SYS_WAIT_H
#define RMI_SYS_WAIT_H

#ifdef __cplusplus
extern "C" {
#endif

#ifndef __pid_t_defined
#define __pid_t_defined
typedef int pid_t;
#endif

#define WNOHANG 1
#define WIFEXITED(s) (((s) & 0x7f) == 0)
#define WEXITSTATUS(s) (((s) >> 8) & 0xff)
#define WIFSIGNALED(s) (((s) & 0x7f) != 0 && ((s) & 0x7f) != 0x7f)
#define WTERMSIG(s) ((s) & 0x7f)
#define WIFSTOPPED(s) (((s) & 0xff) == 0x7f)
#define WSTOPSIG(s) WEXITSTATUS(s)

/* Positive child pids and WNOHANG are supported. Other selections and
 * job-control options return EOPNOTSUPP. */
pid_t waitpid(pid_t pid, int *status, int options);

#ifdef __cplusplus
}
#endif
#endif
