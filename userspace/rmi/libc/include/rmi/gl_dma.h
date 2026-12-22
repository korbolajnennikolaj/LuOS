/* SPDX-License-Identifier: MIT */
#ifndef LUOS_RMI_GL_DMA_H
#define LUOS_RMI_GL_DMA_H
#include "rmi.h"
#include <rmi/gpu_dmaview.h>
#include <unistd.h>
#ifdef __cplusplus
extern "C" {
#endif
/* Owner's private GL surface, linear ARGB8888 DMA-BUF, same GPU. No host GL
 * name/fd is returned. CPU access requires explicit DMA brackets, not a
 * transparent persistent/coherent GL mapping. */
#define RMI_GL_DMA_DIRECT 1u
#define RMI_GL_DMA_EXPLICIT_SYNC 2u

typedef struct rmi_gl_dma_buffer {
    rmi_space_t space;
    int pid;
    int64_t session,token,view;
    uint32_t pitch;
    uint64_t size;
    void *address;
    unsigned direction;
} rmi_gl_dma_buffer_t;
#ifndef RMI_GL_DMA_BEGIN
#define RMI_GL_DMA_BEGIN rmi_gpu_dma_begin
#define RMI_GL_DMA_END rmi_gpu_dma_end
#define RMI_GL_DMA_MAP rmi_gpu_dma_map
#define RMI_GL_DMA_UNMAP rmi_vm_unmap
#endif
static inline int rmi_gl_dma_owner(const rmi_gl_dma_buffer_t *b){return b&&b->token>0&&b->pid==getpid();}
static inline unsigned rmi_gl_dma_flags(const rmi_gl_dma_buffer_t *b){return rmi_gl_dma_owner(b)?RMI_GL_DMA_DIRECT|RMI_GL_DMA_EXPLICIT_SYNC:0;}
static inline int rmi_gl_dma_acquire(int64_t session,rmi_gl_dma_buffer_t *b){
    if(!b||b->token||session<=0)return RMI_ERR_INVAL;
    rmi_space_t sp=rmi_import(RMI_NAMED,"gpu_gl_dma");if(!sp)return RMI_ERR_NOENT;
    rmi_value_t a={0},r[4]={{0}};a.type=RMI_INT;a.u.i=session;
    int n=0,rc=rmi_call(sp,"acquire",&a,1,r,4,&n);if(rc!=RMI_OK)return rc;
    if(n!=4)return RMI_ERR_PROTO;
    for(int i=0;i<4;++i)if(r[i].type!=RMI_INT||r[i].u.i<=0)return RMI_ERR_PROTO;
    if(r[2].u.i>UINT32_MAX||(uint64_t)r[3].u.i>(64ULL*1024*1024)||(r[3].u.i&4095))return RMI_ERR_PROTO;
    b->space=sp;b->pid=getpid();b->session=session;b->token=r[0].u.i;b->view=r[1].u.i;b->pitch=(uint32_t)r[2].u.i;b->size=(uint64_t)r[3].u.i;b->address=0;b->direction=0;
    return RMI_OK;
}
static inline int rmi_gl_dma_begin(rmi_gl_dma_buffer_t *b,unsigned direction){
    if(!rmi_gl_dma_owner(b))return RMI_ERR_ACCESS;
    if(direction<RMI_GPU_CPU_READ||direction>RMI_GPU_CPU_RW)return RMI_ERR_INVAL;
    if(b->direction||b->address)return RMI_ERR_BUSY;
    int r=RMI_GL_DMA_BEGIN(b->view,direction);if(!r)b->direction=direction;return r;
}
static inline int rmi_gl_dma_map(rmi_gl_dma_buffer_t *b,void **out){
    if(!rmi_gl_dma_owner(b))return RMI_ERR_ACCESS;
    if(!out||*out||!b->direction)return RMI_ERR_INVAL;
    if(b->address)return RMI_ERR_BUSY;
    int r=RMI_GL_DMA_MAP(b->view,b->size,out);if(!r)b->address=*out;return r;
}
static inline int rmi_gl_dma_unmap(rmi_gl_dma_buffer_t *b){
    if(!rmi_gl_dma_owner(b))return RMI_ERR_ACCESS;
    if(!b->address)return RMI_ERR_INVAL;
    int r=RMI_GL_DMA_UNMAP(b->address,b->size);if(!r)b->address=0;return r;
}
static inline int rmi_gl_dma_end(rmi_gl_dma_buffer_t *b){
    if(!rmi_gl_dma_owner(b))return RMI_ERR_ACCESS;
    if(!b->direction)return RMI_ERR_INVAL;
    if(b->address)return RMI_ERR_BUSY;
    int r=RMI_GL_DMA_END(b->view,b->direction);if(!r)b->direction=0;return r;
}
static inline int rmi_gl_dma_call(rmi_gl_dma_buffer_t *b,const char *name,int flip){
    if(!rmi_gl_dma_owner(b))return RMI_ERR_ACCESS;
    if(b->address||b->direction)return RMI_ERR_BUSY;
    if(flip<-1||flip>1)return RMI_ERR_INVAL;
    rmi_value_t a[3]={{0}},r={0};a[0].type=a[1].type=a[2].type=RMI_INT;a[0].u.i=b->session;a[1].u.i=b->token;a[2].u.i=flip;
    int n=0,rc=rmi_call(b->space,name,a,flip<0?2:3,&r,1,&n);if(rc)return rc;
    return n==1&&r.type==RMI_INT&&r.u.i==0?RMI_OK:RMI_ERR_PROTO;
}
/* Full-frame GPU copy into current acquired GL surface, with optional Y flip
 * (row-orientation strategy is caller choice). Call normal surface_present
 * afterward; source BO is not itself the KMS scanout allocation. */
static inline int rmi_gl_dma_copy(rmi_gl_dma_buffer_t *b,int flip_y){
    if(flip_y!=0&&flip_y!=1)return RMI_ERR_INVAL;
    return rmi_gl_dma_call(b,"copy",flip_y);
}
static inline int rmi_gl_dma_release(rmi_gl_dma_buffer_t *b){int r=rmi_gl_dma_call(b,"release",-1);if(!r)*b=(rmi_gl_dma_buffer_t){0};return r;}
/* Only after the surface is definitely revoked. Drop local map; backend
 * teardown owns any stranded CPU bracket and GPU storage. */
static inline int rmi_gl_dma_abandon(rmi_gl_dma_buffer_t *b){
    if(!rmi_gl_dma_owner(b))return RMI_ERR_ACCESS;
    if(b->address){int r=rmi_gl_dma_unmap(b);if(r)return r;}
    *b=(rmi_gl_dma_buffer_t){0};return RMI_OK;
}
#ifdef __cplusplus
}
#endif
#endif
