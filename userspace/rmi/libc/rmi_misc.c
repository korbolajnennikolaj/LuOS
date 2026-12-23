// SPDX-License-Identifier: MIT
#include "rmi_thread_state.h"
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <pthread.h>
#include <threads.h>

char *strchrnul(const char *s,int c){unsigned char v=(unsigned char)c;while(*s&&(unsigned char)*s!=v)++s;return (char*)s;}
size_t strlcpy(char *dst,const char *src,size_t cap){size_t n=strlen(src);if(cap){size_t k=n<cap-1?n:cap-1;memcpy(dst,src,k);dst[k]=0;}return n;}
size_t strlcat(char *dst,const char *src,size_t cap){size_t n=0;while(n<cap&&dst[n])++n;size_t len=strlen(src);if(n==cap)return cap+len;strlcpy(dst+n,src,cap-n);return n+len;}
int tss_create(tss_t *key,tss_dtor_t fn){int r=pthread_key_create(key,fn);return r==0?thrd_success:r==ENOMEM?thrd_nomem:thrd_error;}
void tss_delete(tss_t key){(void)pthread_key_delete(key);}
void *tss_get(tss_t key){return pthread_getspecific(key);}
int tss_set(tss_t key,void *value){int r=pthread_setspecific(key,value);return r==0?thrd_success:r==ENOMEM?thrd_nomem:thrd_error;}
__attribute__((noreturn)) void __stack_chk_fail(void){abort();}
__attribute__((noreturn)) void __stack_chk_fail_local(void){abort();}

/* GNU C++ executables register C and C++ callbacks in the same LIFO list.
 * Pure native C uses a private list, also drained in reverse registration order. */
extern int __cxa_atexit(void (*)(void*),void*,void*) __attribute__((weak));
struct atexit_record {void (*fn)(void);struct atexit_record *next;};
static struct atexit_record *head;
static unsigned gate;
static void atexit_adapter(void *p){((void(*)(void))p)();}
int atexit(void (*fn)(void)){
    if(!fn)return -1;
    if(__cxa_atexit)return __cxa_atexit(atexit_adapter,(void*)fn,NULL);
    struct atexit_record *r=malloc(sizeof(*r));if(!r)return -1;
    r->fn=fn;rmi_runtime_lock(&gate);r->next=head;head=r;rmi_runtime_unlock(&gate);return 0;
}
void rmi_run_atexit(void){
    for(;;){rmi_runtime_lock(&gate);struct atexit_record *r=head;if(r)head=r->next;rmi_runtime_unlock(&gate);if(!r)return;void(*fn)(void)=r->fn;free(r);fn();}
}
