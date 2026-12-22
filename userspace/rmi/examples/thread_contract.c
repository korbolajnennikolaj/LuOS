// SPDX-License-Identifier: MIT

#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include "rmi_sys.h"

#define CHECK(expr) do { if (!(expr)) { printf("thread_contract: FAIL line %d\n", __LINE__); return 1; } } while (0)
static pthread_mutex_t mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t cv = PTHREAD_COND_INITIALIZER;
static int arrivals, gate, counter;
static unsigned core[2];
static pthread_key_t key;
static unsigned destroyed;
static pthread_once_t once = PTHREAD_ONCE_INIT;
static pthread_once_t abandoned_once = PTHREAD_ONCE_INIT;
static unsigned initialized, retried;
static void init(void) {
    ++initialized;
    rmi_sleep_ms(5);
}
static void retry_init(void) {
    ++retried;
}
static void abandon_init(void) {
    pthread_exit((void *)29);
}
static void *abandon_worker(void *arg) {
    (void)arg;
    (void)pthread_once(&abandoned_once, abandon_init);
    return NULL;
}
static void destructor(void *p) {
    if (p) __atomic_add_fetch(&destroyed, 1, __ATOMIC_RELAXED);
}
static unsigned apic_id(void) {
    unsigned a=1,b,c,d;
    __asm__ volatile ("cpuid" : "+a"(a),"=b"(b),"=c"(c),"=d"(d));
    return b >> 24;
}

static void *worker(void *arg) {
    uintptr_t idx = (uintptr_t)arg;
    rmi_value_t text;
    char tag[2] = {(char)('A' + idx), 0};
    rmi_arena_reset();
    if (rmi_value_set_str(&text,tag) != RMI_OK) return NULL;
    if (pthread_setspecific(key, (void *)(idx + 1))) return NULL;
    errno = 99 + (int)idx;
    core[idx] = apic_id();
    pthread_mutex_lock(&mutex);
    ++arrivals;
    pthread_cond_broadcast(&cv);
    while (!gate) if (pthread_cond_wait(&cv, &mutex)) return NULL;
    pthread_mutex_unlock(&mutex);
    if (errno != 99 + (int)idx || strcmp(tag,text.u.s) ||
        (uintptr_t)pthread_getspecific(key) != idx + 1) return NULL;
    if (pthread_once(&once, init) || initialized != 1) return NULL;
    for (unsigned i = 0; i < 250; i++) {
        char *buf = malloc(100 + i);
        if (!buf) return NULL;
        memset(buf, 'a', 100+i);
        if (pthread_mutex_lock(&mutex)) return NULL;
        ++counter;
        if (pthread_mutex_unlock(&mutex)) return NULL;
        free(buf);
    }
    return (void *)(idx + 7);
}

static void *cancel_worker(void *arg) {
    (void)arg;
    for (;;) { rmi_thread_testcancel(); rmi_yield(); }
    __builtin_unreachable();
}

static pthread_t shared_target;
static unsigned release_target;
struct join_result { int error; void *value; };
static struct join_result contested[2];
static void *target_worker(void *arg) {
    while (!__atomic_load_n(&release_target, __ATOMIC_ACQUIRE)) rmi_yield();
    return arg;
}
static void *join_worker(void *ptr) {
    struct join_result *r = ptr;
    r->error = pthread_join(shared_target, &r->value);
    return NULL;
}
static int race_join(void) {
    pthread_t a, b;
    if (pthread_create(&shared_target, NULL, target_worker, (void *)61) ||
        pthread_create(&a, NULL, join_worker, &contested[0]) ||
        pthread_create(&b, NULL, join_worker, &contested[1])) return 0;
    __atomic_store_n(&release_target, 1, __ATOMIC_RELEASE);
    if (pthread_join(a, NULL) || pthread_join(b, NULL)) return 0;
    unsigned good = 0, rejected = 0;
    for (unsigned i = 0; i < 2; i++) {
        good += contested[i].error == 0 && contested[i].value == (void *)61;
        rejected += contested[i].error == EBUSY || contested[i].error == ESRCH;
    }
    return good == 1 && rejected == 1;
}

int main(void) {
    static uint32_t word;
    pthread_t workers[2];
    void *result;
    CHECK(rmi_futex_wait(&word, 1, 0) == EAGAIN);
    CHECK(rmi_futex_wait(&word, 0, 5) == ETIMEDOUT);
    CHECK(rmi_futex_wake(&word, -1) == -EINVAL);
    CHECK(pthread_join(pthread_self(), NULL) == EDEADLK);
    CHECK(pthread_mutex_lock(&mutex) == 0);
    CHECK(pthread_mutex_trylock(&mutex) == EBUSY);
    CHECK(pthread_mutex_unlock(&mutex) == 0);
    CHECK(!pthread_key_create(&key, destructor));
    CHECK(!pthread_getspecific(key));
    errno = 14;
    for (uintptr_t i=0; i<2; ++i) CHECK(!pthread_create(&workers[i], NULL, worker, (void *)i));
    CHECK(!pthread_equal(workers[0], workers[1]));
    CHECK(!pthread_mutex_lock(&mutex));
    while (arrivals != 2) CHECK(!pthread_cond_wait(&cv, &mutex));
    gate = 1;
    CHECK(!pthread_cond_broadcast(&cv));
    CHECK(!pthread_mutex_unlock(&mutex));
    for (uintptr_t i=0; i<2; ++i) {
        CHECK(!pthread_join(workers[i], &result) && (uintptr_t)result == 7 + i);
        CHECK(pthread_join(workers[i], NULL) == ESRCH);
    }
    CHECK(counter == 500 && errno == 14 && destroyed == 2 && initialized == 1);
    CHECK(!pthread_key_delete(key));
    CHECK(pthread_setspecific(key, (void *)1) == EINVAL);
    CHECK(!pthread_create(&workers[0], NULL, cancel_worker, NULL));
    CHECK(!rmi_thread_cancel(workers[0]));
    CHECK(!pthread_join(workers[0], &result) && result == RMI_THREAD_CANCELED);
    CHECK(race_join());
    CHECK(!pthread_create(&workers[0], NULL, abandon_worker, NULL));
    CHECK(!pthread_join(workers[0], &result) && result == (void *)29);
    CHECK(!pthread_once(&abandoned_once, retry_init));
    CHECK(!pthread_once(&abandoned_once, retry_init) && retried == 1);
    printf("thread_contract: PASS counter=%d worker_apic_ids=%u,%u\n", counter, core[0], core[1]);
    return 0;
}
