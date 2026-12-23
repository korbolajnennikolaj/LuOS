// SPDX-License-Identifier: MIT
#ifndef RMI_SYS_IOCTL_H
#define RMI_SYS_IOCTL_H
#ifdef __cplusplus
extern "C" {
#endif
#define FIONREAD 0x541B
int ioctl(int fd,unsigned long request,...);
#ifdef __cplusplus
}
#endif
#endif
