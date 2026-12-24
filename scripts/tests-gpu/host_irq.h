/* SPDX-License-Identifier: MIT */
/* Compile the real atomic spinlock implementation, but replace only its
 * privileged interrupt mask/unmask operations for a userspace test. */
#define spin_lock_irqsave kernel_spin_lock_irqsave
#define spin_unlock_irqrestore kernel_spin_unlock_irqrestore
/* Kernel stdint.h defines MAX; the host libc stdint.h does not. */
#ifndef MAX
#define MAX(a, b) ((a) > (b) ? (a) : (b))
#endif
#include "kernel/scheduler/spinlock.h"
#undef spin_lock_irqsave
#undef spin_unlock_irqrestore
static inline uint64_t spin_lock_irqsave(spinlock_t *lock) {
    spin_lock(lock);
    return 0;
}
static inline void spin_unlock_irqrestore(spinlock_t *lock, uint64_t flags) {
    (void)flags;
    spin_unlock(lock);
}
