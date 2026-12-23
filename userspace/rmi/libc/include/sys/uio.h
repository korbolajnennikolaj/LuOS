// SPDX-License-Identifier: MIT
#ifndef RMI_SYS_UIO_H
#define RMI_SYS_UIO_H
#include <stddef.h>
#include <unistd.h>
#ifdef __cplusplus
extern "C" {
#endif
struct iovec {void *iov_base;size_t iov_len;};
long readv(int,const struct iovec *,int);
long writev(int,const struct iovec *,int);
#ifdef __cplusplus
}
#endif
#endif
