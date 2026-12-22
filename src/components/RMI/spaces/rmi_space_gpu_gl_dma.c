/* SPDX-License-Identifier: MIT */
#include "components/RMI/rmi_spaces.h"
#include "drivers/GPU/gpu_gl_dma.h"
#include "kernel/proc/process.h"
static struct process *caller(void){struct process *p=rmi_caller();return p&&p->abi==PROC_ABI_RMI&&!p->exiting&&!p->done?p:NULL;}
static int acquire(void *ctx,const rmi_value_t *a,int n,rmi_value_t *ret,int cap){
    (void)ctx;struct process *p=caller();if(!p)return RMI_ERR_ACCESS;
    if(n!=1||a[0].type!=RMI_INT||a[0].u.i<=0)return RMI_ERR_INVAL;
    if(!ret||cap<4)return RMI_ERR_TOOBIG;
    int64_t object=0,view=0;uint32_t pitch=0;uint64_t size=0;int r=gpu_gl_dma_acquire(p->pid,a[0].u.i,&object,&view,&pitch,&size);if(r)return r;
    if(p->exiting||p->done){(void)gpu_gl_dma_release(p->pid,a[0].u.i,object);return RMI_ERR_ACCESS;}
    for(int i=0;i<4;++i){rmi_value_clear(&ret[i]);ret[i].type=RMI_INT;}
    ret[0].u.i=object;ret[1].u.i=view;ret[2].u.i=pitch;ret[3].u.i=(int64_t)size;return 4;
}
static int copy(void *ctx,const rmi_value_t *a,int n,rmi_value_t *ret,int cap){
    (void)ctx;struct process *p=caller();if(!p)return RMI_ERR_ACCESS;
    if(n!=3||a[0].type!=RMI_INT||a[1].type!=RMI_INT||a[2].type!=RMI_INT||(a[2].u.i!=0&&a[2].u.i!=1))return RMI_ERR_INVAL;
    if(!ret||cap<1)return RMI_ERR_TOOBIG;
    int r=gpu_gl_dma_copy(p->pid,a[0].u.i,a[1].u.i,a[2].u.i!=0);if(r)return r;
    rmi_value_clear(ret);ret->type=RMI_INT;ret->u.i=0;return 1;
}
static int release(void *ctx,const rmi_value_t *a,int n,rmi_value_t *ret,int cap){
    (void)ctx;struct process *p=caller();if(!p)return RMI_ERR_ACCESS;
    if(n!=2||a[0].type!=RMI_INT||a[1].type!=RMI_INT)return RMI_ERR_INVAL;
    if(!ret||cap<1)return RMI_ERR_TOOBIG;
    int r=gpu_gl_dma_release(p->pid,a[0].u.i,a[1].u.i);if(r)return r;
    rmi_value_clear(ret);ret->type=RMI_INT;ret->u.i=0;return 1;
}
static const struct rmi_sym_def symbols[]={
    RMI_FUNC_DEF("acquire",RMI_ACCESS_PUBLIC_RW,acquire,NULL,"(session:int) -> (int,int,int,int)"),
    RMI_FUNC_DEF("copy",RMI_ACCESS_PUBLIC_RW,copy,NULL,"(session:int,object:int,flip_y:int) -> int"),
    RMI_FUNC_DEF("release",RMI_ACCESS_PUBLIC_RW,release,NULL,"(session:int,object:int) -> int"),RMI_SYM_LAST
};
RMI_SPACE_REGISTER(gpu_gl_dma,"Owner GL GPU-backed CPU buffer and guarded GPU copy",RMI_ACCESS_PUBLIC_READ,symbols);
