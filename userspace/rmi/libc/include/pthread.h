// SPDX-License-Identifier: MIT
#ifndef LUOS_PTHREAD_H
#define LUOS_PTHREAD_H

#include <rmi/thread.h>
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
typedef struct rmi_mutex pthread_mutex_t;
typedef struct rmi_cond pthread_cond_t;
typedef unsigned int pthread_once_t;
#define PTHREAD_ONCE_INIT 0u
/* Only NULL (default attributes) is supported. */
typedef struct luos_thread_attr pthread_attr_t;
typedef struct luos_mutex_attr pthread_mutexattr_t;
typedef struct luos_cond_attr pthread_condattr_t;
#define PTHREAD_MUTEX_INITIALIZER RMI_MUTEX_INITIALIZER
#define PTHREAD_COND_INITIALIZER RMI_COND_INITIALIZER
#define PTHREAD_CANCELED RMI_THREAD_CANCELED
int pthread_create(pthread_t *, const pthread_attr_t *, void *(*)(void *), void *);
int pthread_join(pthread_t, void **);
pthread_t pthread_self(void);
int pthread_equal(pthread_t, pthread_t);
void pthread_exit(void *) __attribute__((noreturn));
int pthread_mutex_init(pthread_mutex_t *, const pthread_mutexattr_t *);
int pthread_mutex_destroy(pthread_mutex_t *);
int pthread_mutex_lock(pthread_mutex_t *);
int pthread_mutex_trylock(pthread_mutex_t *);
int pthread_mutex_unlock(pthread_mutex_t *);
int pthread_cond_init(pthread_cond_t *, const pthread_condattr_t *);
int pthread_cond_destroy(pthread_cond_t *);
int pthread_cond_wait(pthread_cond_t *, pthread_mutex_t *);
int pthread_cond_signal(pthread_cond_t *);
int pthread_cond_broadcast(pthread_cond_t *);
int pthread_once(pthread_once_t *, void (*)(void));
#ifdef __cplusplus
}
#endif
#endif
