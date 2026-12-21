// SPDX-License-Identifier: MIT
#include "rmi/stream.h"
#include "rmi_sys.h"

static int request(uint32_t op, int id, int arg, uintptr_t buf, uint32_t len) {
    struct rmi_msg m;
    rmi_msg_init(&m, op);
    m.aux[0] = (uint64_t)id;
    m.aux[1] = (uint64_t)arg;
    m.buf = buf;
    m.buf_cap = len;
    if (op == RMI_OP_STREAM_WRITE) m.buf_len = len;
    return rmi_doorbell(&m);
}

int rmi_stream_create(int pid) { return request(RMI_OP_STREAM_CREATE, pid, 0, 0, 0); }
int rmi_stream_accept(int pid, int id) { return request(RMI_OP_STREAM_ACCEPT, pid, id, 0, 0); }
int rmi_stream_write(int id, const void *p, uint32_t n) {
    return request(RMI_OP_STREAM_WRITE, id, 0, (uintptr_t)p, n);
}
int rmi_stream_read(int id, void *p, uint32_t n) {
    return request(RMI_OP_STREAM_READ, id, 0, (uintptr_t)p, n);
}
int rmi_stream_finish(int id) { return request(RMI_OP_STREAM_CLOSE, id, RMI_STREAM_WRITER, 0, 0); }
int rmi_stream_abort(int id) { return request(RMI_OP_STREAM_CLOSE, id, RMI_STREAM_ABORT_WRITER, 0, 0); }
int rmi_stream_release(int id) { return request(RMI_OP_STREAM_CLOSE, id, RMI_STREAM_READER, 0, 0); }
