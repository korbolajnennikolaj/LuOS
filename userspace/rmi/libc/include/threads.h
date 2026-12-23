// SPDX-License-Identifier: MIT
#ifndef LUOS_NATIVE_THREADS_H
#define LUOS_NATIVE_THREADS_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
typedef uint32_t tss_t;
typedef void (*tss_dtor_t)(void *);
enum { thrd_success=0, thrd_busy=1, thrd_error=2, thrd_nomem=3, thrd_timedout=4 };
#define TSS_DTOR_ITERATIONS 4
int tss_create(tss_t *,tss_dtor_t);
void tss_delete(tss_t);
void *tss_get(tss_t);
int tss_set(tss_t,void *);
#ifdef __cplusplus
}
#endif
#endif
