// SPDX-License-Identifier: MIT
/* Real RMI symbol registry, direct-view dispatch, VFS file/page lifetime and
 * MM fault/permission code. Mock only host allocation, CPU page tables and
 * unrelated kernel services; this is not a ring-3 boot test. */
#include "components/RMI/rmi_internal.h"
#include "components/Memory/mm.h"
#include "components/Memory/pmm.h"
#include "components/logger.h"
#include "kernel/proc/vfs.h"
#include "kernel/scheduler/scheduler.h"
#include <assert.h>
#include <pthread.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static struct limine_hhdm_response identity_map;
volatile struct limine_hhdm_request hhdm_req = {.response = &identity_map};
static int nframes, fail_after = -1;
static _Thread_local struct task task;
struct task *current_task(void) { return &task; }
struct process *proc_current(void) { return task.proc; }
void scheduler_yield(void) { sched_yield(); }
struct rmi_host *rmi_host_for_task(struct task *t) { (void)t; return NULL; }
void rmi_servant_release(struct rmi_space *s) { (void)s; }
void logger_printf(enum logger_level_t level, const char *c, const char *fmt, ...) { (void)level; (void)c; (void)fmt; }
void *kmalloc(size_t n) { return malloc(n); }
void kfree(void *p) { free(p); }
void *krealloc(void *p, size_t n) { return realloc(p, n); }
uint64_t pmm_alloc_page(void) {
    if (fail_after == 0) return 0;
    if (fail_after > 0) fail_after--;
    void *p = aligned_alloc(PAGE_SIZE, PAGE_SIZE);
    assert(p); memset(p, 0xA6, PAGE_SIZE); nframes++;
    return (uintptr_t)p;
}
void pmm_free_page(uint64_t f) { assert(f && nframes > 0); nframes--; free((void *)(uintptr_t)f); }
uint64_t vmm_create_address_space(void) { return pmm_alloc_page(); }
void vmm_destroy_address_space(uint64_t t) { pmm_free_page(t); }
void vmm_free_user_tables(uint64_t t) { (void)t; }
void tlb_shootdown(uint64_t start, uint64_t size) { (void)start; (void)size; }
void vmm_update_flags(uint64_t t,uint64_t start,uint64_t end,uint64_t set,uint64_t clear) {
    (void)t;(void)start;(void)end;(void)set;(void)clear;
}
struct pte { uint64_t t, va, frame, flags; };
static struct pte ptes[32];
static struct pte *find(uint64_t t, uint64_t va) {
    for (unsigned i=0;i<32;i++) if (ptes[i].t==t && ptes[i].va==va) return &ptes[i];
    return NULL;
}
uint64_t vmm_get_phys(uint64_t t,uint64_t va) { struct pte *p=find(t,va); return p ? p->frame : 0; }
int vmm_is_mapped(uint64_t t,uint64_t va) { return find(t,va)!=NULL; }
int vmm_map_page(uint64_t t,uint64_t va,uint64_t frame,uint64_t flags) {
    assert(!find(t,va)); for(unsigned i=0;i<32;i++) if(!ptes[i].t) {
        ptes[i]=(struct pte){t,va,frame,flags}; return 0;
    }
    abort();
}
int vmm_unmap_collect(uint64_t t,uint64_t start,uint64_t end,uint64_t *out,int max,uint64_t *next) {
    int n=0; for(unsigned i=0;i<32;i++) if(ptes[i].t==t && ptes[i].va>=start && ptes[i].va<end){
        assert(n<max);out[n++]=ptes[i].frame;ptes[i]=(struct pte){0};
    }
    *next=end;return n;
}
static struct process owner = {.pid=20,.abi=PROC_ABI_RMI}, peer = {.pid=21,.abi=PROC_ABI_RMI};
static rmi_space_t h;
static const unsigned len = 2*PAGE_SIZE;
static long req(struct process *p, uint64_t op, uint64_t size) {
    struct rmi_msg m = {.space=h,.name="pages",.aux={op,size}};
    return rmi_shared_dispatch(p,&m);
}
static pthread_barrier_t race;
static void *peer_admit(void *unused) {
    (void)unused;
    pthread_barrier_wait(&race);
    long va=req(&peer,RMI_SHARED_RO,len);
    assert(va > 0 || va==RMI_ERR_NOENT);
    if(va>0) assert(!mm_unmap(&peer.mm,(uint64_t)va,len));
    return NULL;
}
static unsigned char scratch;
static void *copy_worker(void *unused) {
    (void)unused;
    task.proc=&peer;
    unsigned char value=42;
    assert(!copy_to_user((uintptr_t)&scratch,&value,1));
    return NULL;
}
static void *ro_worker(void *out) {
    *(long *)out=req(&peer,RMI_SHARED_RO,len);
    return NULL;
}
int main(void) {
    task.proc=&owner;
    struct rmi_space *s=rmi_space_new(RMI_GLOBAL,"test.views",RMI_PRINCIPAL_PID(owner.pid));
    assert(s && !rmi_space_add(s)); h=rmi_space_handle(s);
    assert(!mm_init(&owner.mm) && !mm_init(&peer.mm));
    assert(req(&peer,RMI_SHARED_CREATE,len)==RMI_ERR_PERM);
    assert(req(&owner,RMI_SHARED_CREATE,1)==RMI_ERR_INVAL);
    assert(req(&owner,RMI_SHARED_CREATE,(uint64_t)1<<34)==RMI_ERR_INVAL);
    fail_after=1; assert(req(&owner,RMI_SHARED_CREATE,len)==RMI_ERR_NOMEM); fail_after=-1;
    assert(nframes==2 && !s->nsyms);
    assert(!req(&owner,RMI_SHARED_CREATE,len));
    assert(req(&owner,RMI_SHARED_CREATE,len)==RMI_ERR_EXIST && nframes==4);
    assert(req(&peer,RMI_SHARED_RO,len)==RMI_ERR_ACCESS);
    assert(req(&owner,RMI_SHARED_RW,PAGE_SIZE)==RMI_ERR_INVAL);
    assert(req(&owner,3,len)==RMI_ERR_INVAL);
    struct ufile *file=s->syms[0].shm;
    assert(rmi_shm_map_fd(&s->syms[0],&owner)==RMI_ERR_PERM);
    assert(file->ops->truncate(file,0)<0 && file->ops->page(file,2)==0);
    assert(file->ops->pwrite(file,"A",1,len)<0 && file->refs==1);
    long rw=req(&owner,RMI_SHARED_RW,len); assert(rw>0 && file->refs==2);
    assert(!rmi_access_set(h,"pages",RMI_ACCESS_PUBLIC_WRITE));
    assert(req(&peer,RMI_SHARED_RW,len)==RMI_ERR_ACCESS); /* write-only cannot imply read */
    assert(!rmi_access_set(h,"pages",RMI_ACCESS_PUBLIC_READ));
    assert(req(&peer,RMI_SHARED_RW,len)==RMI_ERR_ACCESS);
    long ro=req(&peer,RMI_SHARED_RO,len); assert(ro>0 && file->refs==3);
    /* These tests call the actual helper; no privileged WP setting is assumed. */
    unsigned char mark=71;
    task.proc=&peer;
    assert(copy_to_user(ro,&mark,1)==-LX_EFAULT);
    assert(clear_user(ro+len-1,2)==-LX_EFAULT);
    assert(copy_to_user(ro-1,&mark,2)==-LX_EFAULT);
    assert(!copy_to_user((uintptr_t)&scratch,&mark,1) && scratch==71);
    assert(!clear_user((uintptr_t)&scratch,1) && !scratch);
    task.proc=&owner;
    /* Deterministically park a real copy in VMA validation, verify it owns
     * the same gate an RO admission must pass, then let both finish. */
    pthread_t writer,mapper;
    kmutex_lock(&peer.mm.lock);
    assert(!pthread_create(&writer,NULL,copy_worker,NULL));
    while (!__atomic_load_n(&peer.mm.rmi_userwrite.lock.locked,__ATOMIC_ACQUIRE)) sched_yield();
    long extra=0;
    assert(!pthread_create(&mapper,NULL,ro_worker,&extra));
    kmutex_unlock(&peer.mm.lock);
    pthread_join(writer,NULL); pthread_join(mapper,NULL);
    assert(scratch==42 && extra>0 && peer.mm.rmi_ro_views==2);
    assert(!mm_unmap(&peer.mm,(uint64_t)extra,len) && peer.mm.rmi_ro_views==1);
    assert(!mm_handle_fault(&owner.mm,rw+PAGE_SIZE,2));
    assert(!mm_handle_fault(&peer.mm,ro+PAGE_SIZE,0));
    struct pte *a=find(owner.mm.pml4,rw+PAGE_SIZE),*b=find(peer.mm.pml4,ro+PAGE_SIZE);
    assert(a && b && a->frame==b->frame);
    assert((a->flags & (VMM_FLAG_NX|VMM_FLAG_WRITE))==(VMM_FLAG_NX|VMM_FLAG_WRITE));
    assert((b->flags & (VMM_FLAG_NX|VMM_FLAG_WRITE))==VMM_FLAG_NX);
    unsigned char *pa=(unsigned char *)(uintptr_t)a->frame, *pb=(unsigned char *)(uintptr_t)b->frame;
    for(unsigned i=0;i<PAGE_SIZE;i++) assert(!pa[i]);
    pa[4095]=137;assert(pb[4095]==137);
    assert(mm_handle_fault(&peer.mm,ro,2)<0 && mm_handle_fault(&owner.mm,rw,16)<0);
    assert(mm_protect(&peer.mm,ro,len,LX_PROT_READ|LX_PROT_WRITE)<0);
    assert(mm_unmap(&peer.mm,ro,PAGE_SIZE)<0 && peer.mm.nvma==1);
    assert(!rmi_access_set(h,"pages",RMI_ACCESS_PRIVATE));
    assert(req(&peer,RMI_SHARED_RO,len)==RMI_ERR_ACCESS && pb[4095]==137);
    for(int i=1;i<64;i++) assert(req(&owner,RMI_SHARED_RO,len)>0);
    assert(req(&owner,RMI_SHARED_RO,len)==RMI_ERR_NOSPACE);
    rmi_shared_owner_exit(&owner);
    assert(req(&peer,RMI_SHARED_RO,len)==RMI_ERR_NOENT && !s->nsyms);
    assert(!req(&owner,RMI_SHARED_CREATE,len));
    struct ufile *replacement=s->syms[0].shm;
    assert(replacement!=file && replacement->ops->page(replacement,1)!=a->frame);
    assert(pb[4095]==137 && !*(unsigned char *)(uintptr_t)replacement->ops->page(replacement,1));
    rmi_shared_owner_exit(&owner);
    mm_destroy(&owner.mm); assert(nframes==3 && file->refs==1);
    assert(!mm_unmap(&peer.mm,ro,len)); assert(nframes==1);
    /* Race grant acquisition vs owner withdrawal. Either order is legal;
     * refs acquired under the space lock remain valid after unlink. */
    pthread_barrier_init(&race,NULL,2);
    for(int i=0;i<100;i++){
        assert(!req(&owner,RMI_SHARED_CREATE,len));
        assert(!rmi_access_set(h,"pages",RMI_ACCESS_PUBLIC_READ));
        pthread_t th;assert(!pthread_create(&th,NULL,peer_admit,NULL));
        pthread_barrier_wait(&race);rmi_shared_owner_exit(&owner);pthread_join(th,NULL);
        assert(!s->nsyms && !peer.mm.nvma && nframes==1);
    }
    pthread_barrier_destroy(&race);
    /* Byte limit is independent of alias count; dropping a view returns
     * only its VMA charge, not the underlying object's global charge. */
    unsigned meg=1024u*1024u;
    assert(!req(&owner,RMI_SHARED_CREATE,meg));
    assert(!rmi_access_set(h,"pages",RMI_ACCESS_PUBLIC_READ));
    long first=req(&peer,RMI_SHARED_RO,meg); assert(first>0);
    for(int i=1;i<16;i++) assert(req(&peer,RMI_SHARED_RO,meg)>0);
    assert(req(&peer,RMI_SHARED_RO,meg)==RMI_ERR_NOSPACE);
    assert(!mm_unmap(&peer.mm,(uint64_t)first,meg) && req(&peer,RMI_SHARED_RO,meg)>0);
    rmi_shared_owner_exit(&owner);
    assert(nframes==257);
    struct ufile *objs[63]={0}, *last=NULL;
    for(int i=0;i<63;i++) assert(!vfs_memfd_fixed("quota",meg,&objs[i]));
    assert(vfs_memfd_fixed("full",PAGE_SIZE,&last)==-LX_ENOSPC);
    for(int i=0;i<63;i++) ufile_put(objs[i]);
    assert(!vfs_memfd_fixed("space",PAGE_SIZE,&last)); ufile_put(last);
    mm_destroy(&peer.mm); rmi_space_release(s); assert(!nframes);
    puts("PASS shared view: admission, ACL, page identity, usercopy/gate, faults, quota, exit/unmap, 100 teardown races");
}
