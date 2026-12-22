/* SPDX-License-Identifier: MIT */
#include "../../../../userspace/rmi/libc/include/rmi/vk_pipeline_state_wire.h"
static int vr_pipeline_state(void *ctx,const rmi_value_t *a,int n,rmi_value_t *ret,int cap) {
    (void)ctx;
    if(!a||n!=6||a[0].type!=RMI_INT||a[0].u.i<=0||
       a[3].type!=RMI_INT||a[4].type!=RMI_INT||a[3].u.i<0||a[4].u.i<0||a[3].u.i>64||a[4].u.i>64||
       a[5].type!=RMI_BYTES||a[5].u.b.len!=RMI_VK_PIPELINE_STATE_BYTES||!a[5].u.b.data)return RMI_ERR_INVAL;
    if(!ret||cap<1)return RMI_ERR_TOOBIG;
    int owner=vk_surface_owner();if(owner<=0)return RMI_ERR_ACCESS;
    int64_t p;int r;
    if(a[1].type==RMI_BYTES && a[2].type==RMI_BYTES)
        r=gpu_vk_pipeline_create_state(owner,a[0].u.i,a[1].u.b.data,a[1].u.b.len,a[2].u.b.data,a[2].u.b.len,
            (uint32_t)a[3].u.i,(uint32_t)a[4].u.i,a[5].u.b.data,a[5].u.b.len,&p);
    else if(a[1].type==RMI_INT&&a[2].type==RMI_INT&&a[1].u.i>0&&a[2].u.i>0)
        r=gpu_vk_variant_from_modules(owner,a[0].u.i,a[1].u.i,a[2].u.i,
            (uint32_t)a[3].u.i,(uint32_t)a[4].u.i,a[5].u.b.data,a[5].u.b.len,&p);
    else return RMI_ERR_INVAL;
    return r?vk_surface_err(r):ret_int(ret,cap,p);
}
static int vr_pipeline_destroy(void *ctx,const rmi_value_t *a,int n,rmi_value_t *ret,int cap) {
    (void)ctx;int r=vk_surface_args(a,n,2,ret,cap,1);if(r)return r;
    if(a[0].u.i<=0||a[1].u.i<=0)return RMI_ERR_INVAL;
    int owner=vk_surface_owner();if(owner<=0)return RMI_ERR_ACCESS;
    r=gpu_vk_pipeline_destroy(owner,a[0].u.i,a[1].u.i);
    return r?vk_surface_err(r):ret_int(ret,cap,0);
}
static int vr_bind_pipeline(void *ctx,const rmi_value_t *a,int n,rmi_value_t *ret,int cap) {
    (void)ctx;int r=vk_surface_args(a,n,3,ret,cap,1);if(r)return r;
    if(a[0].u.i<=0||a[1].u.i<=0||a[2].u.i<=0)return RMI_ERR_INVAL;
    int owner=vk_surface_owner();if(owner<=0)return RMI_ERR_ACCESS;
    r=gpu_vk_cmd_bind_pipeline(owner,a[0].u.i,a[1].u.i,a[2].u.i);
    return r?vk_surface_err(r):ret_int(ret,cap,0);
}
static int vr_pipeline_uniform(void *ctx,const rmi_value_t *a,int n,rmi_value_t *ret,int cap) {
    (void)ctx;
    if(!ret || cap<1)return RMI_ERR_TOOBIG;
    if(!a || n!=5 || a[4].type!=RMI_BYTES || a[4].u.b.len!=RMI_VK_PIPELINE_STATE_BYTES || !a[4].u.b.data)return RMI_ERR_INVAL;
    for(int i=0;i<4;i++)if(a[i].type!=RMI_INT || a[i].u.i<=0)return RMI_ERR_INVAL;
    int owner=vk_surface_owner();if(owner<=0)return RMI_ERR_ACCESS;
    int64_t p=0;int r=gpu_vk_variant_uniform(owner,a[0].u.i,a[1].u.i,a[2].u.i,a[3].u.i,a[4].u.b.data,a[4].u.b.len,&p);
    return r?vk_surface_err(r):ret_int(ret,cap,p);
}
static int vr_bind_set(void *ctx,const rmi_value_t *a,int n,rmi_value_t *ret,int cap) {
    (void)ctx;if(n!=4&&n!=5)return RMI_ERR_INVAL;int r=vk_surface_args(a,n,n,ret,cap,1);if(r)return r;
    for(int i=0;i<n;i++)if(a[i].u.i<=0)return RMI_ERR_INVAL;
    int owner=vk_surface_owner();if(owner<=0)return RMI_ERR_ACCESS;
    r=gpu_vk_cmd_bind_set(owner,a[0].u.i,a[1].u.i,a[2].u.i,a[3].u.i,n==5?a[4].u.i:0);
    return r?vk_surface_err(r):ret_int(ret,cap,0);
}
#include "rmi_gpu_vk_public_layout.inc"
#define VK_PIPELINE_STATE_RMI_SYMS \
    VK_PUBLIC_LAYOUT_RMI_SYMS \
    RMI_FUNC_DEF("vk_surface_pipeline_uniform",RMI_ACCESS_PUBLIC_RW,vr_pipeline_uniform,NULL,"(session:int,vs:int,fs:int,layout:int,state:bytes)->pipeline:int"), \
    RMI_FUNC_DEF("vk_surface_bind_set",RMI_ACCESS_PUBLIC_RW,vr_bind_set,NULL,"(session:int,cmd:int,pipeline:int,set:int[,layout:int])->int"), \
    RMI_FUNC_DEF("vk_surface_pipeline_state",RMI_ACCESS_PUBLIC_RW,vr_pipeline_state,NULL,"(session:int,vertex:bytes|object:int,fragment:bytes|object:int,width:int,height:int,state:bytes)->pipeline:int"), \
    RMI_FUNC_DEF("vk_surface_pipeline_destroy",RMI_ACCESS_PUBLIC_RW,vr_pipeline_destroy,NULL,"(session:int,pipeline:int)->int"), \
    RMI_FUNC_DEF("vk_surface_cmd_bind_pipeline",RMI_ACCESS_PUBLIC_RW,vr_bind_pipeline,NULL,"(session:int,cmd:int,pipeline:int)->int"),
