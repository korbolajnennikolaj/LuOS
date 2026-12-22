/* SPDX-License-Identifier: MIT */
#include "drivers/GPU/gpu_vk_public_layout.h"
static int vr_public_layout(void *ctx,const rmi_value_t *a,int n,rmi_value_t *ret,int cap) {
    (void)ctx;int rc=vk_surface_args(a,n,3,ret,cap,1);if(rc)return rc;
    if(a[0].u.i<=0||a[2].u.i<0||(a[1].u.i!=0&&a[1].u.i!=1))return RMI_ERR_INVAL;
    int owner=vk_surface_owner();if(owner<=0)return RMI_ERR_ACCESS;
    int64_t layout=0;
    if(!a[1].u.i)rc=gpu_vk_public_layout_create(owner,a[0].u.i,a[2].u.i,&layout);
    else rc=gpu_vk_public_layout_destroy(owner,a[0].u.i,a[2].u.i);
    return rc?vk_surface_err(rc):ret_int(ret,cap,layout);
}
static int vr_public_renderpass(void *ctx,const rmi_value_t *a,int n,rmi_value_t *ret,int cap) {
    (void)ctx;int rc=vk_surface_args(a,n,1,ret,cap,3);if(rc)return rc;
    if(a[0].u.i<=0)return RMI_ERR_INVAL;
    int owner=vk_surface_owner();if(owner<=0)return RMI_ERR_ACCESS;
    int64_t pass;uint32_t w,h;rc=gpu_vk_public_renderpass(owner,a[0].u.i,&pass,&w,&h);
    if(rc)return vk_surface_err(rc);
    ret_int(ret,cap,pass);ret_int(ret+1,cap-1,w);ret_int(ret+2,cap-2,h);return 3;
}
static int vr_public_pipeline(void *ctx,const rmi_value_t *a,int n,rmi_value_t *ret,int cap) {
    (void)ctx;if(!a||n!=6||!ret||cap<1||a[5].type!=RMI_BYTES||!a[5].u.b.data||
        a[5].u.b.len!=RMI_VK_PIPELINE_STATE_BYTES)return RMI_ERR_INVAL;
    for(int i=0;i<5;i++)if(a[i].type!=RMI_INT||a[i].u.i<=0)return RMI_ERR_INVAL;
    int owner=vk_surface_owner();if(owner<=0)return RMI_ERR_ACCESS;
    int64_t p;int rc=gpu_vk_public_pipeline_create(owner,a[0].u.i,a[1].u.i,a[2].u.i,a[3].u.i,a[4].u.i,
        a[5].u.b.data,a[5].u.b.len,&p);
    return rc?vk_surface_err(rc):ret_int(ret,cap,p);
}
#define VK_PUBLIC_LAYOUT_RMI_SYMS \
    RMI_FUNC_DEF("vk_surface_public_layout",RMI_ACCESS_PUBLIC_RW,vr_public_layout,NULL,"(session:int,destroy:int,descriptor_layout_or_layout:int)->int"), \
    RMI_FUNC_DEF("vk_surface_renderpass",RMI_ACCESS_PUBLIC_READ,vr_public_renderpass,NULL,"(session:int)->(renderpass:int,width:int,height:int)"), \
    RMI_FUNC_DEF("vk_surface_public_pipeline",RMI_ACCESS_PUBLIC_RW,vr_public_pipeline,NULL,"(session:int,renderpass:int,layout:int,vertex:int,fragment:int,state:bytes)->pipeline:int"),
