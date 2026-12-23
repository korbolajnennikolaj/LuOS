// SPDX-License-Identifier: MIT
#ifndef LUOS_PTHREAD_H
#define LUOS_PTHREAD_H

#include <rmi/thread.h>
#include <time.h>
#include <sched.h>
#ifdef __cplusplus
extern "C" {
#endif

typedef rmi_thread_t pthread_t;
typedef uint32_t pthread_key_t;
#define PTHREAD_KEYS_MAX 128
#define PTHREAD_DESTRUCTOR_ITERATIONS 4
int pthread_key_create(pthread_key_t *, void (*)(void *));
int pthread_key_delete(pthread_key_t);
int pthread_setspecific(pthread_key_t, const void *);
void *pthread_getspecific(pthread_key_t);
/* First word remains the legacy native lock. The storage of newly
 * compiled pthread objects also matches the GNU x86-64 static profile. */
typedef struct __attribute__((aligned(8))) luos_pthread_mutex {
    uint32_t word, reserved_before_kind[3];
    int kind;
    uint32_t reserved_after_kind[5];
} pthread_mutex_t;
typedef struct rmi_cond pthread_cond_t;
typedef unsigned int pthread_once_t;
#define PTHREAD_ONCE_INIT 0u
/* Only NULL (default attributes) is supported. */
typedef struct luos_thread_attr pthread_attr_t;
typedef struct luos_mutex_attr { int type; } pthread_mutexattr_t;
typedef struct rmi_rwlock { uint32_t word; } pthread_rwlock_t;
typedef struct luos_rwlock_attr pthread_rwlockattr_t;
#define PTHREAD_MUTEX_NORMAL 0
#define PTHREAD_MUTEX_DEFAULT PTHREAD_MUTEX_NORMAL
#define PTHREAD_MUTEX_RECURSIVE 1
#define PTHREAD_MUTEX_ERRORCHECK 2
#define PTHREAD_RWLOCK_INITIALIZER {0}
typedef struct luos_cond_attr pthread_condattr_t;
#define PTHREAD_MUTEX_INITIALIZER RMI_MUTEX_INITIALIZER
#define PTHREAD_COND_INITIALIZER RMI_COND_INITIALIZER
#define PTHREAD_CANCELED RMI_THREAD_CANCELED
int pthread_create(pthread_t *, const pthread_attr_t *, void *(*)(void *), void *);
int pthread_join(pthread_t, void **);
pthread_t pthread_self(void);
int pthread_equal(pthread_t, pthread_t);
void pthread_exit(void *) __attribute__((noreturn));
int pthread_mutexattr_init(pthread_mutexattr_t *);
int pthread_mutexattr_destroy(pthread_mutexattr_t *);
int pthread_mutexattr_settype(pthread_mutexattr_t *,int);
int pthread_mutexattr_gettype(const pthread_mutexattr_t *,int *);
int pthread_cancel(pthread_t);
void pthread_testcancel(void);
int pthread_setschedparam(pthread_t,int,const struct sched_param *);
int pthread_rwlock_init(pthread_rwlock_t *,const pthread_rwlockattr_t *);
int pthread_rwlock_destroy(pthread_rwlock_t *);
int pthread_rwlock_rdlock(pthread_rwlock_t *);
int pthread_rwlock_wrlock(pthread_rwlock_t *);
int pthread_rwlock_tryrdlock(pthread_rwlock_t *);
int pthread_rwlock_trywrlock(pthread_rwlock_t *);
int pthread_rwlock_unlock(pthread_rwlock_t *);
int pthread_mutex_init(pthread_mutex_t *, const pthread_mutexattr_t *);
int pthread_mutex_destroy(pthread_mutex_t *);
int pthread_mutex_lock(pthread_mutex_t *);
int pthread_mutex_trylock(pthread_mutex_t *);
int pthread_mutex_unlock(pthread_mutex_t *);
int pthread_cond_init(pthread_cond_t *, const pthread_condattr_t *);
int pthread_cond_destroy(pthread_cond_t *);
int pthread_cond_wait(pthread_cond_t *, pthread_mutex_t *);
int pthread_cond_timedwait(pthread_cond_t *,pthread_mutex_t *,const struct timespec *);
int pthread_cond_clockwait(pthread_cond_t *,pthread_mutex_t *,clockid_t,const struct timespec *);
int pthread_cond_signal(pthread_cond_t *);
int pthread_cond_broadcast(pthread_cond_t *);
int pthread_once(pthread_once_t *, void (*)(void));
#ifdef __cplusplus
}
#endif
#endif
