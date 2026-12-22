/* SPDX-License-Identifier: MIT */
#include "components/RMI/rmi_spaces.h"
#include "drivers/GPU/gpu_vk_buffers.h"
#include "kernel/proc/process.h"

static int acquire(void *ctx,const rmi_value_t *a,int n,rmi_value_t *ret,int cap){
    (void)ctx;struct process *p=rmi_caller();if(!p||p->abi!=PROC_ABI_RMI||p->exiting||p->done)return RMI_ERR_ACCESS;
    if(n!=3||a[0].type!=RMI_INT||a[1].type!=RMI_INT||a[2].type!=RMI_INT||a[1].u.i<=0||a[2].u.i<=0||a[2].u.i>UINT32_MAX)return RMI_ERR_INVAL;
    if(!ret||cap<3)return RMI_ERR_TOOBIG;
    int64_t token=0,view=0;int r=gpu_vk_buffer_acquire(p->pid,a[0].u.i,(uint64_t)a[1].u.i,(uint32_t)a[2].u.i,&token,&view);if(r)return r;
    if(p->exiting||p->done){(void)gpu_vk_buffer_release(p->pid,a[0].u.i,token);return RMI_ERR_ACCESS;}
    for(int i=0;i<3;++i){rmi_value_clear(&ret[i]);ret[i].type=RMI_INT;}
    ret[0].u.i=token;ret[1].u.i=view;ret[2].u.i=a[1].u.i;return 3;
}
static int release(void *ctx,const rmi_value_t *a,int n,rmi_value_t *ret,int cap){
    (void)ctx;struct process *p=rmi_caller();if(!p||p->abi!=PROC_ABI_RMI||p->exiting||p->done)return RMI_ERR_ACCESS;
    if(n!=2||a[0].type!=RMI_INT||a[1].type!=RMI_INT)return RMI_ERR_INVAL;
    if(!ret||cap<1)return RMI_ERR_TOOBIG;
    int r=gpu_vk_buffer_release(p->pid,a[0].u.i,a[1].u.i);if(r)return r;
    rmi_value_clear(ret);ret->type=RMI_INT;ret->u.i=0;return 1;
}
static int upload_image(void *ctx,const rmi_value_t *a,int n,rmi_value_t *ret,int cap){
    (void)ctx;struct process *p=rmi_caller();if(!p||p->abi!=PROC_ABI_RMI||p->exiting||p->done)return RMI_ERR_ACCESS;
    if(n!=7)return RMI_ERR_INVAL;
    for(int i=0;i<7;++i)if(a[i].type!=RMI_INT||a[i].u.i<0)return RMI_ERR_INVAL;
    if(a[4].u.i>UINT32_MAX||a[5].u.i>UINT32_MAX||a[6].u.i>UINT32_MAX)return RMI_ERR_INVAL;
    if(!ret||cap<1)return RMI_ERR_TOOBIG;
    int r=gpu_vk_buffer_upload_image(p->pid,a[0].u.i,a[1].u.i,a[2].u.i,(uint64_t)a[3].u.i,(uint32_t)a[4].u.i,(uint32_t)a[5].u.i,(uint32_t)a[6].u.i);if(r)return r;
    rmi_value_clear(ret);ret->type=RMI_INT;ret->u.i=0;return 1;
}
static const struct rmi_sym_def symbols[]={
    RMI_FUNC_DEF("acquire",RMI_ACCESS_PUBLIC_RW,acquire,NULL,"(session:int,size:int,usage:int) -> (int,int,int)"),
    RMI_FUNC_DEF("release",RMI_ACCESS_PUBLIC_RW,release,NULL,"(session:int,buffer:int) -> int"),
    RMI_FUNC_DEF("upload_image",RMI_ACCESS_PUBLIC_RW,upload_image,NULL,"(session:int,buffer:int,image:int,offset:int,width:int,height:int,row_bytes:int) -> int"),RMI_SYM_LAST
};
RMI_SPACE_REGISTER(gpu_vk_buffer,"Dedicated Vulkan DMA-BUF memory in an owner private session",RMI_ACCESS_PUBLIC_READ,symbols);
