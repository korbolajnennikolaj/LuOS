// SPDX-License-Identifier: MIT
#ifndef LUOS_GPU_DMAVIEW_H
#define LUOS_GPU_DMAVIEW_H
#include <stdint.h>
struct process;
struct rmi_msg;
/* Trusted producer only. fd was issued by the current pinned Mesa-host for
 * this owner's dedicated resource. NEVER accept a host fd from RMI inputs.
 * expected == full page-aligned backing size. Host still owns its fd. */
int gpu_dmaview_from_host(int owner, int hostfd, uint32_t epoch, uint64_t expected, int64_t *token);
int gpu_dmaview_gpu_ready(int owner,int64_t token);
int gpu_dmaview_gpu_enter(int owner,int64_t token);
void gpu_dmaview_gpu_leave(int owner,int64_t token);
int gpu_dmaview_revoke(int owner, int64_t token);
/* Producer teardown: revoke admissions immediately, wait by retaining refs
 * for in-flight CPU/GPU operations and CPU aliases; no backing reuse. */
void gpu_dmaview_revoke_deferred(int owner,int64_t token);
long gpu_dmaview_dispatch(struct process *p, const struct rmi_msg *msg);
void gpu_dmaview_owner_exit(int owner);
#endif
