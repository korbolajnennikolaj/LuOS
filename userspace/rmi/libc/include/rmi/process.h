// SPDX-License-Identifier: MIT
// Copyright (c) 2026 korbolajnennikolaj

// rmi/process.h — the kernel "process" space for C programs: start
// programs, wait for them and inspect the process table.
//
// A program is started from a file. Its arguments (argv[0] is the
// program path) and, with rmi_process_spawn_env(), its environment are
// copied to the stack of the new process. Only the parent of a process
// may wait for it, kill it or read its full record with
// rmi_process_info(), and a finished process stays in the table until
// its parent waits for it.
//
// The functions follow the C library convention: -1 on failure with
// `errno` set. `errno` is ENOENT for an unknown or already reaped pid
// and EACCES for a process that is not a child of the caller.

#ifndef RMI_PROCESS_H
#define RMI_PROCESS_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Limits of the kernel for one spawn; more entries are an error
 * (errno = EINVAL) instead of being cut. */
#define RMI_PROCESS_MAX_ARGS 62 /* arguments behind the program path */
#define RMI_PROCESS_MAX_ENV 64  /* environment entries */

/* Sizes of the text fields of struct rmi_process_info. */
#define RMI_PROCESS_ABI_MAX 8    /* "rmi" or "linux" */
#define RMI_PROCESS_NAME_MAX 32  /* name of a process in the kernel */
#define RMI_PROCESS_PATH_MAX 256 /* PROC_PATH_MAX of the kernel */

/* One record of the process table. Fields the kernel did not report
 * keep their zero value (0 or an empty string). */
struct rmi_process_info {
    int pid;                        /* process id */
    int ppid;                       /* parent pid, 0 when there is none */
    int threads;                    /* threads of the process */
    char abi[RMI_PROCESS_ABI_MAX];  /* "rmi" or "linux" */
    char name[RMI_PROCESS_NAME_MAX]; /* only reported to the process and its parent */
    char exe[RMI_PROCESS_PATH_MAX]; /* program file */
    char cwd[RMI_PROCESS_PATH_MAX]; /* working directory */
    int done;                       /* exited, waiting to be reaped by its parent */
};

/* Bit the kernel sets in the status of a process that was killed by a
 * signal (PROC_EXIT_SIGNAL in the kernel); the low bits then hold the
 * signal number instead of the exit code. */
#define RMI_PROCESS_EXIT_SIGNAL 0x10000
/* True when `status` is the normal exit code of the process. */
#define RMI_PROCESS_EXITED(status) (((status) & RMI_PROCESS_EXIT_SIGNAL) == 0)
/* True when the process was killed by a signal. */
#define RMI_PROCESS_SIGNALED(status) (((status) & RMI_PROCESS_EXIT_SIGNAL) != 0)

/* Option of rmi_process_waitpid(): return at once instead of blocking
 * while the child is still running. */
#define RMI_WNOHANG 1

/* Starts the program `path` with `argv`, a NULL-terminated array of the
 * arguments behind the program path (argv[0] of the child is `path`;
 * NULL for no arguments). Returns the pid of the new process. */
int rmi_process_spawn(const char *path, char *const argv[]);

/* Like rmi_process_spawn(), plus `envp`: a NULL-terminated array of
 * "KEY=VALUE" strings that becomes the environment of the child. */
int rmi_process_spawn_env(const char *path, char *const argv[], char *const envp[]);

/* Like spawn_env, preserving empty arguments. cwd is resolved relative to
 * the caller; NULL or "" inherits the working directory. Relative program
 * paths are resolved from the child's directory. */
int rmi_process_spawn_options(const char *path, char *const argv[], char *const envp[], const char *cwd);

/* Waits until the child `pid` exited and stores its status. Returns the
 * pid, or -1 with errno = ENOENT when the pid is unknown or was already
 * waited for. */
int rmi_process_wait(int pid, int *status);

/* rmi_process_wait() with options: with RMI_WNOHANG it returns 0 at
 * once while the child is still running. Returns the pid when it
 * reaped the child, -1 on error. */
int rmi_process_waitpid(int pid, int *status, int options);

/* Checks the child `pid` without blocking: 1 when it exited (`status`
 * is stored and the child is reaped), 0 while it still runs, -1 on
 * error. */
int rmi_process_try_wait(int pid, int *status);

/* Kills the process `pid`; the caller must be the process itself or
 * its parent. The process stays in the table until it is waited for. */
int rmi_process_kill(int pid);

/* Ends the calling process with `code`; it never returns. */
void rmi_process_exit(int code) __attribute__((noreturn));

/* The pid of the calling process. Its full record is read with
 * rmi_process_info(rmi_process_self(), ...). */
int rmi_process_self(void);

/* Number of processes in the process table. */
int rmi_process_count(void);

/* Copies the process table into `buf` as text, one
 * "pid=.. ppid=.. threads=.. abi=.. exe=.." line per process. Like
 * snprintf(): at most size - 1 characters and a terminator are written
 * and the length of the whole text is returned (size or more when it
 * was cut). `buf` may be NULL with size 0 to query the length. */
int rmi_process_list(char *buf, size_t size);

/* Reads the record of `pid` (name, exe and cwd included) into `info`.
 * Returns 0, or -1 when the caller is neither the process itself nor
 * its parent (errno = EACCES) or the pid is unknown (errno = ENOENT). */
int rmi_process_info(int pid, struct rmi_process_info *info);

#ifdef __cplusplus
}
#endif

#endif
