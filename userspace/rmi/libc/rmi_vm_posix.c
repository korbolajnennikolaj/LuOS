// SPDX-License-Identifier: MIT
#include "rmi_sys.h"
#include "rmi_thread_state.h"
#include <sys/mman.h>
#include <sys/utsname.h>
#include <rmi/scheduler.h>
#include <errno.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define VM_PAGE 4096u
#define VM_MAX (1ull<<30)
struct vm_record {uintptr_t base;size_t len;struct vm_record *next;};
static struct vm_record *vm_records;
static unsigned vm_gate;
static size_t page_length(size_t n){if(!n||n>VM_MAX)return 0;return (n+VM_PAGE-1)&~(size_t)(VM_PAGE-1);}
static int native_errno(int e){return e==RMI_ERR_BUSY?EBUSY:e==RMI_ERR_NOMEM?ENOMEM:EINVAL;}
static struct vm_record **find_record(uintptr_t start,size_t len){
    struct vm_record **p=&vm_records;
    for(;*p;p=&(*p)->next){struct vm_record *r=*p;if(start>=r->base&&start-r->base<=r->len&&len<=r->len-(start-r->base))return p;}
    return NULL;
}
void *mmap(void *hint,size_t len,int prot,int flags,int fd,off_t offset){
    (void)hint;len=page_length(len);
    if(!len){errno=EINVAL;return MAP_FAILED;}
    if(prot!=(PROT_READ|PROT_WRITE)||(flags&~(MAP_PRIVATE|MAP_ANONYMOUS|MAP_NORESERVE|MAP_STACK))||
       (flags&(MAP_PRIVATE|MAP_ANONYMOUS))!=(MAP_PRIVATE|MAP_ANONYMOUS)||fd!=-1||offset){errno=EOPNOTSUPP;return MAP_FAILED;}
    struct vm_record *r=malloc(sizeof(*r));if(!r){errno=ENOMEM;return MAP_FAILED;}
    void *base=rmi_vm_map(len);if(!base){free(r);errno=ENOMEM;return MAP_FAILED;}
    r->base=(uintptr_t)base;r->len=len;rmi_runtime_lock(&vm_gate);r->next=vm_records;vm_records=r;rmi_runtime_unlock(&vm_gate);return base;
}
void *mmap64(void *hint,size_t len,int prot,int flags,int fd,off_t offset){return mmap(hint,len,prot,flags,fd,offset);}
int munmap(void *addr,size_t len){
    uintptr_t base=(uintptr_t)addr;len=page_length(len);
    if(!len||!base||(base&(VM_PAGE-1))){errno=EINVAL;return -1;}
    rmi_runtime_lock(&vm_gate);struct vm_record **p=find_record(base,len);
    if(!p){rmi_runtime_unlock(&vm_gate);errno=EINVAL;return -1;}
    struct vm_record *r=*p;size_t prefix=base-r->base,tail=r->len-prefix-len;
    struct vm_record *split=NULL;
    if(prefix&&tail&&! (split=malloc(sizeof(*split)))){rmi_runtime_unlock(&vm_gate);errno=ENOMEM;return -1;}
    int e=rmi_vm_unmap(addr,len);
    if(e){free(split);rmi_runtime_unlock(&vm_gate);errno=native_errno(e);return -1;}
    if(prefix&&tail){split->base=base+len;split->len=tail;split->next=r->next;r->next=split;r->len=prefix;}
    else if(prefix)r->len=prefix;
    else if(tail){r->base=base+len;r->len=tail;}
    else{*p=r->next;free(r);}
    rmi_runtime_unlock(&vm_gate);return 0;
}
void *mremap(void *addr,size_t oldlen,size_t newlen,int flags,...){
    uintptr_t base=(uintptr_t)addr;oldlen=page_length(oldlen);newlen=page_length(newlen);
    if(!oldlen||!newlen||!base||(base&(VM_PAGE-1))||(flags&~MREMAP_MAYMOVE)){errno=EINVAL;return MAP_FAILED;}
    rmi_runtime_lock(&vm_gate);struct vm_record **p=find_record(base,oldlen);
    if(!p||(*p)->base!=base||(*p)->len!=oldlen){rmi_runtime_unlock(&vm_gate);errno=EINVAL;return MAP_FAILED;}
    struct vm_record *r=*p;
    if(newlen==oldlen){rmi_runtime_unlock(&vm_gate);return addr;}
    if(newlen<oldlen){int e=rmi_vm_unmap((void*)(base+newlen),oldlen-newlen);if(e){rmi_runtime_unlock(&vm_gate);errno=native_errno(e);return MAP_FAILED;}r->len=newlen;rmi_runtime_unlock(&vm_gate);return addr;}
    if(!(flags&MREMAP_MAYMOVE)){rmi_runtime_unlock(&vm_gate);errno=ENOMEM;return MAP_FAILED;}
    void *next=rmi_vm_map(newlen);if(!next){rmi_runtime_unlock(&vm_gate);errno=ENOMEM;return MAP_FAILED;}
    memcpy(next,addr,oldlen);int e=rmi_vm_unmap(addr,oldlen);
    if(e){(void)rmi_vm_unmap(next,newlen);rmi_runtime_unlock(&vm_gate);errno=native_errno(e);return MAP_FAILED;}
    r->base=(uintptr_t)next;r->len=newlen;rmi_runtime_unlock(&vm_gate);return next;
}
static long config_value(const char *space,const char *name){
    rmi_space_t s=rmi_import(RMI_NAMED,space);rmi_value_t v={0};
    if(!s||rmi_get(s,name,&v)!=RMI_OK||v.type!=RMI_INT||v.u.i<0){errno=EIO;return -1;}
    return (long)v.u.i;
}
long sysconf(int name){
    switch(name){
    case _SC_PAGESIZE:return config_value("memory","page_size");
    case _SC_NPROCESSORS_CONF:case _SC_NPROCESSORS_ONLN:return rmi_scheduler_cores();
    case _SC_PHYS_PAGES:return config_value("memory","total_pages");
    case _SC_AVPHYS_PAGES:return config_value("memory","free_pages");
    case _SC_OPEN_MAX:return 256; /* PROC_MAX_FDS in this native ABI. */
    case _SC_CLK_TCK:return 1000; /* Kernel scheduler tick is a millisecond. */
    case _SC_LEVEL1_DCACHE_LINESIZE:{unsigned a,b,c,d;__asm__ volatile("cpuid":"=a"(a),"=b"(b),"=c"(c),"=d"(d):"a"(1),"c"(0));unsigned n=((b>>8)&255u)*8u;if(n)return n;break;}
    default:break;
    }errno=EINVAL;return -1;
}
int uname(struct utsname *u){
    if(!u){errno=EFAULT;return -1;}
    rmi_space_t k=rmi_import(RMI_NAMED,"kernel");rmi_value_t v={0};
    if(!k||rmi_get(k,"version",&v)!=RMI_OK||v.type!=RMI_STR){errno=EIO;return -1;}
    memset(u,0,sizeof(*u));strlcpy(u->sysname,"LuOS",sizeof(u->sysname));strlcpy(u->nodename,"localhost",sizeof(u->nodename));
    strlcpy(u->release,v.u.s,sizeof(u->release));strlcpy(u->version,v.u.s,sizeof(u->version));strlcpy(u->machine,"x86_64",sizeof(u->machine));return 0;
}
