// SPDX-License-Identifier: MIT
#include <rmi/gl_standard.h>
#include "rmi_thread_state.h"

rmi_gl_context_t *rmi_gl_current(void) {
    return rmi_thread_state_current()->gl_current;
}
int rmi_gl_context_open(rmi_gl_context_t *ctx,rmi_space_t gpu,int dev,int mon,int compatibility) {
    if (!ctx) return RMI_ERR_INVAL;
    memset(ctx,0,sizeof(*ctx));ctx->compatibility=!!compatibility;
    int r=rmi_gl_surface_open_profile(&ctx->surface,gpu,dev,mon,ctx->compatibility);
    if (!r) r=rmi_gl_surface_acquire(&ctx->surface);
    if(r && ctx->surface.handle) rmi_gl_surface_close(&ctx->surface);
    return r;
}
int rmi_gl_make_current(rmi_gl_context_t *ctx) {
    struct rmi_thread_state *state=rmi_thread_state_current();
    uintptr_t me=(uintptr_t)state;
    if(ctx==state->gl_current) return RMI_OK;
    if(ctx) {
        if(!ctx->surface.handle) return RMI_ERR_INVAL;
        uintptr_t empty=0;
        if(!__atomic_compare_exchange_n(&ctx->owner,&empty,me,0,__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE)) return RMI_ERR_BUSY;
    }
    if(state->gl_current) __atomic_store_n(&state->gl_current->owner,0,__ATOMIC_RELEASE);
    state->gl_current=ctx;
    return RMI_OK;
}
int rmi_gl_swap_buffers(rmi_gl_context_t *ctx) {
    if(!ctx || ctx!=rmi_gl_current()) return RMI_ERR_INVAL;
    int r=rmi_gl_surface_present(&ctx->surface);
    return r?r:rmi_gl_surface_acquire(&ctx->surface);
}
int rmi_gl_context_close(rmi_gl_context_t *ctx) {
    if(!ctx) return RMI_ERR_INVAL;
    uintptr_t owner=__atomic_load_n(&ctx->owner,__ATOMIC_ACQUIRE);
    if(owner && ctx!=rmi_gl_current()) return RMI_ERR_BUSY;
    if(ctx==rmi_gl_current()) rmi_gl_make_current(NULL);
    return rmi_gl_surface_close(&ctx->surface);
}
int rmi_gl_transport_error(void) {
    rmi_gl_context_t *ctx=rmi_gl_current();
    return ctx?ctx->transport_error:RMI_ERR_INVAL;
}
void rmi_gl_local_error(uint32_t error) {
    rmi_gl_context_t *ctx=rmi_gl_current();
    if(ctx && !ctx->error) ctx->error=error;
}
int rmi_gl_wire_call(const char *name,const rmi_gl_args_t *args,void *out,uint32_t cap,uint32_t *actual) {
    rmi_gl_context_t *ctx=rmi_gl_current();
    if(!ctx) return RMI_ERR_INVAL;
    int r=rmi_gl_surface_call(&ctx->surface,name,args,out,cap,actual);
    if(r) {
        ctx->transport_error=r;
        rmi_gl_local_error(r==RMI_ERR_NOMEM?GL_OUT_OF_MEMORY:GL_INVALID_OPERATION);
    }
    return r;
}
