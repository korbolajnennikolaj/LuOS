/* Host stand-ins. Only the production stream translation unit includes
 * this path; the kernel build still sees src/kernel/proc/process.h. */
#ifndef STREAM_HOST_PROCESS_H
#define STREAM_HOST_PROCESS_H
#include <pthread.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
typedef pthread_mutex_t spinlock_t;
#define SPINLOCK_INIT PTHREAD_MUTEX_INITIALIZER
uint64_t spin_lock_irqsave(spinlock_t *);
void spin_unlock_irqrestore(spinlock_t *, uint64_t);
#define PROC_ABI_RMI 1
struct process { int pid, abi, threads, exiting; };
struct process *proc_find_ready_pid_ref(int);
void proc_put(struct process *);
bool user_range_ok(uint64_t, size_t);
int copy_from_user(void *, uint64_t, size_t);
int copy_to_user(uint64_t, const void *, size_t);
#endif
