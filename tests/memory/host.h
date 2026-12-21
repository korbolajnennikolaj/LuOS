// SPDX-License-Identifier: MIT
/* Single-threaded x86-64 host tests; never enter a privileged CPU path. */
#include <stdint.h>
#include <stddef.h>
extern int printf(const char *, ...);
extern void abort(void);
#define CHECK(e) do { if (!(e)) { printf("%s:%d: %s\n", __FILE__, __LINE__, #e); return 1; } } while (0)
#define SPINLOCK_H
typedef int spinlock_t;
#define SPINLOCK_INIT 0
static inline uint64_t spin_lock_irqsave(spinlock_t *l) { if ((*l)++) abort(); return 0; }
static inline void spin_unlock_irqrestore(spinlock_t *l, uint64_t f) { (void)f; if (--*l) abort(); }
#define LOGGER_H
static inline void host_log(const char *fmt, ...) { (void)fmt; }
#define LOG_DEBUG host_log
#define LOG_INFO host_log
#define LOG_WARNING host_log
#define LOG_ERROR host_log
