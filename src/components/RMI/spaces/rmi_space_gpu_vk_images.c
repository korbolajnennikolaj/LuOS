/* SPDX-License-Identifier: MIT */
#include "components/RMI/rmi_spaces.h"
#include "drivers/GPU/gpu_vk_resources.h"
#include "kernel/proc/process.h"
#include <string.h>

enum { IMAGE_CREATE,IMAGE_DESTROY,IMAGE_REQ,IMAGE_BIND,VIEW_CREATE,VIEW_DESTROY,SAMPLER_CREATE,SAMPLER_DESTROY };
static int invoke(void *ctx,const rmi_value_t *a,int n,rmi_value_t *ret,int cap) {
    (void)ctx;
    struct process *p=rmi_caller();if(!p || p->abi!=PROC_ABI_RMI || p->exiting || p->done)return RMI_ERR_ACCESS;
    static const unsigned words[]={6,1,1,3,8,1,11,1};
    if(!a||n!=3||a[0].type!=RMI_INT||a[0].u.i<=0||a[1].type!=RMI_INT||a[1].u.i<0||a[1].u.i>=8||a[2].type!=RMI_BYTES)return RMI_ERR_INVAL;
    unsigned op=(unsigned)a[1].u.i,count=words[op];
    if(!a[2].u.b.data||a[2].u.b.len!=count*8)return RMI_ERR_INVAL;
    if(!ret||cap<(op==IMAGE_REQ?3:1))return RMI_ERR_TOOBIG;
    int64_t arg[11]={0},results[3]={0};memcpy(arg,a[2].u.b.data,count*8);
    for(unsigned i=0;i<count;i++){
        if(arg[i]<0)return RMI_ERR_INVAL;
        if((op==IMAGE_CREATE || op==SAMPLER_CREATE || (op==VIEW_CREATE && i>0)) && (uint64_t)arg[i]>UINT32_MAX)return RMI_ERR_INVAL;
    }
    int64_t session=a[0].u.i;int r;
    switch(op){
    case IMAGE_CREATE:{
        struct gpu_vk_image_spec info={(uint32_t)arg[0],(uint32_t)arg[1],(uint32_t)arg[2],(uint32_t)arg[3],(uint32_t)arg[4],(uint32_t)arg[5]};
        r=gpu_vk_resource_create_image(p->pid,session,&info,results);break;
    }
    case IMAGE_DESTROY:r=gpu_vk_resource_destroy_image(p->pid,session,arg[0]);break;
    case IMAGE_REQ:{
        struct gpu_vk_resource_requirements q;r=gpu_vk_resource_image_requirements(p->pid,session,arg[0],&q);
        if(!r){results[0]=q.size;results[1]=q.alignment;results[2]=q.memory_type_bits;}break;
    }
    case IMAGE_BIND:r=gpu_vk_resource_bind_image(p->pid,session,arg[0],arg[1],(uint64_t)arg[2]);break;
    case VIEW_CREATE:{
        struct gpu_vk_image_view_spec info={(uint32_t)arg[1],(uint32_t)arg[2],(uint32_t)arg[3],(uint32_t)arg[4],(uint32_t)arg[5],(uint32_t)arg[6],(uint32_t)arg[7]};
        r=gpu_vk_resource_view_create(p->pid,session,arg[0],&info,results);break;
    }
    case SAMPLER_CREATE:{
        struct gpu_vk_sampler_spec info={(uint32_t)arg[0],(uint32_t)arg[1],(uint32_t)arg[2],(uint32_t)arg[3],(uint32_t)arg[4],(uint32_t)arg[5],
            (uint32_t)arg[6],(uint32_t)arg[7],(uint32_t)arg[8],(uint32_t)arg[9],(uint32_t)arg[10]};
        r=gpu_vk_resource_sampler_create(p->pid,session,&info,results);break;
    }
    case SAMPLER_DESTROY:r=gpu_vk_resource_sampler_destroy(p->pid,session,arg[0]);break;
    default:r=gpu_vk_resource_view_destroy(p->pid,session,arg[0]);break;
    }
    if(r)return r;
    unsigned nr=op==IMAGE_REQ?3:1;
    for(unsigned k=0;k<nr;k++){rmi_value_clear(ret+k);ret[k].type=RMI_INT;ret[k].u.i=results[k];}
    return (int)nr;
}
static int query(void *unused,const rmi_value_t *a,int n,rmi_value_t *ret,int cap) {
    (void)unused;
    struct process *p=rmi_caller();
    if(!p || p->abi!=PROC_ABI_RMI || p->exiting || p->done)return RMI_ERR_ACCESS;
    if(!a || !ret || (n!=2&&n!=3))return RMI_ERR_INVAL;
    for(int k=0;k<n;k++)if(a[k].type!=RMI_INT || a[k].u.i<0 || (k && (uint64_t)a[k].u.i>UINT32_MAX))return RMI_ERR_INVAL;
    int count=n==3?7:3;
    if(cap<count || a[0].u.i==0)return RMI_ERR_INVAL;
    int64_t values[7]={0};
    int rc=gpu_vk_resource_format_query(p->pid,a[0].u.i,(uint32_t)a[1].u.i,n==3?(uint32_t)a[2].u.i:0,n==3,values);
    if(rc)return rc;
    for(int k=0;k<count;k++){rmi_value_clear(ret+k);ret[k].type=RMI_INT;ret[k].u.i=values[k];}
    return count;
}
static const struct rmi_sym_def symbols[]={
    RMI_FUNC_DEF("format_query",RMI_ACCESS_PUBLIC_READ,query,NULL,"(session,format[,usage])->format features or image limits"),
    RMI_FUNC_DEF("call",RMI_ACCESS_PUBLIC_RW,invoke,NULL,"(session:int,opcode:int,operands:bytes)->int(s)"),RMI_SYM_LAST
};
RMI_SPACE_REGISTER(gpu_vk_images,"Owned Vulkan images, memory bindings and subresource views",RMI_ACCESS_PUBLIC_READ,symbols);
