// SPDX-License-Identifier: MIT
#include "kernel/proc/process.h"
#include <rmi/stream.h>
#include <assert.h>
#include <fcntl.h>
#include <sched.h>
#include <sys/mman.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define CAP RMI_STREAM_CAPACITY
#define NPROC 12
static struct process table[NPROC];
static _Thread_local struct process *self;
static _Thread_local int held, fail_copy;
static _Thread_local void (*oncopy)(void);
static uint8_t input[CAP * 2], output[CAP];
static int chan;
static _Atomic size_t input_bytes;
int rmi_stream_dispatch(struct process *, const struct rmi_msg *);
void rmi_stream_drop_process(struct process *);
int stream_wc_main(int argc, char **argv);
int shared_stream_main(int argc, char **argv);

static void use(int i) { self = &table[i]; }
uint64_t spin_lock_irqsave(spinlock_t *l) { assert(!held); assert(!pthread_mutex_lock(l)); held++; return 0; }
void spin_unlock_irqrestore(spinlock_t *l, uint64_t f) { assert(!f && held); held--; assert(!pthread_mutex_unlock(l)); }
struct process *proc_find_ready_pid_ref(int pid) {
    return pid >= 1 && pid <= NPROC ? &table[pid - 1] : NULL;
}
void proc_put(struct process *p) { (void)p; assert(!held); }
bool user_range_ok(uint64_t a, size_t n) { return a > 0 && a < UINTPTR_MAX - n; }
static int copy(void *dst, const void *src, size_t n) {
    assert(!held); /* no IRQ lock held over potentially faulting user copy */
    if (oncopy) { void (*fn)(void) = oncopy; oncopy = NULL; fn(); }
    if (fail_copy && --fail_copy == 0) return -1;
    memcpy(dst, src, n);
    return 0;
}
int copy_from_user(void *d, uint64_t s, size_t n) { atomic_fetch_add(&input_bytes, n); return copy(d, (const void *)(uintptr_t)s, n); }
int copy_to_user(uint64_t d, const void *s, size_t n) { return copy((void *)(uintptr_t)d, s, n); }
int rmi_doorbell(struct rmi_msg *m) { assert(self && m->ver == RMI_MSG_VERSION); return rmi_stream_dispatch(self, m); }
void rmi_sleep_ms(uint32_t ms) { usleep(ms * 1000u); }

static int pair(void) {
    use(0);
    int id = rmi_stream_create(2);
    assert(id > 0 && rmi_stream_write(id, input, 1) == RMI_ERR_AGAIN);
    use(1);
    assert(rmi_stream_accept(1, id) == id);
    return id;
}
static void leave(int id) { use(0); assert(!rmi_stream_finish(id)); use(1); assert(!rmi_stream_release(id)); }

static void wrap_and_faults(void) {
    int id = pair();
    assert(rmi_stream_read(id, output, 1) == RMI_ERR_AGAIN);
    use(2);
    assert(rmi_stream_accept(1, id) == RMI_ERR_AGAIN);
    assert(rmi_stream_write(id, input, 1) == RMI_ERR_ACCESS);
    assert(rmi_stream_release(id) == RMI_ERR_ACCESS);
    use(0);
    assert(rmi_stream_write(id, input, CAP+1) == RMI_ERR_TOOBIG);
    assert(rmi_stream_write(id, NULL, 1) == RMI_ERR_INVAL);
    assert(rmi_stream_write(id, input, 0) == RMI_ERR_INVAL);
    assert(rmi_stream_write(id, input, CAP-3) == (int)CAP-3);
    use(1);
    assert(rmi_stream_read(id, output, CAP) == (int)CAP-3);
    assert(!memcmp(input, output, CAP-3));
    use(0); /* both cursors now at CAP-3; make second physical span fail */
    fail_copy = 2;
    assert(rmi_stream_write(id, input, 20) == RMI_ERR_INVAL);
    use(1);
    assert(rmi_stream_read(id, output, 1) == RMI_ERR_AGAIN);
    use(0);
    assert(rmi_stream_write(id, input, 20) == 20);
    assert(rmi_stream_write(id, input+20, CAP) == (int)CAP-20);
    assert(rmi_stream_write(id, input, 1) == RMI_ERR_AGAIN);
    use(1);
    fail_copy = 2;
    assert(rmi_stream_read(id, output, 50) == RMI_ERR_INVAL);
    assert(rmi_stream_read(id, output, 15) == 15);
    assert(rmi_stream_read(id, output+15, CAP-15) == (int)CAP-15);
    assert(!memcmp(input, output, CAP));
    use(0);
    assert(rmi_stream_write(id, input, 17) == 17);
    assert(!rmi_stream_finish(id));
    use(1);
    assert(rmi_stream_read(id, output, CAP) == 17 && !memcmp(input, output, 17));
    assert(!rmi_stream_read(id, output, 1) && !rmi_stream_read(id, output, 1));
    assert(!rmi_stream_release(id));
    assert(rmi_stream_read(id, output, 1) == RMI_ERR_NOENT);
}

static void cancel_during_copy(void) {
    /* During a writer's reservation: reentrant same-side close is rejected;
     * its peer may cancel and cannot accidentally publish those bytes. */
    assert(rmi_stream_finish(chan) == RMI_ERR_AGAIN);
    use(1);
    assert(!rmi_stream_release(chan));
    use(0);
}
static void finish_during_read(void) {
    assert(rmi_stream_release(chan) == RMI_ERR_AGAIN);
    use(0);
    assert(!rmi_stream_finish(chan));
    use(1);
}

static void teardown(void) {
    int id = pair(); chan = id;
    use(0);
    oncopy = cancel_during_copy;
    assert(rmi_stream_write(id, input, 11) == RMI_ERR_CLOSED);
    assert(!rmi_stream_finish(id));
    id = pair(); chan = id;
    use(0); assert(rmi_stream_write(id, input, 31) == 31);
    use(1); oncopy = finish_during_read;
    assert(rmi_stream_read(id, output, CAP) == 31);
    assert(!rmi_stream_read(id, output, 1));
    assert(!rmi_stream_release(id));
    id = pair();
    use(0); assert(rmi_stream_write(id, input, 31) == 31);
    rmi_stream_drop_process(self); /* abnormal writer termination: never clean EOF */
    use(1); assert(rmi_stream_read(id, output, CAP) == 31);
    assert(rmi_stream_read(id, output, CAP) == RMI_ERR_CLOSED);
    assert(!rmi_stream_release(id));
    use(0);
    id = rmi_stream_create(2); assert(id > 0);
    rmi_stream_drop_process(&table[1]);   /* target disappeared BEFORE accept */
    use(1); assert(rmi_stream_accept(1, id) == RMI_ERR_AGAIN);
    use(0); assert(rmi_stream_write(id, input, 1) == RMI_ERR_CLOSED);
    assert(!rmi_stream_abort(id));
    table[1].threads = 0;
    assert(rmi_stream_create(2) == RMI_ERR_NOENT);
    table[1].threads = 1;
    id = rmi_stream_create(2);
    assert(id > 0); rmi_stream_drop_process(self);
    use(1); assert(rmi_stream_accept(1, id) == RMI_ERR_AGAIN);
    use(0); assert(rmi_stream_create(9999) == RMI_ERR_NOENT);
    id = pair(); use(0); assert(!rmi_stream_abort(id));
    use(1); assert(rmi_stream_read(id, output, CAP) == RMI_ERR_CLOSED);
    assert(!rmi_stream_release(id));
}

static void quotas(void) {
    int id[16];
    for (int i = 0; i < 16; i++) {
        use(2+i/4);
        id[i] = rmi_stream_create(2);
        assert(id[i] > 0);
    }
    use(2); assert(rmi_stream_create(2) == RMI_ERR_NOSPACE);
    use(8); assert(rmi_stream_create(2) == RMI_ERR_NOSPACE);
    use(1);
    for (int i = 0; i < 4; i++) assert(rmi_stream_accept(3, 0) == id[i]); /* oldest */
    assert(rmi_stream_accept(4, 0) == RMI_ERR_NOSPACE);
    for (int i = 0; i < 4; i++) assert(!rmi_stream_release(id[i]));
    for (int i = 0; i < 16; i++) { use(2+i/4); assert(!rmi_stream_finish(id[i])); }
    int fresh = pair(); assert(fresh > id[15]); leave(fresh);
}

#define TOTAL (1024u * 1024u + 123u)
static uint8_t pattern(unsigned i) { return (uint8_t)((i * 43u) ^ (i >> 7)); }
static void *consumer(void *arg) {
    int id = *(int *)arg;
    use(1);
    assert(rmi_stream_accept(1, id) == id);
    uint8_t b[743];
    unsigned off = 0;
    for (;;) {
        int n = rmi_stream_read(id, b, sizeof(b));
        if (n == RMI_ERR_AGAIN) { sched_yield(); continue; }
        if (!n) break;
        assert(n > 0);
        for (int i = 0; i < n; i++) assert(b[i] == pattern(off++));
        if ((off % 17) == 0) usleep(100);
    }
    assert(off == TOTAL && !rmi_stream_release(id));
    return NULL;
}
static void threaded(void) {
    use(0); int id = rmi_stream_create(2);
    assert(id > 0);
    pthread_t t; assert(!pthread_create(&t, NULL, consumer, &id));
    uint8_t b[3079];
    unsigned off = 0;
    while (off < TOTAL) {
        unsigned n = TOTAL - off < sizeof(b) ? TOTAL - off : sizeof(b);
        for (unsigned i = 0; i < n; i++) b[i] = pattern(off+i);
        for (unsigned i = 0; i < n;) {
            int k = rmi_stream_write(id, b+i, n-i);
            if (k == RMI_ERR_AGAIN) { sched_yield(); continue; }
            assert(k > 0); i += (unsigned)k;
        }
        off += n;
        if ((off % 19) == 0) usleep(100);
    }
    assert(!rmi_stream_finish(id)); assert(!pthread_join(t, NULL));
}

/* Host adapter for running the real two-process example entry point.
 * Only spawning/sleep/process identity/syscall trap and file I/O differ. */
static pthread_t child;
static char *child_args[6];
static int child_argc;
static int (*example)(int, char **) = stream_wc_main;
static int status;
void rmi_arena_reset(void) {}
int rmi_process_self(void) { return self->pid; }
static void *child_main(void *unused) {
    (void)unused; use(1); status = example(child_argc, child_args);
    rmi_stream_drop_process(self);
    return NULL;
}
int rmi_process_spawn(const char *path, char *const argv[]) {
    child_args[0] = (char *)path;
    child_argc = 1;
    while (*argv) {
        assert(child_argc < 5);
        child_args[child_argc++] = *argv++;
    }
    child_args[child_argc] = NULL;
    assert(!pthread_create(&child, NULL, child_main, NULL));
    return 2;
}
int rmi_process_wait(int pid, int *out) { assert(pid == 2 && !pthread_join(child, NULL)); *out = status; return pid; }
int rmi_process_kill(int pid) { (void)pid; abort(); } /* not used on success */

/* Only the combined example adapter: two distinct host mmaps of one
 * tempfile. The independent tests/shared suite exercises the real LuOS
 * map implementation and checks physical identity and permission bits. */
static FILE *backing;
static int public_read;
static void *rw_view;
rmi_space_t rmi_import(rmi_space_kind_t k, const char *name) {
    assert(k == RMI_GLOBAL && !strcmp(name, "demo.shared_stream.1")); return 1;
}
int rmi_unload(rmi_space_t sp) {
    assert(sp == 1 && self == &table[0]); fclose(backing); return 0;
}
int rmi_access_set(rmi_space_t sp, const char *name, int mode) {
    assert(sp == 1 && self == &table[0] && !strcmp(name, "slot") && mode == RMI_ACCESS_PUBLIC_READ);
    public_read = 1; return 0;
}
long rmi_syscall3(long nr, long arg, long b, long c) {
    const struct rmi_msg *m = (const struct rmi_msg *)arg;
    assert(nr == 0x4C554F53L && !b && !c && m->op == RMI_OP_SHARED_VIEW && m->ver == RMI_MSG_VERSION);
    assert(m->space == 1 && !strcmp(m->name, "slot") && m->aux[1] == 16384);
    if (m->aux[0] == RMI_SHARED_CREATE) {
        assert(!backing && self == &table[0]);
        backing = tmpfile(); assert(backing && !ftruncate(fileno(backing), 16384)); return 0;
    }
    int rw = m->aux[0] == RMI_SHARED_RW;
    assert((rw && self == &table[0]) || (!rw && public_read && self == &table[1]));
    void *view = mmap(NULL, 16384, PROT_READ | (rw ? PROT_WRITE : 0), MAP_SHARED, fileno(backing), 0);
    assert(view != MAP_FAILED);
    if (rw) rw_view = view; else assert(view != rw_view);
    return (long)view;
}
int rmi_vm_unmap(void *p, uint64_t n) { assert(n == 16384); return munmap(p, n); }

int main(int argc, char **argv) {
    for (int i = 0; i < NPROC; i++) table[i] = (struct process){i+1, PROC_ABI_RMI, 1, 0};
    for (unsigned i = 0; i < CAP; i++) input[i] = pattern(i);
    use(0);
    if (argc == 2 && !strcmp(argv[1], "--shared")) {
        example = shared_stream_main;
        int rc = example(1, argv);
        assert(!rc && atomic_load(&input_bytes) == 772); /* 64 READY+ACK pairs, one initial ACK */
        puts("PASS: 772 control FIFO bytes enqueued; no shared payload entered the FIFO");
        return 0;
    }
    if (argc == 2) return stream_wc_main(argc, argv);
    wrap_and_faults(); teardown(); quotas(); threaded();
    puts("PASS: stream lifecycle, bounds, wrap rollback, concurrent FIFO integrity (1048699 bytes)");
    return 0;
}
