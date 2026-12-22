// SPDX-License-Identifier: MIT
// Copyright (c) 2026 korbolajnennikolaj

// rmi_process.c — the kernel "process" space (see rmi/process.h).

#include "rmi_libc.h"
#include <rmi/process.h>

#include <errno.h>
#include <spawn.h>
#include <signal.h>
#include <sys/wait.h>
#include <string.h>

/* Largest packed argument (or environment) blob sent through one call. */
#define BLOB_MAX (16u * 1024u)
/* The kernel answers `info` with one line of at most 640 bytes. */
#define INFO_LINE_MAX 1024

static rmi_space_t sp_process;

static rmi_space_t process_space(void) {
    return rmi_libc_space(&sp_process, "process");
}

/* Packs a NULL-terminated array (argv or envp) into `out` as
 * NUL-separated bytes. Returns the length (0 for NULL), -1 when it does
 * not fit. Legacy spawn skips empty entries; spawn_options retains them. */
static int pack_array(char *const arr[], uint8_t *out, unsigned int cap, int preserve_empty) {
    unsigned int len = 0;
    int i;

    if (!arr) return 0;
    for (i = 0; arr[i]; i++) {
        size_t n = strlen(arr[i]);
        if (!n && !preserve_empty) continue;
        if (n >= cap - len) return -1;
        memcpy(out + len, arr[i], n + 1);
        len += (unsigned int)n + 1;
    }
    return (int)len;
}

/* Number of entries of a NULL-terminated array. */
static int count_array(char *const arr[]) {
    int n = 0;
    while (arr[n]) n++;
    return n;
}

static int spawn_common(const char *path, char *const argv[], char *const envp[], const char *cwd, const char *argv0) {
    rmi_space_t sp;
    rmi_value_t a[5], ret[1];
    uint8_t blob[2 * BLOB_MAX];
    int alen, elen, n, nret, r;

    if (!path || !*path) {
        errno = EINVAL;
        return -1;
    }
    if (argv && count_array(argv) > RMI_PROCESS_MAX_ARGS) {
        errno = EINVAL;
        return -1;
    }
    if (envp && count_array(envp) > RMI_PROCESS_MAX_ENV) {
        errno = EINVAL;
        return -1;
    }
    sp = process_space();
    if (!sp) {
        errno = ENOENT;
        return -1;
    }

    alen = pack_array(argv, blob, BLOB_MAX, cwd != NULL);
    elen = pack_array(envp, blob + BLOB_MAX, BLOB_MAX, cwd != NULL);
    if (alen < 0 || elen < 0) {
        errno = EINVAL;
        return -1;
    }

    memset(a, 0, sizeof(a));
    memset(ret, 0, sizeof(ret));
    a[0].type = RMI_STR;
    a[0].u.s = path;
    a[1].type = RMI_BYTES;
    a[1].u.b.data = blob;
    a[1].u.b.len = (uint32_t)alen;
    n = 2;
    if (envp || cwd) {
        a[2].type = RMI_BYTES;
        a[2].u.b.data = blob + BLOB_MAX;
        a[2].u.b.len = (uint32_t)elen;
        n = 3;
    }
    if (cwd) {
        a[3].type = RMI_STR;
        a[3].u.s = cwd;
        n = 4;
    }
    if (argv0) {
        a[4].type = RMI_STR;
        a[4].u.s = argv0;
        n = 5;
    }
    nret = 0;
    r = rmi_call(sp, argv0 ? "spawn_argv" : cwd ? "spawn_options" : envp ? "spawn_env" : "spawn", a, n, ret, 1, &nret);
    if (r != RMI_OK) return rmi_libc_fail(r);
    if (nret < 1 || ret[0].type != RMI_INT || ret[0].u.i <= 0) {
        errno = EIO;
        return -1;
    }
    return (int)ret[0].u.i;
}

int rmi_process_spawn(const char *path, char *const argv[]) {
    return spawn_common(path, argv, NULL, NULL, NULL);
}

int rmi_process_spawn_env(const char *path, char *const argv[], char *const envp[]) {
    return spawn_common(path, argv, envp, NULL, NULL);
}

int rmi_process_spawn_options(const char *path, char *const argv[], char *const envp[], const char *cwd) {
    return spawn_common(path, argv, envp, cwd ? cwd : "", NULL);
}

/* One `wait` or `wait_try` exchange. Returns 0 and stores the answer
 * of the kernel in *answer (the status; -1 with `try` while the
 * process still runs), or -1 with errno set. */
static int wait_exchange(int pid, int try, int64_t *answer) {
    rmi_space_t sp = process_space();
    rmi_value_t a[1], ret[1];
    int nret = 0, r;

    if (!sp) {
        errno = ENOENT;
        return -1;
    }
    memset(a, 0, sizeof(a));
    memset(ret, 0, sizeof(ret));
    a[0].type = RMI_INT;
    a[0].u.i = pid;
    r = rmi_call(sp, try ? "wait_try" : "wait", a, 1, ret, 1, &nret);
    if (r != RMI_OK) return rmi_libc_fail(r);
    if (nret < 1 || ret[0].type != RMI_INT) {
        errno = EIO;
        return -1;
    }
    /* wait_try answers -2 for an unknown or already reaped pid */
    if (try && ret[0].u.i == -2) {
        errno = ENOENT;
        return -1;
    }
    *answer = ret[0].u.i;
    return 0;
}

int rmi_process_wait(int pid, int *status) {
    return rmi_process_waitpid(pid, status, 0);
}

int rmi_process_waitpid(int pid, int *status, int options) {
    int64_t status64 = 0;
    int try = (options & RMI_WNOHANG) != 0;

    if (pid <= 0 || (options & ~RMI_WNOHANG)) {
        errno = EINVAL;
        return -1;
    }
    if (wait_exchange(pid, try, &status64) < 0) return -1;
    if (try && status64 == -1) return 0; /* still running */
    if (status) *status = (int)status64;
    return pid;
}

int rmi_process_try_wait(int pid, int *status) {
    int64_t status64 = 0;

    if (pid <= 0) {
        errno = EINVAL;
        return -1;
    }
    if (wait_exchange(pid, 1, &status64) < 0) return -1;
    if (status64 == -1) return 0; /* still running */
    if (status) *status = (int)status64;
    return 1;
}

int rmi_process_kill(int pid) {
    rmi_space_t sp = process_space();
    rmi_value_t a[1], ret[1];
    int nret = 0, r;

    if (!sp) {
        errno = ENOENT;
        return -1;
    }
    memset(a, 0, sizeof(a));
    memset(ret, 0, sizeof(ret));
    a[0].type = RMI_INT;
    a[0].u.i = pid;
    r = rmi_call(sp, "kill", a, 1, ret, 1, &nret);
    if (r != RMI_OK) return rmi_libc_fail(r);
    return 0;
}

void rmi_process_exit(int code) {
    /* the doorbell exit of rmi_sys.h: the same exit path as the
     * `exit` symbol of the kernel space, and it never returns */
    rmi_exit(code);
}

int rmi_process_self(void) {
    rmi_space_t sp = process_space();
    rmi_value_t v;
    int r;

    if (!sp) {
        errno = ENOENT;
        return -1;
    }
    r = rmi_get(sp, "pid", &v);
    if (r != RMI_OK) return rmi_libc_fail(r);
    if (v.type != RMI_INT) {
        errno = EIO;
        return -1;
    }
    return (int)v.u.i;
}

int rmi_process_count(void) {
    rmi_space_t sp = process_space();
    rmi_value_t v;
    int r;

    if (!sp) {
        errno = ENOENT;
        return -1;
    }
    r = rmi_get(sp, "count", &v);
    if (r != RMI_OK) return rmi_libc_fail(r);
    if (v.type != RMI_INT) {
        errno = EIO;
        return -1;
    }
    return (int)v.u.i;
}

int rmi_process_list(char *buf, size_t size) {
    rmi_space_t sp = process_space();

    if (!sp) {
        errno = ENOENT;
        return -1;
    }
    return rmi_libc_text(sp, "list", NULL, 0, buf, size);
}

int rmi_process_info(int pid, struct rmi_process_info *info) {
    char line[INFO_LINE_MAX];
    rmi_space_t sp;
    rmi_value_t a[1];
    int len;

    if (!info) {
        errno = EINVAL;
        return -1;
    }
    memset(info, 0, sizeof(*info));
    sp = process_space();
    if (!sp) {
        errno = ENOENT;
        return -1;
    }
    memset(a, 0, sizeof(a));
    a[0].type = RMI_INT;
    a[0].u.i = pid;
    len = rmi_libc_text(sp, "info", a, 1, line, sizeof(line));
    if (len < 0) return -1;

    info->pid = (int)rmi_field_int(line, "pid", pid);
    info->ppid = (int)rmi_field_int(line, "ppid", 0);
    info->threads = (int)rmi_field_int(line, "threads", 0);
    info->done = rmi_field_int(line, "done", 0) != 0;
    rmi_field_copy(info->abi, sizeof(info->abi), line, "abi");
    rmi_field_copy(info->name, sizeof(info->name), line, "name");
    rmi_field_copy(info->exe, sizeof(info->exe), line, "exe");
    rmi_field_copy(info->cwd, sizeof(info->cwd), line, "cwd");
    return 0;
}


int posix_spawn(pid_t *restrict pid, const char *restrict path,
                const posix_spawn_file_actions_t *file_actions,
                const posix_spawnattr_t *restrict attrp,
                char *const argv[restrict], char *const envp[restrict]) {
    if (file_actions || attrp) return EOPNOTSUPP;
    if (!pid || !path || !argv || !argv[0]) return EINVAL;
    if (strlen(path) >= RMI_PROCESS_PATH_MAX) return ENAMETOOLONG;
    if (strlen(argv[0]) >= BLOB_MAX || count_array(argv + 1) > RMI_PROCESS_MAX_ARGS ||
        (envp && count_array(envp) > RMI_PROCESS_MAX_ENV)) return E2BIG;
    for (int i = 0; i < 2; i++) {
        char *const *items = i ? envp : argv + 1;
        size_t used = 0;
        if (!items) continue;
        for (; *items; items++) {
            size_t len = strlen(*items);
            if (len >= BLOB_MAX - used) return E2BIG;
            used += len + 1;
        }
    }
    int child = spawn_common(path, argv + 1, envp, "", argv[0]);
    if (child < 0) return errno;
    *pid = child;
    return 0;
}

pid_t waitpid(pid_t pid, int *status, int options) {
    if (pid <= 0 || (options & ~WNOHANG)) {
        errno = EOPNOTSUPP;
        return -1;
    }
    int raw = 0;
    int ret = rmi_process_waitpid(pid, &raw, options & WNOHANG ? RMI_WNOHANG : 0);
    if (ret < 0) {
        if (errno == ENOENT || errno == EACCES) errno = ECHILD;
        return -1;
    }
    if (ret && status)
        *status = RMI_PROCESS_SIGNALED(raw) ? (raw & 0x7f) : ((raw & 0xff) << 8);
    return ret;
}

int kill(pid_t pid, int sig) {
    if (pid <= 0 || sig != SIGKILL) {
        errno = EOPNOTSUPP;
        return -1;
    }
    int ret = rmi_process_kill(pid);
    if (ret < 0) {
        if (errno == ENOENT) errno = ESRCH;
        else if (errno == EACCES) errno = EPERM;
    }
    return ret;
}
