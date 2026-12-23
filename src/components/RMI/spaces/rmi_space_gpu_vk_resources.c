/* SPDX-License-Identifier: MIT */
#include "components/RMI/rmi_spaces.h"
#include "components/Memory/heap.h"
#include "drivers/GPU/gpu_vk_resources.h"
#include "kernel/proc/process.h"
static int owner(void){struct process *p=rmi_caller();return p&&p->abi==PROC_ABI_RMI&&!p->exiting&&!p->done?p->pid:-1;}
static int args(const rmi_value_t *a,int n,int want,rmi_value_t *ret,int cap,int results){
    if(!a||n!=want||a[0].type!=RMI_INT||a[0].u.i<=0)return RMI_ERR_INVAL;
    if(!ret||cap<results)return RMI_ERR_TOOBIG;
    for(int i=1;i<n;++i)if(a[i].type!=RMI_INT||a[i].u.i<0)return RMI_ERR_INVAL;
    return RMI_OK;
}
static int out(rmi_value_t *ret,int64_t value){rmi_value_clear(ret);ret->type=RMI_INT;ret->u.i=value;return 1;}
static int create_buffer(void *ctx,const rmi_value_t *a,int n,rmi_value_t *ret,int cap){
    (void)ctx;int r=args(a,n,3,ret,cap,1);if(r)return r;if(a[2].u.i>UINT32_MAX)return RMI_ERR_INVAL;
    int pid=owner();if(pid<=0)return RMI_ERR_ACCESS;int64_t token;
    r=gpu_vk_resource_create_buffer(pid,a[0].u.i,a[1].u.i,(uint32_t)a[2].u.i,&token);return r?r:out(ret,token);
}
static int allocate(void *ctx,const rmi_value_t *a,int n,rmi_value_t *ret,int cap){
    (void)ctx;int r=args(a,n,3,ret,cap,1);if(r)return r;if(a[2].u.i>=32)return RMI_ERR_INVAL;
    int pid=owner();if(pid<=0)return RMI_ERR_ACCESS;int64_t token;
    r=gpu_vk_resource_allocate(pid,a[0].u.i,a[1].u.i,(uint32_t)a[2].u.i,&token);return r?r:out(ret,token);
}
static int allocate_shared(void *ctx,const rmi_value_t *a,int n,rmi_value_t *ret,int cap){
    (void)ctx;int r=args(a,n,3,ret,cap,1);if(r)return r;if(a[2].u.i>=32)return RMI_ERR_INVAL;
    int pid=owner();if(pid<=0)return RMI_ERR_ACCESS;int64_t token;
    r=gpu_vk_resource_allocate_shared(pid,a[0].u.i,a[1].u.i,(uint32_t)a[2].u.i,&token);return r?r:out(ret,token);
}
static int map_shared(void *ctx,const rmi_value_t *a,int n,rmi_value_t *ret,int cap){
    (void)ctx;if(!a||n!=4||a[3].type!=RMI_INT||a[3].u.i< -1)return RMI_ERR_INVAL;
    int r=args(a,3,3,ret,cap,1);if(r)return r;int pid=owner();if(pid<=0)return RMI_ERR_ACCESS;
    uint64_t address=0;
    r=gpu_vk_resource_map_shared(pid,a[0].u.i,a[1].u.i,a[2].u.i,(uint64_t)a[3].u.i,&address);
    return r?r:out(ret,(int64_t)address);
}
static int mapped_range(void *ctx,const rmi_value_t *a,int n,rmi_value_t *ret,int cap){
    (void)ctx;if(!a||n!=5||a[3].type!=RMI_INT||a[3].u.i< -1||a[4].type!=RMI_INT||
                 a[4].u.i<0||a[4].u.i>1)return RMI_ERR_INVAL;
    int r=args(a,3,3,ret,cap,1);if(r)return r;int pid=owner();if(pid<=0)return RMI_ERR_ACCESS;
    r=gpu_vk_resource_mapped_range(pid,a[0].u.i,a[1].u.i,a[2].u.i,(uint64_t)a[3].u.i,a[4].u.i!=0);return r?r:out(ret,0);
}
static int dedicated_requirements(void *ctx,const rmi_value_t *a,int n,rmi_value_t *ret,int cap){
    (void)ctx;int r=args(a,n,3,ret,cap,2);if(r||a[2].u.i>1)return r?r:RMI_ERR_INVAL;int pid=owner();if(pid<=0)return RMI_ERR_ACCESS;
    struct gpu_vk_resource_requirements q;
    r=a[2].u.i?gpu_vk_resource_image_requirements(pid,a[0].u.i,a[1].u.i,&q):gpu_vk_resource_requirements(pid,a[0].u.i,a[1].u.i,&q);
    if(r)return r;out(ret,q.prefers_dedicated);out(ret+1,q.requires_dedicated);return 2;
}
static int allocate_dedicated(void *ctx,const rmi_value_t *a,int n,rmi_value_t *ret,int cap){
    (void)ctx;int r=args(a,n,5,ret,cap,1);if(r||a[2].u.i>=32||!a[3].u.i||a[4].u.i>1)return r?r:RMI_ERR_INVAL;
    int pid=owner();if(pid<=0)return RMI_ERR_ACCESS;int64_t id=0;
    r=gpu_vk_resource_allocate_dedicated(pid,a[0].u.i,a[1].u.i,(uint32_t)a[2].u.i,a[3].u.i,a[4].u.i!=0,&id);return r?r:out(ret,id);
}
#define SIMPLE(name,fn) static int name(void *ctx,const rmi_value_t *a,int n,rmi_value_t *ret,int cap){ \
    (void)ctx;int r=args(a,n,2,ret,cap,1);if(r)return r;int pid=owner();if(pid<=0)return RMI_ERR_ACCESS; \
    r=fn(pid,a[0].u.i,a[1].u.i);return r?r:out(ret,0);}
SIMPLE(destroy_buffer,gpu_vk_resource_destroy_buffer)
SIMPLE(free_memory,gpu_vk_resource_free)
SIMPLE(unmap_shared,gpu_vk_resource_unmap_shared)
#undef SIMPLE
static int requirements(void *ctx,const rmi_value_t *a,int n,rmi_value_t *ret,int cap){
    (void)ctx;int r=args(a,n,2,ret,cap,3);if(r)return r;int pid=owner();if(pid<=0)return RMI_ERR_ACCESS;
    struct gpu_vk_resource_requirements req;r=gpu_vk_resource_requirements(pid,a[0].u.i,a[1].u.i,&req);if(r)return r;
    out(ret,req.size);out(ret+1,req.alignment);out(ret+2,req.memory_type_bits);return 3;
}
static int bind(void *ctx,const rmi_value_t *a,int n,rmi_value_t *ret,int cap){
    (void)ctx;int r=args(a,n,4,ret,cap,1);if(r)return r;int pid=owner();if(pid<=0)return RMI_ERR_ACCESS;
    r=gpu_vk_resource_bind(pid,a[0].u.i,a[1].u.i,a[2].u.i,a[3].u.i);return r?r:out(ret,0);
}
static int write_memory(void *ctx,const rmi_value_t *a,int n,rmi_value_t *ret,int cap){
    (void)ctx;if(!a||n!=4||a[3].type!=RMI_BYTES)return RMI_ERR_INVAL;
    int r=args(a,3,3,ret,cap,1);if(r)return r;int pid=owner();if(pid<=0)return RMI_ERR_ACCESS;
    r=gpu_vk_resource_write(pid,a[0].u.i,a[1].u.i,a[2].u.i,a[3].u.b.data,a[3].u.b.len);return r?r:out(ret,0);
}
static int read_memory(void *ctx,const rmi_value_t *a,int n,rmi_value_t *ret,int cap){
    (void)ctx;int r=args(a,n,4,ret,cap,1);if(r)return r;if(!a[3].u.i||a[3].u.i>GPU_VK_RESOURCE_CHUNK)return RMI_ERR_INVAL;
    int pid=owner();if(pid<=0)return RMI_ERR_ACCESS;uint32_t len=(uint32_t)a[3].u.i;void *p=kmalloc(len);if(!p)return RMI_ERR_NOMEM;
    r=gpu_vk_resource_read(pid,a[0].u.i,a[1].u.i,a[2].u.i,p,len);if(!r)r=rmi_value_set_bytes(ret,p,len);kfree(p);return r?r:1;
}
static const struct rmi_sym_def symbols[]={
    RMI_FUNC_DEF("create_buffer",RMI_ACCESS_PUBLIC_RW,create_buffer,NULL,"(session:int,size:int,usage:int)->int"),
    RMI_FUNC_DEF("destroy_buffer",RMI_ACCESS_PUBLIC_RW,destroy_buffer,NULL,"(session:int,buffer:int)->int"),
    RMI_FUNC_DEF("requirements",RMI_ACCESS_PUBLIC_RW,requirements,NULL,"(session:int,buffer:int)->(int,int,int)"),
    RMI_FUNC_DEF("allocate",RMI_ACCESS_PUBLIC_RW,allocate,NULL,"(session:int,size:int,type:int)->int"),
    RMI_FUNC_DEF("allocate_shared",RMI_ACCESS_PUBLIC_RW,allocate_shared,NULL,"(session:int,size:int,type:int)->int"),
    RMI_FUNC_DEF("mapped_range",RMI_ACCESS_PUBLIC_RW,mapped_range,NULL,"(session:int,memory:int,offset:int,size:int,invalidate:int)->int"),
    RMI_FUNC_DEF("dedicated_requirements",RMI_ACCESS_PUBLIC_RW,dedicated_requirements,NULL,"(session:int,object:int,image:int)->(int,int)"),
    RMI_FUNC_DEF("allocate_dedicated",RMI_ACCESS_PUBLIC_RW,allocate_dedicated,NULL,"(session:int,size:int,type:int,object:int,image:int)->int"),
    RMI_FUNC_DEF("map_shared",RMI_ACCESS_PUBLIC_RW,map_shared,NULL,"(session:int,memory:int,offset:int,size:int)->int"),
    RMI_FUNC_DEF("unmap_shared",RMI_ACCESS_PUBLIC_RW,unmap_shared,NULL,"(session:int,memory:int)->int"),
    RMI_FUNC_DEF("free",RMI_ACCESS_PUBLIC_RW,free_memory,NULL,"(session:int,memory:int)->int"),
    RMI_FUNC_DEF("bind",RMI_ACCESS_PUBLIC_RW,bind,NULL,"(session:int,buffer:int,memory:int,offset:int)->int"),
    RMI_FUNC_DEF("write",RMI_ACCESS_PUBLIC_RW,write_memory,NULL,"(session:int,memory:int,offset:int,data:bytes)->int"),
    RMI_FUNC_DEF("read",RMI_ACCESS_PUBLIC_RW,read_memory,NULL,"(session:int,memory:int,offset:int,len:int)->bytes"),RMI_SYM_LAST
};
RMI_SPACE_REGISTER(gpu_vk_resources,"Vulkan buffer/memory objects in an owner private session",RMI_ACCESS_PUBLIC_READ,symbols);
