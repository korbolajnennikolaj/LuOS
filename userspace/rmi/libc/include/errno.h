// SPDX-License-Identifier: MIT
// Copyright (c) 2026 korbolajnennikolaj

#ifndef RMI_ERRNO_H
#define RMI_ERRNO_H

#ifdef __cplusplus
extern "C" {
#endif

/* Legacy binaries retain the initial thread's exported errno object. */
extern int errno;
int *__errno_location(void);
#define errno (*__errno_location())

#define EPERM 1
#define ENOENT 2
#define EIO 5
#define EBADF 9
#define EAGAIN 11
#define ENOMEM 12
#define EACCES 13
#define EBUSY 16
#define EDEADLK 35
#define ENAMETOOLONG 36
#define EEXIST 17
#define ENOTDIR 20
#define EISDIR 21
#define EINVAL 22
#define ENOSPC 28
#define EPIPE 32
#define ERANGE 34
#define ENOSYS 38
#define ENOTEMPTY 39
#define E2BIG 7
#define ECHILD 10
#define EFAULT 14
#define EFBIG 27
#define EINTR 4
#define EISCONN 106
#define EMFILE 24
#define EMLINK 31
#define ENFILE 23
#define ENOBUFS 105
#define ENODEV 19
#define ENOEXEC 8
#define ENOTCONN 107
#define ENOTTY 25
#define ENXIO 6
#define EOPNOTSUPP 95
#define EROFS 30
#define ESPIPE 29
#define ESRCH 3
#define ETIMEDOUT 110
#define ETXTBSY 26
#define EXDEV 18
#define ECANCELED 140
#define EALREADY 114
#define EINPROGRESS 115
#define EWOULDBLOCK EAGAIN
#define EDOM 33
#define EOVERFLOW 75

void perror(const char *s);
char *strerror(int err);

#ifdef __cplusplus
}
#endif

#endif
