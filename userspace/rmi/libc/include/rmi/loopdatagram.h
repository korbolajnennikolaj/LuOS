// SPDX-License-Identifier: MIT
#ifndef LUOS_LOOPDATAGRAM_H
#define LUOS_LOOPDATAGRAM_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
/* All descriptors are process-owned and closed by close() or process exit.
 * Families 4 and 6 refer to their respective loopback interfaces only. */
#define RMI_LOOP_MAX_DATAGRAM 32768
struct rmi_loop_info { int family, port, specific, queued; };
int rmi_loop_open(int family);
int rmi_loop_bind(int fd, int port, int specific);
int rmi_loop_v6only(int fd, int flag);
int rmi_loop_info(int fd, struct rmi_loop_info *out);
int rmi_loop_send(int fd, int family, int port, const void *buf, unsigned bytes);
int rmi_loop_recv(int fd, int *family, int *port, void *buf, unsigned capacity);
#ifdef __cplusplus
}
#endif
#endif
