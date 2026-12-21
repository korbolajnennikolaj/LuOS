#ifndef MAX
#define MAX(a,b) ((a) > (b) ? (a) : (b))
#endif
/* Host only. Keep real atomic spinlocks; skip privileged mask/restore. */
#define spin_lock_irqsave kernel_spin_lock_irqsave
#define spin_unlock_irqrestore kernel_spin_unlock_irqrestore
#include "kernel/scheduler/spinlock.h"
#undef spin_lock_irqsave
#undef spin_unlock_irqrestore
static inline uint64_t spin_lock_irqsave(spinlock_t *l) { spin_lock(l); return 0; }
static inline void spin_unlock_irqrestore(spinlock_t *l, uint64_t fl) { (void)fl; spin_unlock(l); }
