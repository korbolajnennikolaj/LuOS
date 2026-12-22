/* SPDX-License-Identifier: MIT */
#ifndef LUOS_RMI_VK_BUFFER_H
#define LUOS_RMI_VK_BUFFER_H
#include "rmi.h"
#include <rmi/gpu_dmaview.h>
#include <unistd.h>

#ifdef __cplusplus
extern "C" {
#endif

/* RMI-only dedicated Vulkan external buffer. This is GPU-backed DMA-BUF,
 * not a staged CPU copy and not transparent persistent/coherent VkMapMemory.
 * CPU access is explicitly bracketed for the whole allocation. */
#define RMI_VK_BUFFER_MAX (64ULL*1024*1024)
#define RMI_VK_BUFFER_DMA_DIRECT 1u
#define RMI_VK_BUFFER_EXPLICIT_SYNC 2u

typedef struct rmi_vk_buffer {
    rmi_space_t space;
    int pid;
    int64_t session,token,view;
    uint64_t size;
    void *address;
    unsigned direction;
} rmi_vk_buffer_t;
#ifndef RMI_VK_DMA_BEGIN
#define RMI_VK_DMA_BEGIN rmi_gpu_dma_begin
#define RMI_VK_DMA_END rmi_gpu_dma_end
#define RMI_VK_DMA_MAP rmi_gpu_dma_map
#define RMI_VK_VM_UNMAP rmi_vm_unmap
#endif
static inline int rmi_vk_buffer_owner(const rmi_vk_buffer_t *b){return b&&b->token>0&&b->pid==getpid();}
static inline unsigned rmi_vk_buffer_flags(const rmi_vk_buffer_t *b){return rmi_vk_buffer_owner(b)?RMI_VK_BUFFER_DMA_DIRECT|RMI_VK_BUFFER_EXPLICIT_SYNC:0;}
static inline int rmi_vk_buffer_acquire(int64_t session,uint64_t size,uint32_t usage,rmi_vk_buffer_t *b){
    if(!b||b->token||session<=0||!size||size>RMI_VK_BUFFER_MAX||(size&4095)||!usage)return RMI_ERR_INVAL;
    rmi_space_t sp=rmi_import(RMI_NAMED,"gpu_vk_buffer");if(!sp)return RMI_ERR_NOENT;
    rmi_value_t a[3]={{0}},r[3]={{0}};a[0].type=a[1].type=a[2].type=RMI_INT;a[0].u.i=session;a[1].u.i=(int64_t)size;a[2].u.i=usage;
    int nr=0,rc=rmi_call(sp,"acquire",a,3,r,3,&nr);if(rc!=RMI_OK)return rc;
    if(nr!=3||r[0].type!=RMI_INT||r[1].type!=RMI_INT||r[2].type!=RMI_INT||r[0].u.i<=0||r[1].u.i<=0||r[2].u.i!=(int64_t)size)return RMI_ERR_PROTO;
    b->space=sp;b->pid=getpid();b->session=session;b->token=r[0].u.i;b->view=r[1].u.i;b->size=size;b->address=0;b->direction=0;return RMI_OK;
}
/* The kernel disallows map outside an active CPU bracket and END while a
 * VMA alias exists. Do not retain or touch a pointer across END/GPU access. */
static inline int rmi_vk_buffer_begin(rmi_vk_buffer_t *b,unsigned direction){
    if(!rmi_vk_buffer_owner(b))return RMI_ERR_ACCESS;
    if(direction<RMI_GPU_CPU_READ||direction>RMI_GPU_CPU_RW)return RMI_ERR_INVAL;
    if(b->direction||b->address)return RMI_ERR_BUSY;
    int r=RMI_VK_DMA_BEGIN(b->view,direction);if(!r)b->direction=direction;return r;
}
static inline int rmi_vk_buffer_map(rmi_vk_buffer_t *b,void **out){
    if(!rmi_vk_buffer_owner(b))return RMI_ERR_ACCESS;
    if(!out||*out||!b->direction)return RMI_ERR_INVAL;
    if(b->address)return RMI_ERR_BUSY;
    int r=RMI_VK_DMA_MAP(b->view,b->size,out);if(!r)b->address=*out;return r;
}
static inline int rmi_vk_buffer_unmap(rmi_vk_buffer_t *b){
    if(!rmi_vk_buffer_owner(b))return RMI_ERR_ACCESS;
    if(!b->address)return RMI_ERR_INVAL;
    int r=RMI_VK_VM_UNMAP(b->address,b->size);if(!r)b->address=0;return r;
}
static inline int rmi_vk_buffer_end(rmi_vk_buffer_t *b){
    if(!rmi_vk_buffer_owner(b))return RMI_ERR_ACCESS;
    if(!b->direction)return RMI_ERR_INVAL;
    if(b->address)return RMI_ERR_BUSY;
    int r=RMI_VK_DMA_END(b->view,b->direction);if(!r)b->direction=0;return r;
}
/* Copy BGRA8888 bytes from this buffer to the current acquired swapchain
 * image. Successful fence and FOREIGN release mark it presentable. Source
 * must have TRANSFER_SRC usage, and no CPU bracket/VMA may exist. */
static inline int rmi_vk_buffer_upload_image(rmi_vk_buffer_t *b,int64_t image,uint64_t offset,uint32_t width,uint32_t height,uint32_t row_bytes){
    if(!rmi_vk_buffer_owner(b))return RMI_ERR_ACCESS;
    if(b->address||b->direction)return RMI_ERR_BUSY;
    if(image<=0||!width||!height||offset>b->size||(offset&3)||(row_bytes&3)||(uint64_t)row_bytes<(uint64_t)width*4)return RMI_ERR_INVAL;
    uint64_t row=(uint64_t)width*4,remain=b->size-offset;
    if(row>remain||(uint64_t)(height-1)>(remain-row)/row_bytes)return RMI_ERR_INVAL;
    rmi_value_t a[7]={{0}},r={0};for(int i=0;i<7;++i)a[i].type=RMI_INT;
    a[0].u.i=b->session;a[1].u.i=b->token;a[2].u.i=image;a[3].u.i=(int64_t)offset;a[4].u.i=width;a[5].u.i=height;a[6].u.i=row_bytes;
    int nr=0,rc=rmi_call(b->space,"upload_image",a,7,&r,1,&nr);if(rc!=RMI_OK)return rc;
    return nr==1&&r.type==RMI_INT&&r.u.i==0?RMI_OK:RMI_ERR_PROTO;
}
static inline int rmi_vk_buffer_release(rmi_vk_buffer_t *b){
    if(!rmi_vk_buffer_owner(b))return RMI_ERR_ACCESS;
    if(b->address||b->direction)return RMI_ERR_BUSY;
    rmi_value_t a[2]={{0}},r={0};a[0].type=a[1].type=RMI_INT;a[0].u.i=b->session;a[1].u.i=b->token;
    int nr=0,rc=rmi_call(b->space,"release",a,2,&r,1,&nr);if(rc!=RMI_OK)return rc;
    if(nr!=1||r.type!=RMI_INT||r.u.i!=0)return RMI_ERR_PROTO;
    *b=(rmi_vk_buffer_t){0};return RMI_OK;
}
/* Only after the owner surface has definitely been revoked/closed. Unmap
 * the local view; session teardown owns the DMA-BUF bracket and resource. */
static inline int rmi_vk_buffer_abandon(rmi_vk_buffer_t *b){
    if(!rmi_vk_buffer_owner(b))return RMI_ERR_ACCESS;
    if(b->address){int r=rmi_vk_buffer_unmap(b);if(r)return r;}
    *b=(rmi_vk_buffer_t){0};return RMI_OK;
}
#ifdef __cplusplus
}
#endif
#endif
