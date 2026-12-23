/* SPDX-License-Identifier: MIT */
#ifndef LUOS_RMI_FILE_LOCK_H
#define LUOS_RMI_FILE_LOCK_H
#ifdef __cplusplus
extern "C" {
#endif
/* Exclusive, nonblocking advisory lock on a regular file. dup shares
 * ownership; the last close releases it even on process termination.
 * Conflicting locks fail with EAGAIN. Unsupported backends fail explicitly. */
int rmi_fs_try_lock(int fd);
/* Idempotent for an unlocked file. Cannot release a different owner's lock. */
int rmi_fs_unlock(int fd);
/* 1 if any open description holds it, 0 if free, -1 on error (errno). */
int rmi_fs_lock_held(int fd);
#ifdef __cplusplus
}
#endif
#endif
