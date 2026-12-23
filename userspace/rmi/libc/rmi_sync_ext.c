// SPDX-License-Identifier: MIT
#include <pthread.h>
#include <semaphore.h>
#include <errno.h>
#include <stdint.h>
#include <limits.h>

/* The transport supplies process-private futex waits in milliseconds. Use
 * ceil rather than floor so a future absolute deadline never becomes the
 * transport's unbounded timeout of zero. Large deadlines are chunked. */
static int remaining(clockid_t clock,const struct timespec *when,uint32_t *ms) {
    struct timespec now;
    if(clock_gettime(clock,&now))return errno;
    if(when->tv_sec<now.tv_sec||(when->tv_sec==now.tv_sec&&when->tv_nsec<=now.tv_nsec))return ETIMEDOUT;
    uint64_t sec=(uint64_t)when->tv_sec-(uint64_t)now.tv_sec;
    long ns=when->tv_nsec-now.tv_nsec;if(ns<0){--sec;ns+=1000000000L;}
    if(sec>UINT32_MAX/1000u){*ms=UINT32_MAX;return 0;}
    uint64_t total=sec*1000u+((uint64_t)ns+999999u)/1000000u;
    *ms=total>UINT32_MAX?UINT32_MAX:(uint32_t)total;
    if(!*ms)*ms=1;
    return 0;
}
static int valid_deadline(clockid_t id,const struct timespec *t){
    return t&&t->tv_nsec>=0&&t->tv_nsec<1000000000L&&(id==CLOCK_MONOTONIC||id==CLOCK_REALTIME);
}
int pthread_cond_clockwait(pthread_cond_t *c,pthread_mutex_t *m,clockid_t id,const struct timespec *when){
    if(!c||!m||!valid_deadline(id,when))return EINVAL;
    uint32_t seq=__atomic_load_n(&c->sequence,__ATOMIC_ACQUIRE);int r=pthread_mutex_unlock(m);if(r)return r;
    for(;;){uint32_t timeout=0;r=remaining(id,when,&timeout);if(r)break;
        r=rmi_futex_wait(&c->sequence,seq,timeout);
        if(r==ETIMEDOUT&&__atomic_load_n(&c->sequence,__ATOMIC_ACQUIRE)==seq)continue;
        if(r==EAGAIN||r==EINTR)r=0;
        break;
    }
    int acquired=pthread_mutex_lock(m);return acquired?acquired:r;
}
int pthread_cond_timedwait(pthread_cond_t *c,pthread_mutex_t *m,const struct timespec *when){return pthread_cond_clockwait(c,m,CLOCK_REALTIME,when);}

/* Process-private, default reader-preferred rwlock. The first 32 bits are
 * shared by the compact SDK and the GNU x86-64 ABI. */
#define RW_WRITER 0x80000000u
int pthread_rwlock_init(pthread_rwlock_t *r,const pthread_rwlockattr_t *attr){if(!r)return EINVAL;if(attr)return EOPNOTSUPP;r->word=0;return 0;}
int pthread_rwlock_destroy(pthread_rwlock_t *r){return !r?EINVAL:__atomic_load_n(&r->word,__ATOMIC_ACQUIRE)?EBUSY:0;}
static int rw_try(pthread_rwlock_t *r,int writer){
    if(!r)return EINVAL;
    uint32_t v=__atomic_load_n(&r->word,__ATOMIC_ACQUIRE);
    do {if(writer?v!=0:(v&RW_WRITER)!=0)return EBUSY;if(!writer&&v==RW_WRITER-1)return EAGAIN;}
    while(!__atomic_compare_exchange_n(&r->word,&v,writer?RW_WRITER:v+1,0,__ATOMIC_ACQUIRE,__ATOMIC_RELAXED));return 0;
}
static int rw_lock(pthread_rwlock_t *r,int writer){
    for(;;){int e=rw_try(r,writer);if(e!=EBUSY)return e;
        uint32_t seq=__atomic_load_n(&r->word,__ATOMIC_ACQUIRE);
        if(writer?seq==0:!(seq&RW_WRITER))continue;
        e=rmi_futex_wait(&r->word,seq,0);if(e&&e!=EAGAIN&&e!=EINTR)return e;
    }
}
int pthread_rwlock_tryrdlock(pthread_rwlock_t *r){return rw_try(r,0);}
int pthread_rwlock_trywrlock(pthread_rwlock_t *r){return rw_try(r,1);}
int pthread_rwlock_rdlock(pthread_rwlock_t *r){return rw_lock(r,0);}
int pthread_rwlock_wrlock(pthread_rwlock_t *r){return rw_lock(r,1);}
int pthread_rwlock_unlock(pthread_rwlock_t *r){
    if(!r)return EINVAL;
    uint32_t v=__atomic_load_n(&r->word,__ATOMIC_ACQUIRE),next;
    do {if(!v)return EPERM;next=v==RW_WRITER?0:v-1;}while(!__atomic_compare_exchange_n(&r->word,&v,next,0,__ATOMIC_RELEASE,__ATOMIC_RELAXED));
    if(!next){int e=rmi_futex_wake(&r->word,INT_MAX);if(e<0)return -e;}return 0;
}

/* POSIX semaphores (process-private only). */
static int sem_error(int e){errno=e;return -1;}
int sem_init(sem_t *s,int shared,unsigned value){if(!s||value>INT_MAX)return sem_error(EINVAL);if(shared)return sem_error(ENOSYS);s->count=value;return 0;}
int sem_destroy(sem_t *s){return s?0:sem_error(EINVAL);}
int sem_trywait(sem_t *s){
    if(!s)return sem_error(EINVAL);
    uint32_t v=__atomic_load_n(&s->count,__ATOMIC_ACQUIRE);
    do {if(!v)return sem_error(EAGAIN);}while(!__atomic_compare_exchange_n(&s->count,&v,v-1,0,__ATOMIC_ACQUIRE,__ATOMIC_RELAXED));return 0;
}
static int sem_wait_impl(sem_t *s,const struct timespec *when){
    for(;;){if(!sem_trywait(s))return 0;if(errno!=EAGAIN)return -1;
        uint32_t ms=0;if(when){int r=remaining(CLOCK_REALTIME,when,&ms);if(r)return sem_error(r);}
        int r=rmi_futex_wait(&s->count,0,ms);if(r==ETIMEDOUT||r==EAGAIN||!r)continue;return sem_error(r);
    }
}
int sem_wait(sem_t *s){return sem_wait_impl(s,0);}
int sem_timedwait(sem_t *s,const struct timespec *when){if(!valid_deadline(CLOCK_REALTIME,when))return sem_error(EINVAL);return sem_wait_impl(s,when);}
int sem_post(sem_t *s){
    if(!s)return sem_error(EINVAL);
    uint32_t v=__atomic_load_n(&s->count,__ATOMIC_RELAXED);
    do {if(v==INT_MAX)return sem_error(EOVERFLOW);}while(!__atomic_compare_exchange_n(&s->count,&v,v+1,0,__ATOMIC_RELEASE,__ATOMIC_RELAXED));
    int r=rmi_futex_wake(&s->count,1);return r<0?sem_error(-r):0;
}
int sem_getvalue(sem_t *s,int *out){if(!s||!out)return sem_error(EINVAL);*out=(int)__atomic_load_n(&s->count,__ATOMIC_ACQUIRE);return 0;}

/* Native scheduler does not expose a POSIX real-time priority class to
 * unprivileged processes. Report that instead of granting fake RT policy. */
int sched_get_priority_min(int policy){if(policy==SCHED_OTHER)return 0;errno=EINVAL;return -1;}
int sched_get_priority_max(int policy){return sched_get_priority_min(policy);}
int pthread_setschedparam(pthread_t t,int policy,const struct sched_param *param){
    if(!t||!param)return EINVAL;
    if(policy==SCHED_FIFO||policy==SCHED_RR)return EPERM;
    if(policy!=SCHED_OTHER||param->sched_priority!=0)return EINVAL;
    return pthread_equal(t,pthread_self())?0:EOPNOTSUPP;
}
