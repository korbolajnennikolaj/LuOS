// SPDX-License-Identifier: MIT
#ifndef LUOS_RMI_NATIVE_H
#define LUOS_RMI_NATIVE_H

struct process;
struct rmi_msg;
long rmi_native_dispatch(struct process *p, const struct rmi_msg *msg);

#endif
