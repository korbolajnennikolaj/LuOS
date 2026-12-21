// SPDX-License-Identifier: MIT
/* End-to-end shared-slot demo. Only PUBLIC synthetic data is published.
 * Named buffer ACLs grant public read, unlike the PID-bound control FIFOs. */
#include <rmi/process.h>
#include <rmi/shared.h>
#include <rmi/stream.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { MAP_BYTES = 16384, BLOCKS = 64 };
struct slot { uint32_t seq; uint8_t bytes[MAP_BYTES - sizeof(uint32_t)]; };
struct ready { uint32_t seq, len; };
_Static_assert(sizeof(struct slot) == MAP_BYTES, "unexpected slot layout");
_Static_assert(sizeof(struct ready) == 8, "unexpected control framing");

static int tick(unsigned *n) {
    if (++*n > 5000) return RMI_ERR_TIMEOUT;
    rmi_sleep_ms(2);
    return 0;
}
static int accept_from(int pid) {
    int id; unsigned tries = 0;
    while ((id = rmi_stream_accept(pid, 0)) == RMI_ERR_AGAIN)
        if (tick(&tries)) return RMI_ERR_TIMEOUT;
    return id;
}
/* Treat a failed/partial control frame as terminal, never resend it. */
static int frame(int wr, int id, void *msg, uint32_t len) {
    uint8_t *p = msg; unsigned tries = 0;
    for (uint32_t off = 0; off < len;) {
        int n = wr ? rmi_stream_write(id, p + off, len - off) : rmi_stream_read(id, p + off, len - off);
        if (n == RMI_ERR_AGAIN) { if (tick(&tries)) return RMI_ERR_TIMEOUT; continue; }
        if (n <= 0) return n < 0 ? n : RMI_ERR_PROTO;
        off += (uint32_t)n; tries = 0;
    }
    return RMI_OK;
}
static uint8_t pattern(uint32_t seq, uint32_t i) { return (uint8_t)(seq * 17 + i * 31 + (i >> 7)); }
static uint32_t block_len(uint32_t seq) { return seq < BLOCKS ? sizeof(((struct slot *)0)->bytes) : 73; }

static int produce(struct slot *slot, int ready, int ack) {
    uint32_t answer;
    if (frame(0, ack, &answer, sizeof(answer)) || answer != 0) return 1;
    for (uint32_t seq = 1; seq <= BLOCKS; seq++) {
        struct ready desc = {seq, block_len(seq)};
        for (uint32_t i = 0; i < desc.len; i++) slot->bytes[i] = pattern(seq, i);
        __atomic_store_n(&slot->seq, seq, __ATOMIC_RELEASE);
        if (frame(1, ready, &desc, sizeof(desc)) || frame(0, ack, &answer, sizeof(answer)) || answer != seq)
            return 1;
        /* Only now may this writer reuse the one shared payload slot. */
    }
    return 0;
}
static int inspect(const struct slot *slot, int ready, int ack) {
    uint32_t answer = 0;
    if (frame(1, ack, &answer, sizeof(answer))) return 1; /* map is established */
    for (uint32_t seq = 1; seq <= BLOCKS; seq++) {
        struct ready desc;
        if (frame(0, ready, &desc, sizeof(desc)) || desc.seq != seq ||
            desc.len != block_len(seq) || desc.len > sizeof(slot->bytes) ||
            __atomic_load_n(&slot->seq, __ATOMIC_ACQUIRE) != seq) return 1;
        for (uint32_t i = 0; i < desc.len; i++)
            if (slot->bytes[i] != pattern(seq, i)) return 1;
        answer = seq;
        if (frame(1, ack, &answer, sizeof(answer))) return 1;
    }
    return 0;
}
static int reader(int parent, const char *name) {
    rmi_space_t sp = rmi_import(RMI_GLOBAL, name);
    void *view = NULL; int ack = -1, ready = -1, ok = 0;
    if (sp && !rmi_shared_map(sp, "slot", MAP_BYTES, RMI_SHARED_RO, &view) &&
        (ack = rmi_stream_create(parent)) > 0 && (ready = accept_from(parent)) > 0)
        ok = !inspect(view, ready, ack);
    if (ready > 0) rmi_stream_release(ready);
    if (ack > 0) { if (ok) rmi_stream_finish(ack); else rmi_stream_abort(ack); }
    if (view && rmi_shared_unmap(view, MAP_BYTES)) ok = 0;
    return !ok;
}

int main(int argc, char **argv) {
    if (argc == 4 && !strcmp(argv[1], "--reader")) return reader(atoi(argv[2]), argv[3]);
    if (argc != 1) return 1;
    int pid = rmi_process_self();
    char name[RMI_NAME_MAX], pidstr[20];
    snprintf(name, sizeof(name), "demo.shared_stream.%d", pid);
    snprintf(pidstr, sizeof(pidstr), "%d", pid);
    char *args[] = { "--reader", pidstr, name, NULL };
    rmi_space_t sp = rmi_import(RMI_GLOBAL, name);
    int child = -1, ready = -1, ack = -1, ok = 0;
    void *view = NULL;
    if (sp && !rmi_shared_create(sp, "slot", MAP_BYTES) &&
        !rmi_shared_map(sp, "slot", MAP_BYTES, RMI_SHARED_RW, &view) &&
        !rmi_access_set(sp, "slot", RMI_ACCESS_PUBLIC_READ) &&
        (child = rmi_process_spawn(argv[0], args)) > 0 &&
        (ready = rmi_stream_create(child)) > 0 && (ack = accept_from(child)) > 0)
        ok = !produce(view, ready, ack);
    if (ready > 0) { if (ok) rmi_stream_finish(ready); else rmi_stream_abort(ready); }
    if (ack > 0) rmi_stream_release(ack);
    if (child > 0) {
        if (!ok) rmi_process_kill(child);
        int status = -1;
        if (rmi_process_wait(child, &status) < 0 || status) ok = 0;
    }
    if (view && rmi_shared_unmap(view, MAP_BYTES)) ok = 0;
    if (sp) rmi_unload(sp);
    if (ok) printf("shared_stream: verified %u payload bytes in place (%u blocks)\n",
                   (unsigned)((BLOCKS - 1) * (MAP_BYTES - sizeof(uint32_t)) + 73), BLOCKS);
    else printf("shared_stream: transfer failed\n");
    return !ok;
}
