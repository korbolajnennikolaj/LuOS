/* SPDX-License-Identifier: MIT */
#ifndef LUOS_GPU_GL_DMA_H
#define LUOS_GPU_GL_DMA_H
#include <stdint.h>
#include <stdbool.h>

/* Trusted private GL lease access; valid only while enter/leave guard held.
 * These host values NEVER cross the public RMI boundary. */
struct gpu_gl_dma_session_view {
    int owner;
    int64_t session;
    uint32_t epoch,width,height,target_fbo;
    uint64_t gbm,dpy;
};
int gpu_gl_dma_session_enter(int owner,int64_t session,bool acquired,struct gpu_gl_dma_session_view *out);
void gpu_gl_dma_session_leave(void);
void gpu_gl_dma_session_poison(void); /* under guard; leave retires unsafe lease */

/* Owned linear ARGB8888 GBM source, exact unpadded allocation. It is GPU
 * storage, not a copied CPU staging buffer; usage is a guarded GPU blit. */
int gpu_gl_dma_acquire(int owner,int64_t session,int64_t *object,int64_t *view,uint32_t *pitch,uint64_t *size);
int gpu_gl_dma_copy(int owner,int64_t session,int64_t object,bool flip_y);
int gpu_gl_dma_release(int owner,int64_t session,int64_t object);
bool gpu_gl_dmabufs_drop(int owner,int64_t session,bool host_alive); /* under lease gate */
#endif
