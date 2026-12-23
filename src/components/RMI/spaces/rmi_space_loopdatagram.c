// SPDX-License-Identifier: MIT
/* Local datagrams: per-process file descriptors and UDP port namespaces.
 * There is no physical network route in this backend. */
#include "components/RMI/rmi_spaces.h"
#include "components/Memory/heap.h"
#include "kernel/proc/vfs.h"
#include <string.h>

enum { ENDPOINTS=128, MAX_PACKET=32768, MAX_QUEUE=64, MAX_BYTES=256*1024,
       TOTAL_BYTES=4*1024*1024, EPHEMERAL=49152 };
struct packet {
    struct packet *next;
    uint16_t src;
    unsigned short family;
    unsigned size;
    uint8_t bytes[];
};
struct endpoint {
    unsigned short family, port, specific, v6only;
    unsigned count, bytes;
    struct packet *first, *last;
};
static struct endpoint *bound[ENDPOINTS];
static unsigned ephemeral, queue_bytes;
static spinlock_t lock=SPINLOCK_INIT;

static int scalar(rmi_value_t *ret,int64_t x) {
    ret->type=RMI_INT;ret->u.i=x;return 1;
}
static bool num(const rmi_value_t *a,int i,int64_t lo,int64_t hi) {
    return a[i].type==RMI_INT && a[i].u.i>=lo && a[i].u.i<=hi;
}
static void release(struct ufile *file) {
    struct endpoint *ep=file->priv;
    if (!ep) return;
    uint64_t f=spin_lock_irqsave(&lock);
    for (unsigned i=0;i<ENDPOINTS;i++) if (bound[i]==ep) { bound[i]=NULL;break; }
    queue_bytes-=ep->bytes;
    struct packet *pkt=ep->first;
    spin_unlock_irqrestore(&lock,f);
    while(pkt) { struct packet *next=pkt->next;kfree(pkt);pkt=next; }
    kfree(ep);
}
static int endpoint_poll(struct ufile *f){
    struct endpoint *e=f->priv;uint64_t flags=spin_lock_irqsave(&lock);
    int out=LX_POLLOUT|LX_POLLWRNORM;if(e->first)out|=LX_POLLIN|LX_POLLRDNORM;
    spin_unlock_irqrestore(&lock,flags);return out;
}
static int64_t endpoint_available(struct ufile *f){
    struct endpoint *e=f->priv;uint64_t flags=spin_lock_irqsave(&lock);
    int64_t n=e->first?e->first->size:0;spin_unlock_irqrestore(&lock,flags);return n;
}
static const struct ufile_ops ops={.release=release,.poll=endpoint_poll,.available=endpoint_available};
static struct ufile *owned(const rmi_value_t *a) {
    struct process *p=rmi_caller();
    if (!p || !num(a,0,0,INT32_MAX)) return NULL;
    struct ufile *f=fd_get(p,(int)a[0].u.i);
    if (f && f->ops!=&ops) {ufile_put(f);f=NULL;}
    return f;
}
static bool accepts(const struct endpoint *ep,int family) {
    return ep->family==family || (ep->family==6 && !ep->specific && !ep->v6only && family==4);
}
static bool matches(const struct endpoint *ep,const struct endpoint *other) {
    return accepts(ep,other->family) || accepts(other,ep->family);
}
static bool port_free(const struct endpoint *ep,unsigned port) {
    for(unsigned i=0;i<ENDPOINTS;i++)
        if(bound[i] && bound[i]->port==port && matches(ep,bound[i])) return false;
    return true;
}
static int bind_locked(struct endpoint *ep,unsigned port) {
    int slot=-1;
    for(unsigned i=0;i<ENDPOINTS;i++) if(!bound[i]) {slot=(int)i;break;}
    if(slot<0)return RMI_ERR_NOSPACE;
    if(port && !port_free(ep,port)) return RMI_ERR_EXIST;
    if(!port) {
        for(unsigned i=0;i<=ENDPOINTS;i++) {
            port=EPHEMERAL+(ephemeral++ % (65536u-EPHEMERAL));
            if(port_free(ep,port))break;
            port=0;
        }
        if(!port)return RMI_ERR_NOSPACE;
    }
    ep->port=port;bound[slot]=ep;return 0;
}
static int create(void *ctx,const rmi_value_t *a,int n,rmi_value_t *r,int cap) {
    (void)ctx;
    struct process *p=rmi_caller();
    if(!p)return RMI_ERR_PERM;
    if(cap<1 || n!=1 || !num(a,0,4,6) || a[0].u.i==5)return RMI_ERR_INVAL;
    struct endpoint *ep=kmalloc(sizeof(*ep));
    if(!ep)return RMI_ERR_NOMEM;
    memset(ep,0,sizeof(*ep));ep->family=a[0].u.i;ep->v6only=1;
    struct ufile *file=ufile_alloc(&ops,LX_O_RDWR,0140000|0600,"loopdatagram");
    if(!file){kfree(ep);return RMI_ERR_NOMEM;}
    file->priv=ep;
    int fd=fd_install(p,file,3,true);
    if(fd<0){ufile_put(file);return RMI_ERR_NOSPACE;}
    return scalar(r,fd);
}
static int bind_port(void *ctx,const rmi_value_t *a,int n,rmi_value_t *r,int cap) {
    (void)ctx;
    if(cap<1 || n!=3 || !num(a,1,0,65535) || !num(a,2,0,1))return RMI_ERR_INVAL;
    struct ufile *file=owned(a);if(!file)return RMI_ERR_ACCESS;
    struct endpoint *ep=file->priv;uint64_t f=spin_lock_irqsave(&lock);
    int err=RMI_ERR_BUSY;
    if(!ep->port){ep->specific=a[2].u.i;err=bind_locked(ep,a[1].u.i);}
    spin_unlock_irqrestore(&lock,f);ufile_put(file);
    return err ? err : scalar(r,0);
}
static int v6only(void *ctx,const rmi_value_t *a,int n,rmi_value_t *r,int cap) {
    (void)ctx;
    if(cap<1 || n!=2 || !num(a,1,0,1))return RMI_ERR_INVAL;
    struct ufile *file=owned(a);if(!file)return RMI_ERR_ACCESS;
    struct endpoint *ep=file->priv;uint64_t f=spin_lock_irqsave(&lock);
    bool ok=ep->family==6 && !ep->port;if(ok)ep->v6only=a[1].u.i;
    spin_unlock_irqrestore(&lock,f);ufile_put(file);
    return ok ? scalar(r,0):RMI_ERR_INVAL;
}
static int info(void *ctx,const rmi_value_t *a,int n,rmi_value_t *r,int cap) {
    (void)ctx;
    if(n!=1 || cap<4)return RMI_ERR_INVAL;
    struct ufile *file=owned(a);if(!file)return RMI_ERR_ACCESS;
    struct endpoint *ep=file->priv;uint64_t f=spin_lock_irqsave(&lock);
    scalar(r,ep->family);scalar(r+1,ep->port);scalar(r+2,ep->specific);scalar(r+3,ep->count);
    spin_unlock_irqrestore(&lock,f);ufile_put(file);return 4;
}
static int send_packet(void *ctx,const rmi_value_t *a,int n,rmi_value_t *r,int cap) {
    (void)ctx;
    if(cap<1 || n!=4 || !num(a,1,4,6) || a[1].u.i==5 || !num(a,2,1,65535) ||
       a[3].type!=RMI_BYTES || (a[3].u.b.len && !a[3].u.b.data))return RMI_ERR_INVAL;
    unsigned len=a[3].u.b.len;
    if(len>MAX_PACKET)return RMI_ERR_TOOBIG;
    struct ufile *file=owned(a);if(!file)return RMI_ERR_ACCESS;
    struct packet *pkt=kmalloc(sizeof(*pkt)+len);
    if(!pkt){ufile_put(file);return RMI_ERR_NOMEM;}
    pkt->next=NULL;pkt->family=(unsigned)a[1].u.i;pkt->size=len;
    if(len)memcpy(pkt->bytes,a[3].u.b.data,len);
    struct endpoint *ep=file->priv;
    uint64_t f=spin_lock_irqsave(&lock);
    int err=accepts(ep,pkt->family)?0:RMI_ERR_INVAL;
    if(!err && !ep->port)err=bind_locked(ep,0);
    if(!err){
        pkt->src=ep->port;
        for(unsigned i=0;i<ENDPOINTS;i++){
            struct endpoint *dst=bound[i];
            if(!dst || dst->port!=a[2].u.i || !accepts(dst,pkt->family))continue;
            if(dst->count>=MAX_QUEUE || dst->bytes+len>MAX_BYTES || queue_bytes+len>TOTAL_BYTES)
                err=RMI_ERR_AGAIN;
            else{
                if(dst->last)dst->last->next=pkt;else dst->first=pkt;
                dst->last=pkt;dst->count++;dst->bytes+=len;queue_bytes+=len;pkt=NULL;
            }
            break;
        }
    }
    spin_unlock_irqrestore(&lock,f);ufile_put(file);
    if(pkt)kfree(pkt);
    /* Unconnected UDP writes to unopened ports have no delivery acknowledgement. */
    return err?err:scalar(r,len);
}
static int recv_packet(void *ctx,const rmi_value_t *a,int n,rmi_value_t *r,int cap) {
    (void)ctx;
    if(cap<3 || n!=2 || !num(a,1,0,MAX_PACKET))return RMI_ERR_INVAL;
    struct ufile *file=owned(a);if(!file)return RMI_ERR_ACCESS;
    struct endpoint *ep=file->priv;uint64_t f=spin_lock_irqsave(&lock);
    struct packet *pkt=ep->first;
    if(pkt){
        ep->first=pkt->next;if(!ep->first)ep->last=NULL;
        ep->count--;ep->bytes-=pkt->size;queue_bytes-=pkt->size;
    }
    spin_unlock_irqrestore(&lock,f);ufile_put(file);
    if(!pkt)return RMI_ERR_AGAIN;
    unsigned count=pkt->size<(unsigned)a[1].u.i?pkt->size:(unsigned)a[1].u.i;
    scalar(r,pkt->family);scalar(r+1,pkt->src);
    int err=rmi_value_set_bytes(r+2,pkt->bytes,count);kfree(pkt);
    return err?err:3;
}
static const struct rmi_sym_def symbols[]={
    RMI_FUNC_DEF("open",RMI_ACCESS_PUBLIC_RW,create,NULL,"(family:int) -> int"),
    RMI_FUNC_DEF("bind",RMI_ACCESS_PUBLIC_RW,bind_port,NULL,"(fd:int, port:int, specific:int) -> int"),
    RMI_FUNC_DEF("v6only",RMI_ACCESS_PUBLIC_RW,v6only,NULL,"(fd:int, flag:int) -> int"),
    RMI_FUNC_DEF("info",RMI_ACCESS_PUBLIC_READ,info,NULL,"(fd:int) -> (int,int,int,int)"),
    RMI_FUNC_DEF("send",RMI_ACCESS_PUBLIC_RW,send_packet,NULL,"(fd:int, family:int, port:int, data:bytes) -> int"),
    RMI_FUNC_DEF("receive",RMI_ACCESS_PUBLIC_RW,recv_packet,NULL,"(fd:int, capacity:int) -> (int,int,bytes)"),
    RMI_SYM_LAST
};
RMI_SPACE_REGISTER(loopdatagram,"Local UDP datagrams (IPv4/IPv6 loopback only)",RMI_ACCESS_PUBLIC_READ,symbols);
