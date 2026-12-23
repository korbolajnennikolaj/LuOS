/* SPDX-License-Identifier: MIT */
#include "components/RMI/rmi_spaces.h"
#include "drivers/GPU/gpu_vk_descriptors.h"
#include "kernel/proc/process.h"
#include <string.h>
static int owner(void){struct process *p=rmi_caller();return p&&p->abi==PROC_ABI_RMI&&!p->exiting&&!p->done?p->pid:-1;}
static int args(const rmi_value_t *a,int n,int want,rmi_value_t *ret,int cap){
    if(!a||n!=want||a[0].type!=RMI_INT||a[0].u.i<=0)return RMI_ERR_INVAL;
    if(!ret||cap<1)return RMI_ERR_TOOBIG;
    for(int i=1;i<n;++i)if(a[i].type!=RMI_INT||a[i].u.i<0)return RMI_ERR_INVAL;
    return RMI_OK;
}
static int out(rmi_value_t *ret,int64_t value){rmi_value_clear(ret);ret->type=RMI_INT;ret->u.i=value;return 1;}
static int layout_create(void *ctx,const rmi_value_t *a,int n,rmi_value_t *ret,int cap){
    (void)ctx;int r=args(a,n,3,ret,cap);if(r)return r;
    if(a[1].u.i>15||a[2].u.i>15)return RMI_ERR_INVAL;
    int pid=owner();if(pid<=0)return RMI_ERR_ACCESS;int64_t token;
    r=gpu_vk_descriptor_layout_create(pid,a[0].u.i,(uint32_t)a[1].u.i,(uint32_t)a[2].u.i,&token);return r?r:out(ret,token);
}
static int pool_create(void *ctx,const rmi_value_t *a,int n,rmi_value_t *ret,int cap){
    (void)ctx;int r=args(a,n,4,ret,cap);if(r)return r;
    for(int i=1;i<4;++i)if(a[i].u.i>UINT32_MAX)return RMI_ERR_INVAL;
    int pid=owner();if(pid<=0)return RMI_ERR_ACCESS;int64_t token;
    r=gpu_vk_descriptor_pool_create(pid,a[0].u.i,(uint32_t)a[1].u.i,(uint32_t)a[2].u.i,(uint32_t)a[3].u.i,&token);return r?r:out(ret,token);
}
#define SIMPLE(name,fn) static int name(void *ctx,const rmi_value_t *a,int n,rmi_value_t *ret,int cap){ \
    (void)ctx;int r=args(a,n,2,ret,cap);if(r)return r;int pid=owner();if(pid<=0)return RMI_ERR_ACCESS; \
    r=fn(pid,a[0].u.i,a[1].u.i);return r?r:out(ret,0);}
SIMPLE(layout_destroy,gpu_vk_descriptor_layout_destroy)
SIMPLE(pool_destroy,gpu_vk_descriptor_pool_destroy)
#undef SIMPLE
static int sets_call(const rmi_value_t *a,int n,rmi_value_t *ret,int cap,bool alloc){
    if(!a||n!=3||a[2].type!=RMI_BYTES||a[2].u.b.len%8||a[2].u.b.len>RMI_VK_DESC_MAX_SETS*8||
        (a[2].u.b.len&&!a[2].u.b.data))return RMI_ERR_INVAL;
    int r=args(a,2,2,ret,cap);if(r)return r;int pid=owner();if(pid<=0)return RMI_ERR_ACCESS;
    int64_t tokens[RMI_VK_DESC_MAX_SETS]={0},results[RMI_VK_DESC_MAX_SETS]={0};uint32_t count=a[2].u.b.len/8;
    if(count)memcpy(tokens,a[2].u.b.data,count*8);
    if(!alloc){r=gpu_vk_descriptor_sets_free(pid,a[0].u.i,a[1].u.i,tokens,count);return r?r:out(ret,0);}
    r=gpu_vk_descriptor_sets_allocate(pid,a[0].u.i,a[1].u.i,tokens,count,results);
    if(!r)r=rmi_value_set_bytes(ret,(uint8_t*)results,count*8);
    return r?r:1;
}
static int sets_allocate(void *ctx,const rmi_value_t *a,int n,rmi_value_t *ret,int cap){(void)ctx;return sets_call(a,n,ret,cap,true);}
static int sets_free(void *ctx,const rmi_value_t *a,int n,rmi_value_t *ret,int cap){(void)ctx;return sets_call(a,n,ret,cap,false);}
static int update(void *ctx,const rmi_value_t *a,int n,rmi_value_t *ret,int cap){
    (void)ctx;if(!a||n!=2||a[1].type!=RMI_BYTES||a[1].u.b.len%sizeof(struct rmi_vk_descriptor_write)||
        a[1].u.b.len>RMI_VK_DESC_MAX_WRITES*sizeof(struct rmi_vk_descriptor_write)||(a[1].u.b.len&&!a[1].u.b.data))return RMI_ERR_INVAL;
    int r=args(a,1,1,ret,cap);if(r)return r;int pid=owner();if(pid<=0)return RMI_ERR_ACCESS;
    struct rmi_vk_descriptor_write writes[RMI_VK_DESC_MAX_WRITES]={0};
    if(a[1].u.b.len)memcpy(writes,a[1].u.b.data,a[1].u.b.len);
    r=gpu_vk_descriptor_update(pid,a[0].u.i,writes,a[1].u.b.len/sizeof(*writes));return r?r:out(ret,0);
}
static int profile_features(void *ctx,const rmi_value_t *a,int n,rmi_value_t *ret,int cap){
    (void)ctx;int rc=args(a,n,1,ret,cap);if(rc)return rc;if(cap<5)return RMI_ERR_TOOBIG;
    int pid=owner();if(pid<=0)return RMI_ERR_ACCESS;
    struct gpu_vk_session_view v;rc=gpu_vk_session_enter(pid,a[0].u.i,&v);if(rc)return RMI_ERR_ACCESS;
    uint32_t flags[]={v.api_version,v.dynamic_rendering,v.indirect_first_instance,v.robust_buffer_access,v.robust_image_access};
    for(unsigned i=0;i<5;i++)out(ret+i,flags[i]);gpu_vk_session_leave();return 5;
}
static int profile_module(void *ctx,const rmi_value_t *a,int n,rmi_value_t *ret,int cap){
    (void)ctx;int pid=owner();if(pid<=0)return RMI_ERR_ACCESS;
    if(!a||n!=2||a[0].type!=RMI_INT||a[0].u.i<=0||a[1].type!=RMI_BYTES||!ret||cap<1)return RMI_ERR_INVAL;
    int64_t token=0;int rc=gpu_vk_profile_module_create(pid,a[0].u.i,a[1].u.b.data,a[1].u.b.len,&token);return rc?rc:out(ret,token);
}
static int profile_destroy(void *ctx,const rmi_value_t *a,int n,rmi_value_t *ret,int cap){
    (void)ctx;int r=args(a,n,2,ret,cap);if(r)return r;int pid=owner();if(pid<=0)return RMI_ERR_ACCESS;
    r=gpu_vk_profile_module_destroy(pid,a[0].u.i,a[1].u.i);return r?r:out(ret,0);
}
static int profile_pipeline(void *ctx,const rmi_value_t *a,int n,rmi_value_t *ret,int cap){
    (void)ctx;int pid=owner();if(pid<=0)return RMI_ERR_ACCESS;
    if(!a||n!=2||a[0].type!=RMI_INT||a[0].u.i<=0||a[1].type!=RMI_BYTES||
        (a[1].u.b.len!=sizeof(struct rmi_vk_profile_pipeline)&&a[1].u.b.len!=offsetof(struct rmi_vk_profile_pipeline,bias_enable))||!a[1].u.b.data||!ret||cap<1)return RMI_ERR_INVAL;
    struct rmi_vk_profile_pipeline w={0};memcpy(&w,a[1].u.b.data,a[1].u.b.len);
    if((w.version==1)!=(a[1].u.b.len==offsetof(struct rmi_vk_profile_pipeline,bias_enable)))return RMI_ERR_INVAL;
    int64_t token=0;
    int rc=gpu_vk_profile_pipeline_create(pid,a[0].u.i,&w,&token);return rc?rc:out(ret,token);
}
static int profile_drop_pipeline(void *ctx,const rmi_value_t *a,int n,rmi_value_t *ret,int cap){
    (void)ctx;int r=args(a,n,2,ret,cap);if(r)return r;int pid=owner();if(pid<=0)return RMI_ERR_ACCESS;
    r=gpu_vk_profile_pipeline_destroy(pid,a[0].u.i,a[1].u.i);return r?r:out(ret,0);
}
static int mixed(void *ctx,const rmi_value_t *a,int n,rmi_value_t *ret,int cap){
    (void)ctx;int pid=owner();if(pid<=0)return RMI_ERR_ACCESS;
    if(!a||n!=2||a[0].type!=RMI_INT||a[0].u.i<=0||a[1].type!=RMI_BYTES||
        a[1].u.b.len!=sizeof(struct rmi_vk_mixed_request)||!a[1].u.b.data||!ret)return RMI_ERR_INVAL;
    struct rmi_vk_mixed_request q;memcpy(&q,a[1].u.b.data,sizeof(q));
    unsigned need=q.op==RVM_ALLOC?q.count:1;if(!need||need>8||cap<(int)need)return RMI_ERR_TOOBIG;
    int64_t out[8]={0};unsigned nr=0;int rc=gpu_vk_mixed_dispatch(pid,a[0].u.i,&q,out,&nr);if(rc)return rc;
    if(nr!=need)return RMI_ERR_PROTO;
    for(unsigned i=0;i<nr;i++){rmi_value_clear(ret+i);ret[i].type=RMI_INT;ret[i].u.i=out[i];}return (int)nr;
}
static const struct rmi_sym_def symbols[]={
    RMI_FUNC_DEF("profile_pipeline",RMI_ACCESS_PUBLIC_RW,profile_pipeline,NULL,"(session,graphics state:bytes)->owned graphics pipeline"),
    RMI_FUNC_DEF("profile_drop_pipeline",RMI_ACCESS_PUBLIC_RW,profile_drop_pipeline,NULL,"(session,pipeline)->status"),
    RMI_FUNC_DEF("profile_features",RMI_ACCESS_PUBLIC_READ,profile_features,NULL,"(session)->enabled native profile flags"),
    RMI_FUNC_DEF("profile_module",RMI_ACCESS_PUBLIC_RW,profile_module,NULL,"(session,spirv:bytes)->owned shader"),
    RMI_FUNC_DEF("profile_destroy",RMI_ACCESS_PUBLIC_RW,profile_destroy,NULL,"(session,shader)->status"),
    RMI_FUNC_DEF("mixed",RMI_ACCESS_PUBLIC_RW,mixed,NULL,"(session,mixed-request:bytes)->tokens/status"),
    RMI_FUNC_DEF("layout_create",RMI_ACCESS_PUBLIC_RW,layout_create,NULL,"(session:int,vertex_mask:int,fragment_mask:int)->int"),
    RMI_FUNC_DEF("layout_destroy",RMI_ACCESS_PUBLIC_RW,layout_destroy,NULL,"(session:int,layout:int)->int"),
    RMI_FUNC_DEF("pool_create",RMI_ACCESS_PUBLIC_RW,pool_create,NULL,"(session:int,max_sets:int,count:int,flags:int)->int"),
    RMI_FUNC_DEF("pool_destroy",RMI_ACCESS_PUBLIC_RW,pool_destroy,NULL,"(session:int,pool:int)->int"),
    RMI_FUNC_DEF("sets_allocate",RMI_ACCESS_PUBLIC_RW,sets_allocate,NULL,"(session:int,pool:int,layouts:bytes)->bytes"),
    RMI_FUNC_DEF("sets_free",RMI_ACCESS_PUBLIC_RW,sets_free,NULL,"(session:int,pool:int,sets:bytes)->int"),
    RMI_FUNC_DEF("update",RMI_ACCESS_PUBLIC_RW,update,NULL,"(session:int,writes:bytes)->int"),RMI_SYM_LAST
};
RMI_SPACE_REGISTER(gpu_vk_descriptors,"Vulkan uniform buffer descriptors for an owner session",RMI_ACCESS_PUBLIC_READ,symbols);
