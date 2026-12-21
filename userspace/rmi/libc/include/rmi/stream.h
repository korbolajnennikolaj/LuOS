// SPDX-License-Identifier: MIT
#ifndef LUOS_USER_RMI_STREAM_H
#define LUOS_USER_RMI_STREAM_H

#include "rmi_proto.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Nonblocking. All errors are returned directly as negative RMI_ERR_*.
 * create and accept return a positive process-checked stream ID. Pass
 * offer_id=0 to accept the oldest pending offer from that writer. */
int rmi_stream_create(int reader_pid);
int rmi_stream_accept(int writer_pid, int offer_id);
/* 1..RMI_STREAM_CAPACITY bytes per call; a positive result is progress
 * even if short. Read returns 0 only for clean, drained EOF. AGAIN: retry
 * later, retaining the unsent suffix. Buffers need live backing until
 * return; discard destination contents on a failed read. */
int rmi_stream_write(int id, const void *buf, uint32_t len);
int rmi_stream_read(int id, void *buf, uint32_t len);
/* Finish or abort the producer; cancel/release the consumer. */
int rmi_stream_finish(int id);
int rmi_stream_abort(int id);
int rmi_stream_release(int id);

#ifdef __cplusplus
}
#endif
#endif
