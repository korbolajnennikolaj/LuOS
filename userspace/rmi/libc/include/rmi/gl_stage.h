/* SPDX-License-Identifier: MIT */
#ifndef LUOS_RMI_GL_STAGE_H
#define LUOS_RMI_GL_STAGE_H

/* RMI-only mapping facade over gpu.gl_surface_call. An application receives
 * a real owner-local VM mapping of CPU staging pages, NOT a GPU pointer.
 * Explicit copies are required; coherent or direct GPU mapping is never
 * advertised. The GL object exists solely in the surface's private context. */
#include "rmi.h"
#include "rmi_sys.h"
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#ifdef __cplusplus
extern "C" {
#endif

#define RMI_GL_STAGE_READ 1u
#define RMI_GL_STAGE_WRITE 2u
#define RMI_GL_STAGE_STAGED 4u
#define RMI_GL_STAGE_MAX_BYTES (16u*1024u*1024u)
#define RMI_GL_STAGE_CHUNK 4000u /* fits the bounded GL result region */
#define RMI_GL_STAGE_TARGET 0x8F37u /* GL_COPY_WRITE_BUFFER and its binding query */

/* Public result: native GL errors remain distinguishable from RMI errors.
 * On partial transfers, confirmed is the successful prefix, uncertain means
 * the following chunk may already have executed. Never silently retry. */
typedef struct rmi_gl_stage_result {
    int status;
    uint32_t gl_error;
    uint64_t confirmed;
    int uncertain;
} rmi_gl_stage_result_t;

typedef struct rmi_gl_stage {
    rmi_space_t gpu;
    int64_t surface;
    int pid;
    uint32_t buffer, flags;
    uint64_t size, offset, map_len, vm_len;
    void *view;
} rmi_gl_stage_t;

#ifndef RMI_GL_STAGE_VM_MAP
#define RMI_GL_STAGE_VM_MAP rmi_vm_map
#define RMI_GL_STAGE_VM_UNMAP rmi_vm_unmap
#endif

static inline rmi_gl_stage_result_t rmi_gl_stage_status(int code){rmi_gl_stage_result_t r={0};r.status=code;return r;}
static inline int rmi_gl_stage_owner(const rmi_gl_stage_t *m){return m&&m->pid==getpid();}
static inline int rmi_gl_stage_range(uint64_t size,uint64_t off,uint64_t n){return n&&off<=size&&n<=size-off;}
static inline uint8_t *rmi_gl_stage_put(uint8_t *p,uint64_t x,unsigned n){for(unsigned i=0;i<n;++i)*p++=(uint8_t)(x>>(8u*i));return p;}
static inline uint8_t *rmi_gl_stage_scalar(uint8_t *p,uint64_t x){*p++=0;return rmi_gl_stage_put(p,x,8);}
static inline uint8_t *rmi_gl_stage_out(uint8_t *p,uint32_t n){*p++=4;return rmi_gl_stage_put(p,n,4);}
static inline uint8_t *rmi_gl_stage_bytes(uint8_t *p,const void *data,uint32_t n){*p++=3;p=rmi_gl_stage_put(p,n,4);memcpy(p,data,n);return p+n;}
static inline uint64_t rmi_gl_stage_load(const uint8_t *p,unsigned n){uint64_t x=0;for(unsigned i=0;i<n;++i)x|=(uint64_t)p[i]<<(8u*i);return x;}
static inline int rmi_gl_stage_call(const rmi_gl_stage_t *m,const char *name,const uint8_t *wire,uint32_t n,rmi_value_t *ret){
    if(!rmi_gl_stage_owner(m))return RMI_ERR_ACCESS;
    rmi_value_t args[3]={{0}};args[0].type=RMI_INT;args[0].u.i=m->surface;args[1].type=RMI_STR;args[1].u.s=name;
    args[2].type=RMI_BYTES;args[2].u.b.data=wire;args[2].u.b.len=n;
    int nr=0;int r=rmi_call(m->gpu,"gl_surface_call",args,3,ret,1,&nr);
    if(r!=RMI_OK)return r;
    if(nr!=1||ret->type!=RMI_BYTES||(ret->u.b.len&&!ret->u.b.data))return RMI_ERR_PROTO;
    return RMI_OK;
}
static inline rmi_gl_stage_result_t rmi_gl_stage_error(const rmi_gl_stage_t *m){
    rmi_value_t ret={0};rmi_gl_stage_result_t r=rmi_gl_stage_status(rmi_gl_stage_call(m,"glGetError",NULL,0,&ret));
    if(!r.status){if(ret.u.b.len!=8)r.status=RMI_ERR_PROTO;else{uint64_t v=rmi_gl_stage_load(ret.u.b.data,8);if(v>UINT32_MAX)r.status=RMI_ERR_PROTO;else if(v){r.status=RMI_ERR_IO;r.gl_error=(uint32_t)v;}}}
    rmi_value_free(&ret);return r;
}
static inline rmi_gl_stage_result_t rmi_gl_stage_void(const rmi_gl_stage_t *m,const char *name,const uint8_t *wire,uint32_t n){
    rmi_value_t ret={0};rmi_gl_stage_result_t r=rmi_gl_stage_status(rmi_gl_stage_call(m,name,wire,n,&ret));
    if(!r.status&&ret.u.b.len)r.status=RMI_ERR_PROTO;
    rmi_value_free(&ret);if(!r.status)r=rmi_gl_stage_error(m);return r;
}
static inline rmi_gl_stage_result_t rmi_gl_stage_bind(const rmi_gl_stage_t *m,uint32_t buffer){uint8_t w[18];uint8_t *p=rmi_gl_stage_scalar(w,RMI_GL_STAGE_TARGET);p=rmi_gl_stage_scalar(p,buffer);return rmi_gl_stage_void(m,"glBindBuffer",w,(uint32_t)(p-w));}
static inline rmi_gl_stage_result_t rmi_gl_stage_get(const rmi_gl_stage_t *m,const char *name,uint64_t scalar,uint32_t *value){
    uint8_t w[14];uint8_t *p=rmi_gl_stage_scalar(w,scalar);p=rmi_gl_stage_out(p,4);rmi_value_t ret={0};
    rmi_gl_stage_result_t r=rmi_gl_stage_status(rmi_gl_stage_call(m,name,w,(uint32_t)(p-w),&ret));
    if(!r.status){if(ret.u.b.len!=4)r.status=RMI_ERR_PROTO;else *value=(uint32_t)rmi_gl_stage_load(ret.u.b.data,4);}
    rmi_value_free(&ret);if(!r.status)r=rmi_gl_stage_error(m);return r;
}
static inline rmi_gl_stage_result_t rmi_gl_stage_delete(const rmi_gl_stage_t *m){
    uint8_t w[18],id[4];rmi_gl_stage_put(id,m->buffer,4);uint8_t *p=rmi_gl_stage_scalar(w,1);p=rmi_gl_stage_bytes(p,id,4);return rmi_gl_stage_void(m,"glDeleteBuffers",w,(uint32_t)(p-w));
}
/* Requires an active acquired frame in a private GL surface owned by caller.
 * This SDK owns the generated GL name; do not delete/reallocate it via other
 * calls. The name may be bound/drawn by the same surface during rendering. */
static inline rmi_gl_stage_result_t rmi_gl_stage_acquire(int64_t surface,uint64_t size,uint32_t flags,rmi_gl_stage_t **out){
    if(!out||*out||surface<=0||!size||size>RMI_GL_STAGE_MAX_BYTES||!flags||(flags&~(RMI_GL_STAGE_READ|RMI_GL_STAGE_WRITE)))return rmi_gl_stage_status(RMI_ERR_INVAL);
    rmi_gl_stage_t *m=(rmi_gl_stage_t*)calloc(1,sizeof(*m));if(!m)return rmi_gl_stage_status(RMI_ERR_NOMEM);
    m->gpu=rmi_import(RMI_NAMED,"gpu");m->surface=surface;m->pid=getpid();m->size=size;m->flags=flags|RMI_GL_STAGE_STAGED;
    if(!m->gpu){free(m);return rmi_gl_stage_status(RMI_ERR_NOENT);}
    rmi_gl_stage_result_t r=rmi_gl_stage_error(m);uint32_t previous=0;
    if(!r.status)r=rmi_gl_stage_get(m,"glGetIntegerv",RMI_GL_STAGE_TARGET,&previous);
    if(!r.status)r=rmi_gl_stage_get(m,"glGenBuffers",1,&m->buffer);
    if(!r.status&&!m->buffer)r=rmi_gl_stage_status(RMI_ERR_PROTO);
    if(!r.status){
        r=rmi_gl_stage_bind(m,m->buffer);
        if(!r.status){uint8_t w[28],*p=rmi_gl_stage_scalar(w,RMI_GL_STAGE_TARGET);p=rmi_gl_stage_scalar(p,size);*p++=5;p=rmi_gl_stage_scalar(p,0x88E8);r=rmi_gl_stage_void(m,"glBufferData",w,(uint32_t)(p-w));}
        rmi_gl_stage_result_t rr=rmi_gl_stage_bind(m,previous);if(!r.status)r=rr;
    }
    if(r.status){if(m->buffer)(void)rmi_gl_stage_delete(m);free(m);return r;}
    *out=m;return r;
}
static inline uint32_t rmi_gl_stage_buffer(const rmi_gl_stage_t *m){return rmi_gl_stage_owner(m)?m->buffer:0;}
static inline uint32_t rmi_gl_stage_flags(const rmi_gl_stage_t *m){return rmi_gl_stage_owner(m)?m->flags:0;}
static inline rmi_gl_stage_result_t rmi_gl_stage_transfer(rmi_gl_stage_t *m,uint64_t off,uint64_t n,int upload){
    if(!rmi_gl_stage_owner(m))return rmi_gl_stage_status(RMI_ERR_ACCESS);
    if(!m->view||!rmi_gl_stage_range(m->map_len,off,n)||!(m->flags&(upload?RMI_GL_STAGE_WRITE:RMI_GL_STAGE_READ)))return rmi_gl_stage_status(RMI_ERR_INVAL);
    uint8_t *wire=(uint8_t*)malloc(32+RMI_GL_STAGE_CHUNK);if(!wire)return rmi_gl_stage_status(RMI_ERR_NOMEM);
    rmi_gl_stage_result_t r=rmi_gl_stage_error(m);uint32_t prev=0;
    if(!r.status)r=rmi_gl_stage_get(m,"glGetIntegerv",RMI_GL_STAGE_TARGET,&prev);
    if(r.status){free(wire);return r;}
    r=rmi_gl_stage_bind(m,m->buffer);uint64_t confirmed=0;int uncertain=0;
    while(!r.status&&confirmed<n){
        uint64_t remain=n-confirmed;uint32_t chunk=remain>RMI_GL_STAGE_CHUNK?RMI_GL_STAGE_CHUNK:(uint32_t)remain;
        uint8_t *p=rmi_gl_stage_scalar(wire,RMI_GL_STAGE_TARGET);p=rmi_gl_stage_scalar(p,m->offset+off+confirmed);p=rmi_gl_stage_scalar(p,chunk);
        uint8_t *dst=(uint8_t*)m->view+off+confirmed;
        if(upload){p=rmi_gl_stage_bytes(p,dst,chunk);uncertain=1;r=rmi_gl_stage_void(m,"glBufferSubData",wire,(uint32_t)(p-wire));}
        else{
            p=rmi_gl_stage_out(p,chunk);rmi_value_t ret={0};r=rmi_gl_stage_status(rmi_gl_stage_call(m,"glGetBufferSubData",wire,(uint32_t)(p-wire),&ret));
            if(!r.status&&ret.u.b.len!=chunk)r.status=RMI_ERR_PROTO;
            if(!r.status)memcpy(wire,ret.u.b.data,chunk);
            rmi_value_free(&ret);
            if(!r.status)r=rmi_gl_stage_error(m);
            if(!r.status)memcpy(dst,wire,chunk);
        }
        if(!r.status){confirmed+=chunk;uncertain=0;}
    }
    rmi_gl_stage_result_t restore=rmi_gl_stage_bind(m,prev);if(!r.status)r=restore;
    r.confirmed=confirmed;r.uncertain=uncertain;free(wire);return r;
}
static inline rmi_gl_stage_result_t rmi_gl_stage_flush(rmi_gl_stage_t *m,uint64_t off,uint64_t n){return rmi_gl_stage_transfer(m,off,n,1);}
static inline rmi_gl_stage_result_t rmi_gl_stage_invalidate(rmi_gl_stage_t *m,uint64_t off,uint64_t n){return rmi_gl_stage_transfer(m,off,n,0);}
/* Maps anonymous application pages, never a renderer virtual address. A READ
 * map fetches current GPU buffer bytes before returning. WRITE-only starts
 * with zero pages; only explicitly flushed ranges update GPU storage. */
static inline rmi_gl_stage_result_t rmi_gl_stage_begin(rmi_gl_stage_t *m,uint64_t off,uint64_t n,void **out){
    if(!rmi_gl_stage_owner(m))return rmi_gl_stage_status(RMI_ERR_ACCESS);
    if(!out||*out||!rmi_gl_stage_range(m->size,off,n))return rmi_gl_stage_status(RMI_ERR_INVAL);
    if(m->view)return rmi_gl_stage_status(RMI_ERR_BUSY);
    uint64_t vm=(n+4095u)&~4095ULL;void *p=RMI_GL_STAGE_VM_MAP(vm);if(!p)return rmi_gl_stage_status(RMI_ERR_NOMEM);
    m->view=p;m->offset=off;m->map_len=n;m->vm_len=vm;
    if(m->flags&RMI_GL_STAGE_READ){rmi_gl_stage_result_t r=rmi_gl_stage_invalidate(m,0,n);if(r.status){int rc=RMI_GL_STAGE_VM_UNMAP(p,vm);if(!rc){m->view=NULL;m->map_len=m->vm_len=m->offset=0;}return r;}}
    *out=p;return rmi_gl_stage_status(RMI_OK);
}
/* Explicit unmap discards unflushed bytes. No implicit copy or GPU wait. */
static inline rmi_gl_stage_result_t rmi_gl_stage_end(rmi_gl_stage_t *m){
    if(!rmi_gl_stage_owner(m))return rmi_gl_stage_status(RMI_ERR_ACCESS);
    if(!m->view)return rmi_gl_stage_status(RMI_ERR_INVAL);
    int r=RMI_GL_STAGE_VM_UNMAP(m->view,m->vm_len);if(!r){m->view=NULL;m->map_len=m->vm_len=m->offset=0;}return rmi_gl_stage_status(r);
}
static inline rmi_gl_stage_result_t rmi_gl_stage_release(rmi_gl_stage_t **p){
    if(!p||!rmi_gl_stage_owner(*p))return rmi_gl_stage_status(RMI_ERR_ACCESS);
    rmi_gl_stage_t *m=*p;if(m->view)return rmi_gl_stage_status(RMI_ERR_BUSY);
    rmi_gl_stage_result_t r=rmi_gl_stage_delete(m);if(!r.status){free(m);*p=NULL;}return r;
}
/* The surface context has been closed or revoked; it owns any stranded GPU
 * object. Drop only the local SDK metadata (no assertion of driver success). */
static inline rmi_gl_stage_result_t rmi_gl_stage_abandon(rmi_gl_stage_t **p){
    if(!p||!rmi_gl_stage_owner(*p))return rmi_gl_stage_status(RMI_ERR_ACCESS);
    if((*p)->view)return rmi_gl_stage_status(RMI_ERR_BUSY);
    free(*p);*p=NULL;return rmi_gl_stage_status(RMI_OK);
}
#ifdef __cplusplus
}
#endif
#endif
