// SPDX-License-Identifier: MIT
/* Two RMI processes, no shared file descriptor. The child counts bytes
 * and newlines from raw stream reads; only the parent opens the file. */
#include <rmi/process.h>
#include <rmi/stream.h>
#include "rmi_sys.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int again(unsigned *tries) {
    if (++*tries > 5000) return 0;
    rmi_sleep_ms(2);
    return 1;
}

static int produce(int id, int fd) {
    unsigned char buf[4096] = {1}; /* 1-byte application header, even for empty input */
    long n = 1;
    unsigned tries = 0;
    do {
        for (long off = 0; off < n;) {
            int k = rmi_stream_write(id, buf + off, (uint32_t)(n - off));
            if (k == RMI_ERR_AGAIN && again(&tries)) continue;
            if (k <= 0) return -1;
            off += k;
            tries = 0;
        }
        rmi_arena_reset(); /* discard any previous fs.read result, NOT the stream buffer */
        n = read(fd, buf, sizeof(buf));
    } while (n > 0);
    return n == 0 ? 0 : -1;
}

static int consume(int parent) {
    unsigned char buf[2048];
    unsigned tries = 0;
    int id;
    do {
        id = rmi_stream_accept(parent, 0);
    } while (id == RMI_ERR_AGAIN && again(&tries));
    if (id < 0) return 1;
    int header = 0, ok = 0;
    unsigned long long bytes = 0, lines = 0;
    tries = 0;
    for (;;) {
        int n = rmi_stream_read(id, buf, sizeof(buf));
        if (n == RMI_ERR_AGAIN && again(&tries)) continue;
        if (n <= 0) { ok = n == 0 && header; break; }
        tries = 0;
        int i = 0;
        if (!header) {
            if (buf[i++] != 1) break;
            header = 1;
        }
        for (; i < n; i++) { bytes++; lines += buf[i] == '\n'; }
    }
    rmi_stream_release(id);
    if (ok) printf("%llu bytes, %llu newlines\n", bytes, lines);
    return !ok;
}

int main(int argc, char **argv) {
    if (argc == 3 && !strcmp(argv[1], "--reader")) return consume(atoi(argv[2]));
    if (argc != 2) { printf("usage: stream_wc FILE\n"); return 1; }
    int fd = open(argv[1], O_RDONLY);
    if (fd < 0) { printf("stream_wc: cannot open input\n"); return 1; }
    char pid[20];
    snprintf(pid, sizeof(pid), "%d", rmi_process_self());
    char *args[] = { "--reader", pid, NULL };
    int child = rmi_process_spawn(argv[0], args);
    int id = child > 0 ? rmi_stream_create(child) : RMI_ERR_NOENT;
    int ok = id > 0 && produce(id, fd) == 0;
    if (id > 0) {
        if (ok) ok = rmi_stream_finish(id) == RMI_OK;
        else rmi_stream_abort(id);
    }
    close(fd);
    if (id <= 0 && child > 0) rmi_process_kill(child);
    int status = -1;
    if (child > 0 && rmi_process_wait(child, &status) < 0) ok = 0;
    if (!ok || status != 0) printf("stream_wc: transfer failed\n");
    return !ok || status != 0;
}
