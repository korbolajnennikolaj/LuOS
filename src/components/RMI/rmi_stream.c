// SPDX-License-Identifier: MIT
/* A bounded, process-to-process SPSC byte FIFO. No event frames, value
 * arena, per-chunk allocation, or user mapping of kernel storage. */
#include "rmi_proto.h"
#include "kernel/proc/process.h"

#define STREAM_SLOTS 16
#define STREAM_QUOTA 4  /* per process, per direction */

struct stream {
    int id;
    struct process *writer, *reader;
    bool accepted, failed, reading, writing;
    uint32_t head, count;
    uint8_t bytes[RMI_STREAM_CAPACITY];
};
static struct stream streams[STREAM_SLOTS];
static spinlock_t lock = SPINLOCK_INIT;
static uint32_t next_id = 1;

static void retire(struct stream *s) {
    if (!s->writer && !s->reader && !s->reading && !s->writing) s->id = 0;
    /* Old bytes aren't visible: create resets count; only successfully
     * copied input increases count. Never clear 16 KiB with IRQs masked. */
}

static void drop_writer(struct stream *s, bool failed) {
    s->failed = failed;
    s->writer = NULL;
    if (!s->accepted) s->reader = NULL;
}

void rmi_stream_drop_process(struct process *p) {
    uint64_t f = spin_lock_irqsave(&lock);
    for (int i = 0; i < STREAM_SLOTS; i++) {
        struct stream *s = &streams[i];
        if (s->writer == p) drop_writer(s, true);
        if (s->reader == p) s->reader = NULL;
        retire(s);
    }
    spin_unlock_irqrestore(&lock, f);
}

static int create(struct process *p, uint64_t peer_pid) {
    if (!peer_pid || peer_pid > INT32_MAX) return RMI_ERR_INVAL;
    struct process *peer = proc_find_ready_pid_ref((int)peer_pid);
    if (!peer) return RMI_ERR_NOENT;
    uint64_t f = spin_lock_irqsave(&lock);
    int own = 0, r = RMI_ERR_NOSPACE;
    struct stream *s = NULL;
    for (int i = 0; i < STREAM_SLOTS; i++) {
        own += streams[i].writer == p;
        if (!streams[i].id && !s) s = &streams[i];
    }
    /* Last-thread teardown decrements threads before taking this same
     * stream lock in the exit hook. If teardown already passed us, reject;
     * otherwise its hook removes the exact object before it can be freed. */
    if (peer->abi != PROC_ABI_RMI || __atomic_load_n(&peer->threads, __ATOMIC_ACQUIRE) <= 0 ||
        __atomic_load_n(&peer->exiting, __ATOMIC_ACQUIRE))
        r = RMI_ERR_NOENT;
    else if (own < STREAM_QUOTA && s && next_id <= INT32_MAX) {
        s->writer = p;
        s->reader = peer;
        s->accepted = s->failed = false;
        s->head = s->count = 0;
        r = s->id = (int)next_id++;  /* stop on exhaustion, never reuse */
    }
    spin_unlock_irqrestore(&lock, f);
    proc_put(peer);
    return r;
}

static int accept(struct process *p, uint64_t writer_pid, uint64_t id) {
    if (!writer_pid || writer_pid > INT32_MAX || id > INT32_MAX) return RMI_ERR_INVAL;
    uint64_t f = spin_lock_irqsave(&lock);
    int own = 0, r = RMI_ERR_AGAIN;
    struct stream *s = NULL;
    for (int i = 0; i < STREAM_SLOTS; i++) {
        struct stream *q = &streams[i];
        if (q->reader != p) continue;
        if (q->accepted) own++;
        else if (q->writer && (uint64_t)q->writer->pid == writer_pid &&
                 (!id || id == (uint64_t)q->id) && (!s || q->id < s->id)) s = q;
    }
    if (s) {
        if (own >= STREAM_QUOTA) r = RMI_ERR_NOSPACE;
        else { s->accepted = true; r = s->id; }
    }
    spin_unlock_irqrestore(&lock, f);
    return r;
}

int rmi_stream_dispatch(struct process *p, const struct rmi_msg *m) {
    if (m->op == RMI_OP_STREAM_CREATE) return create(p, m->aux[0]);
    if (m->op == RMI_OP_STREAM_ACCEPT) return accept(p, m->aux[0], m->aux[1]);
    bool wr = m->op == RMI_OP_STREAM_WRITE;
    bool close = m->op == RMI_OP_STREAM_CLOSE;
    if (!wr && !close && m->op != RMI_OP_STREAM_READ) return RMI_ERR_INVAL;
    if (!m->aux[0] || m->aux[0] > INT32_MAX) return RMI_ERR_INVAL;
    uint32_t n = wr ? m->buf_len : m->buf_cap;
    if (close) {
        if (m->aux[1] != RMI_STREAM_READER && m->aux[1] != RMI_STREAM_WRITER &&
            m->aux[1] != RMI_STREAM_ABORT_WRITER) return RMI_ERR_INVAL;
        wr = m->aux[1] != RMI_STREAM_READER;
    } else {
        if (n > RMI_STREAM_CAPACITY) return RMI_ERR_TOOBIG;
        if (!n || !m->buf || (wr ? m->buf_cap != n : m->buf_len != 0) || !user_range_ok(m->buf, n))
            return RMI_ERR_INVAL;
    }

    uint64_t f = spin_lock_irqsave(&lock);
    struct stream *s = NULL;
    for (int i = 0; i < STREAM_SLOTS; i++)
        if (streams[i].id == (int)m->aux[0]) { s = &streams[i]; break; }
    int r;
    if (!s) { r = RMI_ERR_NOENT; goto out; }
    if ((wr ? s->writer : s->reader) != p || (!wr && !s->accepted)) { r = RMI_ERR_ACCESS; goto out; }
    bool *busy = wr ? &s->writing : &s->reading;
    if (*busy) { r = RMI_ERR_AGAIN; goto out; }
    if (close) {
        if (wr) drop_writer(s, m->aux[1] == RMI_STREAM_ABORT_WRITER);
        else s->reader = NULL;  /* explicit cancellation discards unread bytes */
        retire(s);
        r = RMI_OK;
        goto out;
    }
    if (wr && !s->reader) { r = RMI_ERR_CLOSED; goto out; }
    if (wr && !s->accepted) { r = RMI_ERR_AGAIN; goto out; }
    uint32_t room = wr ? RMI_STREAM_CAPACITY - s->count : s->count;
    if (!room) { r = !wr && !s->writer ? (s->failed ? RMI_ERR_CLOSED : 0) : RMI_ERR_AGAIN; goto out; }
    if (n > room) n = room;
    uint32_t pos = wr ? (s->head + s->count) % RMI_STREAM_CAPACITY : s->head;
    uint32_t first = RMI_STREAM_CAPACITY - pos;
    if (first > n) first = n;
    *busy = true;
    spin_unlock_irqrestore(&lock, f);

    /* The other endpoint can use only committed bytes/free space. The
     * direction reservation pins this slot and these spans across faults. */
    int err;
    if (wr) {
        err = copy_from_user(s->bytes + pos, m->buf, first);
        if (!err && first < n) err = copy_from_user(s->bytes, m->buf + first, n - first);
    } else {
        err = copy_to_user(m->buf, s->bytes + pos, first);
        if (!err && first < n) err = copy_to_user(m->buf + first, s->bytes, n - first);
    }

    f = spin_lock_irqsave(&lock);
    *busy = false;
    if (err) r = RMI_ERR_INVAL;  /* neither queue cursor moved */
    else if (wr && !s->reader) r = RMI_ERR_CLOSED;
    else {
        if (wr) s->count += n;
        else { s->head = (s->head + n) % RMI_STREAM_CAPACITY; s->count -= n; }
        r = (int)n;
    }
    retire(s);
out:
    spin_unlock_irqrestore(&lock, f);
    return r;
}
