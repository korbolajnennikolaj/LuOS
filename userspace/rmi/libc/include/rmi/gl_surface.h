// SPDX-License-Identifier: MIT
#ifndef LUOS_RMI_GL_SURFACE_H
#define LUOS_RMI_GL_SURFACE_H
#include "rmi.h"
#include <string.h>

/* This header uses the ordinary LuOS ring-3 RMI ABI, not Linux libGL/EGL.
 * It carries supported standard GL calls to an exclusive private robust OpenGL
 * context. No raw client, host pointer, GBM object or DRM handle is issued.
 */
typedef struct rmi_gl_surface {
    rmi_space_t gpu;
    int64_t handle;
    uint32_t path,width,height;
} rmi_gl_surface_t;

typedef struct rmi_gl_args {
    uint8_t *data;
    uint32_t used,cap;
    int error;
} rmi_gl_args_t;

static inline void rmi_gl_args_init(rmi_gl_args_t *a,void *data,uint32_t cap) {
    a->data=(uint8_t*)data;a->used=0;a->cap=cap;a->error=(!data&&cap)?RMI_ERR_INVAL:0;
}
static inline void rmi_gl_arg_put(rmi_gl_args_t *a,const void *data,uint32_t n) {
    if (a->error) return;
    if (n>a->cap-a->used || (n&&!data)) {a->error=RMI_ERR_TOOBIG;return;}
    if(n)memcpy(a->data+a->used,data,n);
    a->used+=n;
}
static inline void rmi_gl_arg_int(rmi_gl_args_t *a,uint64_t v) {
    const uint8_t t=0;rmi_gl_arg_put(a,&t,1);rmi_gl_arg_put(a,&v,8);
}
static inline void rmi_gl_arg_float(rmi_gl_args_t *a,float v) {
    const uint8_t t=1;rmi_gl_arg_put(a,&t,1);rmi_gl_arg_put(a,&v,4);
}
static inline void rmi_gl_arg_double(rmi_gl_args_t *a,double v) {
    const uint8_t t=2;rmi_gl_arg_put(a,&t,1);rmi_gl_arg_put(a,&v,8);
}
static inline void rmi_gl_arg_bytes(rmi_gl_args_t *a,const void *v,uint32_t n) {
    const uint8_t t=3;rmi_gl_arg_put(a,&t,1);rmi_gl_arg_put(a,&n,4);rmi_gl_arg_put(a,v,n);
}
static inline void rmi_gl_arg_out(rmi_gl_args_t *a,uint32_t n) {
    const uint8_t t=4;rmi_gl_arg_put(a,&t,1);rmi_gl_arg_put(a,&n,4);
}
static inline void rmi_gl_arg_null(rmi_gl_args_t *a) {
    const uint8_t t=5;rmi_gl_arg_put(a,&t,1);
}
static inline rmi_value_t rmi_gl_surface_int(int64_t v) {
    rmi_value_t r={0};r.type=RMI_INT;r.u.i=v;return r;
}
/* Calling open is explicit fullscreen consent. */
static inline int rmi_gl_surface_open_profile(rmi_gl_surface_t *s,rmi_space_t gpu,int dev,int mon,int compatibility) {
    if (!s || !gpu || !((dev==-1&&mon==-1)||(dev>=0&&mon>=0))) return RMI_ERR_INVAL;
    memset(s,0,sizeof(*s));s->gpu=gpu;
    rmi_value_t a[]={rmi_gl_surface_int(compatibility?2:1),rmi_gl_surface_int(dev),rmi_gl_surface_int(mon),rmi_gl_surface_int(1)};
    rmi_value_t out[4]={0};int n=0,r=rmi_call(gpu,"gl_surface_open",a,4,out,4,&n);
    if(r)return r;
    if(n!=4)return RMI_ERR_PROTO;
    for(int i=0;i<4;i++)if(out[i].type!=RMI_INT)return RMI_ERR_PROTO;
    if(out[0].u.i<=0)return RMI_ERR_PROTO;
    s->handle=out[0].u.i; /* preserve handle for cleanup even on bad metadata */
    if((out[1].u.i!=1&&out[1].u.i!=2&&out[1].u.i!=3)||out[2].u.i<=0||out[2].u.i>4096||
       out[3].u.i<=0||out[3].u.i>2160)return RMI_ERR_PROTO;
    s->path=(uint32_t)out[1].u.i;s->width=(uint32_t)out[2].u.i;s->height=(uint32_t)out[3].u.i;
    return RMI_OK;
}
static inline int rmi_gl_surface_open(rmi_gl_surface_t *s,rmi_space_t gpu,int dev,int mon) {
    return rmi_gl_surface_open_profile(s,gpu,dev,mon,0);
}
static inline int rmi_gl_surface_step(rmi_gl_surface_t *s,const char *name) {
    if(!s||!s->gpu||s->handle<=0)return RMI_ERR_INVAL;
    rmi_value_t a=rmi_gl_surface_int(s->handle),out={0};int n=0;
    int r=rmi_call(s->gpu,name,&a,1,&out,1,&n);
    if(r)return r;
    return n==1&&out.type==RMI_INT&&out.u.i==0?RMI_OK:RMI_ERR_PROTO;
}
static inline int rmi_gl_surface_acquire(rmi_gl_surface_t *s) {
    return rmi_gl_surface_step(s,"gl_surface_acquire");
}
static inline int rmi_gl_surface_present(rmi_gl_surface_t *s) {
    return rmi_gl_surface_step(s,"gl_surface_present");
}
static inline int rmi_gl_surface_close(rmi_gl_surface_t *s) {
    int r=rmi_gl_surface_step(s,"gl_surface_close");
    if (r==RMI_OK || r==RMI_ERR_NOENT) {s->handle=0;return RMI_OK;}
    return r;
}
/* Caller supplies a buffer for result bytes; the RMI arena must not be held
 * across calls. No return value = cap 0. Call only while acquired. */
static inline int rmi_gl_surface_call(rmi_gl_surface_t *s,const char *name,const rmi_gl_args_t *args,
                                      void *result,uint32_t cap,uint32_t *actual) {
    if(actual)*actual=0;
    if(!s||!s->gpu||s->handle<=0||!name||!args||(!result&&cap))return RMI_ERR_INVAL;
    if(args->error)return args->error;
    rmi_value_t a[3]={rmi_gl_surface_int(s->handle),{0},{0}},out={0};
    a[1].type=RMI_STR;a[1].u.s=name;
    a[2].type=RMI_BYTES;a[2].u.b.data=args->data;a[2].u.b.len=args->used;
    int n=0,r=rmi_call(s->gpu,"gl_surface_call",a,3,&out,1,&n);
    if(r)return r;
    if(n!=1||out.type!=RMI_BYTES||(!out.u.b.data&&out.u.b.len))return RMI_ERR_PROTO;
    if(actual)*actual=out.u.b.len;
    if(out.u.b.len>cap)return RMI_ERR_TOOBIG;
    if(out.u.b.len)memcpy(result,out.u.b.data,out.u.b.len);
    return RMI_OK;
}
#endif
