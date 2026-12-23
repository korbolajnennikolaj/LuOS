// SPDX-License-Identifier: MIT
#ifndef RMI_POLL_H
#define RMI_POLL_H
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif
typedef unsigned long nfds_t;
struct pollfd {int fd;short events,revents;};
#define POLLIN 0x001
#define POLLPRI 0x002
#define POLLOUT 0x004
#define POLLERR 0x008
#define POLLHUP 0x010
#define POLLNVAL 0x020
#define POLLRDNORM 0x040
#define POLLWRNORM 0x100
int poll(struct pollfd *,nfds_t,int);
#ifdef __cplusplus
}
#endif
#endif
