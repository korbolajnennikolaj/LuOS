// SPDX-License-Identifier: MIT
// Copyright (c) 2026 korbolajnennikolaj
#ifndef RMI_SPAWN_H
#define RMI_SPAWN_H

#include <sys/wait.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct { unsigned unused; } posix_spawn_file_actions_t;
typedef struct { unsigned unused; } posix_spawnattr_t;

/* Direct ELF spawn, explicit argv[0] and environment. file_actions and
 * attrp must be NULL until those facilities are available. Returns an
 * errno value on failure, not -1. No PATH search or shell interpretation. */
int posix_spawn(pid_t *pid, const char *path,
                const posix_spawn_file_actions_t *file_actions,
                const posix_spawnattr_t *attrp,
                char *const argv[], char *const envp[]);

#ifdef __cplusplus
}
#endif
#endif
