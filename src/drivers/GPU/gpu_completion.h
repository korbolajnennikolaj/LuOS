/* SPDX-License-Identifier: MIT */
#ifndef LUOS_GPU_COMPLETION_H
#define LUOS_GPU_COMPLETION_H

#include "kernel/scheduler/scheduler.h"

/* A wake is only a hint. Reused ring and direct-call slots can receive
 * a delayed wake for a previous completion. The producer publishes the
 * result with release ordering; consumers recheck without resubmitting. */
static inline int gpu_wait_completion(volatile int *done, uint32_t timeout_ms) {
    const uint64_t start = scheduler_ticks();
    struct task *self = current_task();
    for (;;) {
        if (__atomic_load_n(done, __ATOMIC_ACQUIRE)) return 0;
        if (!self || self->is_idle || __atomic_load_n(&self->kill_pending, __ATOMIC_RELAXED)) return -1;
        /* Unsigned subtraction also works across a tick-counter wrap. */
        uint64_t elapsed = scheduler_ticks() - start;
        if (timeout_ms && elapsed >= timeout_ms)
            return __atomic_load_n(done, __ATOMIC_ACQUIRE) ? 0 : -1;
        (void)scheduler_wait((void *)done, done, timeout_ms ? timeout_ms - elapsed : 0);
    }
}
#endif
