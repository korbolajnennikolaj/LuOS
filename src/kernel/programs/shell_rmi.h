// SPDX-License-Identifier: MIT
// Copyright (c) 2026 korbolajnennikolaj

// shell_rmi.h — the `rmi` shell command (src/kernel/programs/shell_rmi.c).

#ifndef LUOS_SHELL_RMI_H
#define LUOS_SHELL_RMI_H

/* Handles "rmi ..." lines of the shell; returns 1 when the line was
 * an rmi command (even if it failed), 0 when it is somebody else's. */
int shell_rmi_command(const char *cmd);

#endif
