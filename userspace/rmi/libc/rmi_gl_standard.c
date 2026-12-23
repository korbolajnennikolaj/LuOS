// SPDX-License-Identifier: MIT
#include <rmi/gl_standard.h>
#include "rmi_thread_state.h"
#include <stdlib.h>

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
static uint32_t gl_error_bit(GLenum e) {
    return e>=0x0500 && e<=0x0507 ? (1u<<(e-0x0500)) : 0;
}
void rmi_gl_local_error(uint32_t e) {
    rmi_gl_context_t *ctx=rmi_gl_current();
    if(!ctx || !e)return;
    if(!ctx->error)ctx->error=e;
    else if(e!=ctx->error)ctx->queued_errors|=gl_error_bit(e);
}
GLenum rmi_gl_take_local_error(rmi_gl_context_t *ctx) {
    GLenum e=ctx->error;
    if(e){ctx->error=0;ctx->queued_errors&=~gl_error_bit(e);return e;}
    if(ctx->queued_errors){
        unsigned i=(unsigned)__builtin_ctz(ctx->queued_errors);
        ctx->queued_errors&=~(1u<<i);return 0x0500+i;
    }
    return 0;
}
/* A split GL operation must not abort because an unrelated earlier call
 * left an error. Hide existing flags only for this transfer, then merge
 * them back so the application can still retrieve them with glGetError. */
uint32_t rmi_gl_split_begin(void) {
    rmi_gl_context_t *ctx=rmi_gl_current();
    if(!ctx)return 0;
    uint32_t saved=ctx->queued_errors|gl_error_bit(ctx->error);
    ctx->error=0;ctx->queued_errors=0;
    return saved|gl_error_bit(glGetError());
}
void rmi_gl_split_finish(uint32_t saved,GLenum error) {
    rmi_gl_context_t *ctx=rmi_gl_current();
    if(!ctx)return;
    rmi_gl_local_error(error);
    ctx->queued_errors|=saved;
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

/* The wire uses one string table entry and bounded inline source bytes.
 * Pack directly in a heap buffer instead of placing two full copies on the
 * thread stack. The kernel independently validates the complete layout. */
void rmi_gl_shader_source(GLuint shader,GLsizei count,const GLchar *const *strings,const GLint *lengths) {
    if(count<0 || (count && !strings)) {rmi_gl_local_error(GL_INVALID_VALUE);return;}
    if(!rmi_gl_current())return;
    uint8_t *wire=malloc(RMI_GL_SHADER_BATCH_BYTES+24u);
    if(!wire){rmi_gl_local_error(GL_OUT_OF_MEMORY);return;}
    rmi_gl_args_t a;
    rmi_gl_args_init(&a,wire,RMI_GL_SHADER_BATCH_BYTES+24u);
    rmi_gl_arg_int(&a,shader);rmi_gl_arg_int(&a,1);
    uint8_t tag=3;
    uint32_t placeholder=0,offset=8;
    rmi_gl_arg_put(&a,&tag,1);
    uint32_t length_pos=a.used;
    rmi_gl_arg_put(&a,&placeholder,4);
    rmi_gl_arg_put(&a,&offset,4);rmi_gl_arg_put(&a,&placeholder,4);
    size_t used=8;
    for(GLsizei i=0;i<count;i++){
        if(!strings[i]){rmi_gl_local_error(GL_INVALID_VALUE);goto out;}
        size_t room=RMI_GL_SHADER_BATCH_BYTES-used;
        size_t len=lengths&&lengths[i]>=0?(size_t)lengths[i]:strnlen(strings[i],room);
        if(len>=room){rmi_gl_local_error(GL_OUT_OF_MEMORY);goto out;}
        if(memchr(strings[i],0,len)){rmi_gl_local_error(GL_INVALID_VALUE);goto out;}
        rmi_gl_arg_put(&a,strings[i],(uint32_t)len);used+=len;
    }
    tag=0;rmi_gl_arg_put(&a,&tag,1);
    uint32_t total=(uint32_t)used+1;
    memcpy(wire+length_pos,&total,4);
    rmi_gl_arg_null(&a);
    if(a.error)rmi_gl_local_error(GL_INVALID_OPERATION);
    else rmi_gl_wire_call("glShaderSource",&a,NULL,0,NULL);
out:
    free(wire);
}
