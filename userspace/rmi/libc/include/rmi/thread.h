// SPDX-License-Identifier: MIT
#ifndef LUOS_RMI_THREAD_H
#define LUOS_RMI_THREAD_H

#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

typedef struct rmi_thread *rmi_thread_t;
struct rmi_mutex { uint32_t word; };
struct rmi_cond { uint32_t sequence; };
#define RMI_MUTEX_INITIALIZER { 0 }
#define RMI_COND_INITIALIZER { 0 }
#define RMI_THREAD_CANCELED ((void *)(intptr_t)-1)

/* These operations return zero or a positive errno value. Handles are
 * process-local. Exactly one successful join consumes the handle. */
int rmi_thread_create(rmi_thread_t *out, void *(*fn)(void *), void *arg);
int rmi_thread_join(rmi_thread_t thread, void **result);
rmi_thread_t rmi_thread_self(void);
void rmi_thread_exit(void *result) __attribute__((noreturn));
int rmi_thread_cancel(rmi_thread_t thread);
void rmi_thread_testcancel(void);

int rmi_mutex_lock(struct rmi_mutex *m);
int rmi_mutex_trylock(struct rmi_mutex *m);
int rmi_mutex_unlock(struct rmi_mutex *m);
int rmi_cond_wait(struct rmi_cond *c, struct rmi_mutex *m);
int rmi_cond_signal(struct rmi_cond *c);
int rmi_cond_broadcast(struct rmi_cond *c);
/* Private futex, naturally aligned. timeout_ms=0 waits without a deadline.
 * Wake returns a nonnegative wake count, or negative errno. */
int rmi_futex_wait(uint32_t *p, uint32_t expected, uint32_t timeout_ms);
int rmi_futex_wake(uint32_t *p, int count);
#ifdef __cplusplus
}
#endif
#endif
