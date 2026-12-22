// SPDX-License-Identifier: MIT
#ifndef LUOS_RMI_GPU_DMAVIEW_H
#define LUOS_RMI_GPU_DMAVIEW_H
#include "rmi_sys.h"
#ifdef __cplusplus
extern "C" {
#endif
#define RMI_GPU_CPU_READ 1
#define RMI_GPU_CPU_WRITE 2
#define RMI_GPU_CPU_RW 3
static inline long rmi_gpu_dma_op(unsigned op,int64_t token,uint64_t a,uint64_t b,uint64_t c) {
    struct rmi_msg m;
    rmi_msg_init(&m,RMI_OP_GPU_DMA_VIEW);m.space=(uint64_t)token;
    m.aux[0]=op; m.aux[1]=a; m.aux[2]=b; m.aux[3]=c;
    return rmi_syscall3(RMI_DOORBELL_NR_LONG,(long)&m,0,0);
}
static inline int rmi_gpu_dma_begin(int64_t t,unsigned rw) {return (int)rmi_gpu_dma_op(RMI_GPU_DMA_BEGIN,t,rw,0,0);}
static inline int rmi_gpu_dma_end(int64_t t,unsigned rw) {return (int)rmi_gpu_dma_op(RMI_GPU_DMA_END,t,rw,0,0);}
static inline long rmi_gpu_dma_size(int64_t t) {return rmi_gpu_dma_op(RMI_GPU_DMA_SIZE,t,0,0,0);}
static inline long rmi_gpu_dma_pitch(int64_t t) {return rmi_gpu_dma_op(RMI_GPU_DMA_PITCH,t,0,0,0);}
/* Revokes this token. Any outstanding VA keeps its backing and quota until
 * unmapped; it can no longer be submitted through this token. */
static inline int rmi_gpu_dma_release(int64_t t) {return (int)rmi_gpu_dma_op(RMI_GPU_DMA_RELEASE,t,0,0,0);}
/* BEGIN(read/write) -> MAP -> unmap every complete alias -> END(same rw).
 * MAP is only admitted inside an active CPU bracket. READ maps are read-only;
 * changing the mapping protection or splitting it is not supported. */
static inline int rmi_gpu_dma_map(int64_t t,uint64_t size,void **out) {
    if(!out) return RMI_ERR_INVAL;
    *out=0;
    long address=rmi_gpu_dma_op(RMI_GPU_DMA_MAP,t,size,0,0);
    if(address<=0) return address?(int)address:RMI_ERR_PROTO;
    *out=(void*)(uintptr_t)address;return RMI_OK;
}
static inline int rmi_gpu_dma_unmap(void *address,uint64_t size) {
    if(!address || !size || (size&4095))return RMI_ERR_INVAL;
    return rmi_vm_unmap(address,size);
}
/* Allocates a real DRM dumb buffer on the selected bound card, not anonymous
 * memory. Pitch is bytes per row; the allocation may exceed pitch*height.
 * This standalone buffer is not by itself a GL object or swapchain image.
 * Use BEGIN -> MAP -> rmi_gpu_dma_unmap -> END before GPU use/release. */
static inline int rmi_gpu_dma_image(int dev,uint32_t w,uint32_t h,int64_t *t,uint32_t *pitch,uint64_t *size) {
    if(!t || !pitch || !size || dev<0) return RMI_ERR_INVAL;
    *t=0;*pitch=0;*size=0;
    long token=rmi_gpu_dma_op(RMI_GPU_DMA_ALLOC,0,(uint64_t)dev,w,h);
    if(token<=0) return token?(int)token:RMI_ERR_PROTO;
    long bytes=rmi_gpu_dma_size(token),p=rmi_gpu_dma_pitch(token);
    if(bytes<=0||p<=0||(uint64_t)p>UINT32_MAX){rmi_gpu_dma_release(token);return RMI_ERR_PROTO;}
    *t=token;*pitch=(uint32_t)p;*size=(uint64_t)bytes;return RMI_OK;
}
#ifdef __cplusplus
}
#endif
#endif
