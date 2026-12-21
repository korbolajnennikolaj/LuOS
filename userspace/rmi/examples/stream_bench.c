// SPDX-License-Identifier: MIT
/* Opt-in LuOS guest A/B, not a Linux executable or a host throughput proxy. */
#include <rmi/stream.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define CHUNK 4096
#define ROUNDS 1024
static unsigned char src[CHUNK], dst[CHUNK];
static int good;
static void check(void *ctx, const rmi_value_t *args, int n) {
    (void)ctx;
    good = n == 1 && args[0].type == RMI_BYTES && args[0].u.b.len == CHUNK &&
           !memcmp(src, args[0].u.b.data, CHUNK);
}
static int run(rmi_space_t sp, int id, int stream, unsigned rounds) {
    rmi_value_t v = {.type = RMI_BYTES, .u.b = {src, CHUNK}};
    unsigned long long start = monotonic_ns();
    for (unsigned i = 0; i < rounds; i++) {
        src[0] = i & 255; src[1] = (i >> 8) & 255;
        if (stream) {
            if (rmi_stream_write(id, src, CHUNK) != CHUNK ||
                rmi_stream_read(id, dst, CHUNK) != CHUNK || memcmp(src, dst, CHUNK)) return 1;
        } else {
            good = 0;
            if (rmi_publish(sp, "data", &v, 1) != RMI_OK || rmi_poll(0) != 1 || !good) return 1;
        }
    }
    unsigned long long end = monotonic_ns();
    if (rounds == ROUNDS) {
        if (end <= start) return 1;
        printf("%s: %u bytes in %llu ns\n", stream ? "stream" : "event", rounds * CHUNK, end - start);
    }
    return 0;
}

int main(void) {
    int pid = getpid(), rc = 1;
    char name[RMI_NAME_MAX];
    snprintf(name, sizeof(name), "test.stream_bench.%d", pid);
    rmi_space_t sp = rmi_import(RMI_GLOBAL, name);
    if (!sp) return 1;
    int sub = rmi_subscribe(sp, "data", check, NULL);
    int id = rmi_stream_create(pid);
    if (sub > 0 && id > 0 && rmi_stream_accept(pid, id) == id) {
        for (unsigned i = 0; i < CHUNK; i++) src[i] = (unsigned char)(i ^ (i >> 5));
        rc = run(sp, id, 0, 16) || run(sp, id, 1, 16);
        for (int rep = 0; rep < 4 && !rc; rep++)
            rc = run(sp, id, rep & 1, ROUNDS) || run(sp, id, !(rep & 1), ROUNDS);
        rmi_stream_release(id);
    }
    if (id > 0) rmi_stream_finish(id);
    if (sub > 0) rmi_unsubscribe(sp, "data", sub);
    rmi_unload(sp);
    if (rc) printf("stream_bench: validation or timing failed\n");
    return rc;
}
