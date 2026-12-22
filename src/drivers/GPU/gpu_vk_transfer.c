/* SPDX-License-Identifier: MIT */
#include "drivers/GPU/gpu_vk_transfer.h"
#include "drivers/GPU/gpu_vk_resources.h"
#include "drivers/GPU/gpu_vk_session.h"
#include "drivers/GPU/gpu_core.h"
#include "drivers/GPU/mesa.h"
#include "drivers/GPU/mesa_vk_defs.h"
#include "drivers/GPU/mesa_vk_uapi.h"
#include "components/RMI/rmi_spaces.h"
#include "kernel/proc/process.h"
#include <stddef.h>
#include <string.h>

#define POOLS 4u
#define COMMANDS 4u
#define REFS 64u
#define WAIT_MS 5000u
#define TRANSFER_TOKEN_BASE 0x4000000000000000LL
enum {T_FAMILY=0,T_CREATE_POOL,T_DESTROY_POOL,T_RESET_POOL,T_ALLOC,T_FREE,T_RESET,T_BEGIN,T_END,T_FILL,T_COPY,T_SUBMIT};
enum {T_INITIAL,T_RECORDING,T_EXECUTABLE,T_COMPLETE};
struct transfer_command {
    int64_t token;
    uint64_t native;
    unsigned phase, refs;
    bool once;
    int64_t pinned[REFS];
};
struct transfer_pool {
    int owner;
    int64_t session,token;
    uint64_t device,native;
    uint32_t flags;
    struct transfer_command commands[COMMANDS];
};
static struct transfer_pool pools[POOLS];
static int64_t serial=TRANSFER_TOKEN_BASE;

static int rmi_error(int r) {
    switch(r) {
    case GPU_OK:return RMI_OK;
    case GPU_ERR_NOMEM:return RMI_ERR_NOMEM;
    case GPU_ERR_PARAM:return RMI_ERR_INVAL;
    case GPU_ERR_BUSY:return RMI_ERR_BUSY;
    case GPU_ERR_TIMEOUT:return RMI_ERR_TIMEOUT;
    case GPU_ERR_STATE:return RMI_ERR_NOENT;
    case GPU_ERR_UNSUPPORTED:return RMI_ERR_NOIMPL;
    default:return RMI_ERR_IO;
    }
}
static int native_run(struct mesa_dc *d,bool result,void *out,uint32_t bytes,bool *unsafe) {
    uint64_t r=UINT64_MAX;
    int tr=mesa_dc_run(d,&r,1,out,bytes,WAIT_MS);
    mesa_dc_free(d);
    if(tr){*unsafe=true;return rmi_error(tr);}
    if(!result || (int32_t)r==VK_SUCCESS)return RMI_OK;
    if((int32_t)r==-4 /* VK_ERROR_DEVICE_LOST */)*unsafe=true;
    if((int32_t)r==VK_TIMEOUT)return RMI_ERR_TIMEOUT;
    if((int32_t)r==-1 || (int32_t)r==-2 /* VK_ERROR_OUT_OF_*_MEMORY */)return RMI_ERR_NOMEM;
    return RMI_ERR_IO;
}
static int simple(const char *name,uint8_t argc,const uint64_t *a,bool result,bool *unsafe) {
    struct mesa_dc *d=mesa_dc_new();if(!d)return RMI_ERR_NOMEM;
    if(mesa_dc_call(d,name,argc,a,0,0)<0){mesa_dc_free(d);return RMI_ERR_NOMEM;}
    return native_run(d,result,NULL,0,unsafe);
}
static int native_create(const char *name,uint64_t dev,const void *info,uint32_t bytes,uint64_t *out,bool alloc,bool *unsafe) {
    struct mesa_dc *d=mesa_dc_new();if(!d)return RMI_ERR_NOMEM;
    uint32_t i=mesa_dc_in(d,info,bytes),o=mesa_dc_out(d,8);
    *out=0;
    int rc=alloc?mesa_dc_call(d,name,3,(uint64_t[]){dev,i,o},6,0)
                :mesa_dc_call(d,name,4,(uint64_t[]){dev,i,0,o},10,0);
    if(rc<0){mesa_dc_free(d);return RMI_ERR_NOMEM;}
    rc=native_run(d,true,out,8,unsafe);
    if(!rc && !*out){*unsafe=true;return RMI_ERR_IO;}
    return rc;
}
static struct transfer_pool *find_pool(const struct gpu_vk_session_view *v,int64_t token) {
    if(token<=0)return NULL;
    for(unsigned i=0;i<POOLS;i++) {
        struct transfer_pool *p=&pools[i];
        if(p->token==token && p->owner==v->owner && p->session==v->session && p->device==v->device)return p;
    }
    return NULL;
}
static struct transfer_command *find_cmd(const struct gpu_vk_session_view *v,int64_t token,struct transfer_pool **pool) {
    if(token<=0)return NULL;
    for(unsigned i=0;i<POOLS;i++) {
        struct transfer_pool *p=&pools[i];
        if(!p->token || p->owner!=v->owner || p->session!=v->session || p->device!=v->device)continue;
        for(unsigned j=0;j<COMMANDS;j++)if(p->commands[j].token==token){*pool=p;return &p->commands[j];}
    }
    return NULL;
}
static void unref(const struct gpu_vk_session_view *v,struct transfer_command *c) {
    while(c->refs)gpu_vk_resource_buffer_unref_locked(v,c->pinned[--c->refs]);
}
static int free_cmd(const struct gpu_vk_session_view *v,struct transfer_pool *p,struct transfer_command *c,bool *unsafe) {
    struct mesa_dc *d=mesa_dc_new();if(!d)return RMI_ERR_NOMEM;
    uint32_t o=mesa_dc_in(d,&c->native,8);
    if(mesa_dc_call(d,"vkFreeCommandBuffers",4,(uint64_t[]){v->device,p->native,1,o},8,0)<0){mesa_dc_free(d);return RMI_ERR_NOMEM;}
    int rc=native_run(d,false,NULL,0,unsafe);
    if(!rc){unref(v,c);memset(c,0,sizeof(*c));}
    return rc;
}
/* Strong transfer/host dependencies deliberately serialize the supported
 * transfer subset. Resource references are retained across completion until
 * command buffer reset/free/pool destruction, not just until fence signal. */
static int barrier(uint64_t cmd,bool ending,bool *unsafe) {
    VkMemoryBarrier b={.sType=VK_STRUCTURE_TYPE_MEMORY_BARRIER,
        .srcAccessMask=ending?VK_ACCESS_TRANSFER_WRITE_BIT:(VK_ACCESS_HOST_WRITE_BIT|VK_ACCESS_TRANSFER_WRITE_BIT),
        .dstAccessMask=ending?VK_ACCESS_HOST_READ_BIT:(VK_ACCESS_TRANSFER_READ_BIT|VK_ACCESS_TRANSFER_WRITE_BIT)};
    struct mesa_dc *d=mesa_dc_new();if(!d)return RMI_ERR_NOMEM;
    uint32_t o=mesa_dc_in(d,&b,sizeof(b));
    uint32_t src=ending?VK_PIPELINE_STAGE_TRANSFER_BIT:VK_PIPELINE_STAGE_TRANSFER_BIT|VK_PIPELINE_STAGE_HOST_BIT;
    uint32_t dst=ending?VK_PIPELINE_STAGE_HOST_BIT:VK_PIPELINE_STAGE_TRANSFER_BIT;
    if(mesa_dc_call(d,"vkCmdPipelineBarrier",10,(uint64_t[]){cmd,src,dst,0,1,o,0,0,0,0},1u<<5,0)<0){mesa_dc_free(d);return RMI_ERR_NOMEM;}
    return native_run(d,false,NULL,0,unsafe);
}
static int record_fill(const struct gpu_vk_session_view *v,struct transfer_command *c,const uint64_t *a,bool *unsafe) {
    uint64_t off=a[2],size=a[3],native=0;
    if(!a[1]||a[1]>INT64_MAX || (off&3) || !size || (size!=UINT64_MAX&&((size&3)||size>UINT64_MAX-off)) || a[4]>UINT32_MAX)
        return RMI_ERR_INVAL;
    if(c->refs==REFS)return RMI_ERR_TOOBIG;
    int64_t token=(int64_t)a[1];
    int rc=gpu_vk_resource_buffer_ref_locked(v,token,VK_BUFFER_USAGE_TRANSFER_DST_BIT,off,size,&native);
    if(rc)return rc;
    c->pinned[c->refs++]=token;
    rc=barrier(c->native,false,unsafe);
    if(!rc)rc=simple("vkCmdFillBuffer",5,(uint64_t[]){c->native,native,off,size,a[4]},false,unsafe);
    if(rc && !*unsafe)gpu_vk_resource_buffer_unref_locked(v,c->pinned[--c->refs]);
    return rc;
}
static int record_copy(const struct gpu_vk_session_view *v,struct transfer_command *c,const uint64_t *a,bool *unsafe) {
    int64_t st=(int64_t)a[1],dt=(int64_t)a[2];
    uint64_t so=a[3],to=a[4],size=a[5],src=0,dst=0;
    if(st<=0||dt<=0||!size||size==UINT64_MAX||size>UINT64_MAX-so||size>UINT64_MAX-to||
        (st==dt && so<to+size && to<so+size))return RMI_ERR_INVAL;
    if(c->refs>REFS-2)return RMI_ERR_TOOBIG;
    int rc=gpu_vk_resource_buffer_ref_locked(v,st,VK_BUFFER_USAGE_TRANSFER_SRC_BIT,so,size,&src);
    if(rc)return rc;
    c->pinned[c->refs++]=st;
    rc=gpu_vk_resource_buffer_ref_locked(v,dt,VK_BUFFER_USAGE_TRANSFER_DST_BIT,to,size,&dst);
    if(rc){gpu_vk_resource_buffer_unref_locked(v,c->pinned[--c->refs]);return rc;}
    c->pinned[c->refs++]=dt;
    rc=barrier(c->native,false,unsafe);
    if(!rc) {
        VkBufferCopy copy={.srcOffset=so,.dstOffset=to,.size=size};
        struct mesa_dc *d=mesa_dc_new();
        if(!d)rc=RMI_ERR_NOMEM;
        else {
            uint32_t o=mesa_dc_in(d,&copy,sizeof(copy));
            if(mesa_dc_call(d,"vkCmdCopyBuffer",5,(uint64_t[]){c->native,src,dst,1,o},1u<<4,0)<0){mesa_dc_free(d);rc=RMI_ERR_NOMEM;}
            else rc=native_run(d,false,NULL,0,unsafe);
        }
    }
    if(rc && !*unsafe){gpu_vk_resource_buffer_unref_locked(v,c->pinned[--c->refs]);gpu_vk_resource_buffer_unref_locked(v,c->pinned[--c->refs]);}
    return rc;
}
static int submit(const struct gpu_vk_session_view *v,struct transfer_command *c,bool *unsafe) {
    uint64_t fence=0;
    VkFenceCreateInfo fi={.sType=VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    int rc=native_create("vkCreateFence",v->device,&fi,sizeof(fi),&fence,false,unsafe);
    if(rc)return rc;
    VkSubmitInfo si={.sType=VK_STRUCTURE_TYPE_SUBMIT_INFO,.commandBufferCount=1};
    struct mesa_dc *d=mesa_dc_new();
    if(!d){rc=RMI_ERR_NOMEM;goto done;}
    uint32_t co=mesa_dc_in(d,&c->native,8),io=mesa_dc_in(d,&si,sizeof(si));
    mesa_dc_fix(d,io+offsetof(VkSubmitInfo,pCommandBuffers),co);
    if(mesa_dc_call(d,"vkQueueSubmit",4,(uint64_t[]){v->queue,1,io,fence},4,0)<0){mesa_dc_free(d);rc=RMI_ERR_NOMEM;goto done;}
    rc=native_run(d,true,NULL,0,unsafe);
    if(rc) {*unsafe=true;goto done;}
    d=mesa_dc_new();
    if(!d){*unsafe=true;rc=RMI_ERR_NOMEM;goto done;}
    uint32_t f=mesa_dc_in(d,&fence,8);
    if(mesa_dc_call(d,"vkWaitForFences",5,(uint64_t[]){v->device,1,f,1,1000000000ULL},4,0)<0){
        mesa_dc_free(d);*unsafe=true;rc=RMI_ERR_NOMEM;goto done;
    }
    rc=native_run(d,true,NULL,0,unsafe);
    if(rc)*unsafe=true;
    else if(c->once)c->phase=T_COMPLETE;
done:
    if(!*unsafe && fence) {
        int dr=simple("vkDestroyFence",3,(uint64_t[]){v->device,fence,0},false,unsafe);
        if(dr){*unsafe=true;if(!rc)rc=dr;}
    }
    return rc;
}
bool gpu_vk_transfer_drop(int owner,int64_t session,bool host_alive) {
    bool ok=true,unsafe=false;
    for(unsigned i=0;i<POOLS;i++) {
        struct transfer_pool *p=&pools[i];
        if(!p->token||p->owner!=owner||p->session!=session)continue;
        if(host_alive&&ok&&simple("vkDestroyCommandPool",3,(uint64_t[]){p->device,p->native,0},false,&unsafe))ok=false;
        struct gpu_vk_session_view v={.owner=owner,.session=session,.device=p->device};
        for(unsigned j=0;j<COMMANDS;j++)unref(&v,&p->commands[j]);
        memset(p,0,sizeof(*p));
    }
    return ok&&!unsafe;
}
static int transfer(const struct gpu_vk_session_view *v,unsigned op,const uint64_t *a,int64_t *out,bool *unsafe) {
    *out=0;
    struct transfer_pool *p=NULL;
    struct transfer_command *c=NULL;
    int rc;
    switch(op) {
    case T_FAMILY:*out=v->family;return RMI_OK;
    case T_CREATE_POOL:
        if(a[0]!=v->family||a[1]&~(uint64_t)(VK_COMMAND_POOL_CREATE_TRANSIENT_BIT|VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT))return RMI_ERR_INVAL;
        if(serial==INT64_MAX)return RMI_ERR_TOOBIG;
        for(unsigned i=0;i<POOLS;i++)if(!pools[i].token){p=&pools[i];break;}
        if(!p)return RMI_ERR_BUSY;
        { VkCommandPoolCreateInfo pi={.sType=VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,.flags=(uint32_t)a[1],.queueFamilyIndex=v->family};
          uint64_t native=0;rc=native_create("vkCreateCommandPool",v->device,&pi,sizeof(pi),&native,false,unsafe);
          if(rc)return rc;
          *p=(struct transfer_pool){.owner=v->owner,.session=v->session,.token=++serial,.device=v->device,.native=native,.flags=(uint32_t)a[1]};
          *out=p->token;return RMI_OK; }
    case T_DESTROY_POOL:case T_RESET_POOL:case T_ALLOC:
        p=find_pool(v,(int64_t)a[0]);if(!p)return RMI_ERR_NOENT;
        if(op==T_DESTROY_POOL) {
            rc=simple("vkDestroyCommandPool",3,(uint64_t[]){v->device,p->native,0},false,unsafe);
            if(!rc){for(unsigned j=0;j<COMMANDS;j++)unref(v,&p->commands[j]);memset(p,0,sizeof(*p));}
            return rc;
        }
        if(op==T_RESET_POOL) {
            if(a[1]&~(uint64_t)VK_COMMAND_POOL_RESET_RELEASE_RESOURCES_BIT)return RMI_ERR_INVAL;
            rc=simple("vkResetCommandPool",3,(uint64_t[]){v->device,p->native,a[1]},true,unsafe);
            if(!rc)for(unsigned j=0;j<COMMANDS;j++){unref(v,&p->commands[j]);p->commands[j].phase=T_INITIAL;p->commands[j].once=false;}
            return rc;
        }
        if(serial==INT64_MAX)return RMI_ERR_TOOBIG;
        for(unsigned j=0;j<COMMANDS;j++)if(!p->commands[j].token){c=&p->commands[j];break;}
        if(!c)return RMI_ERR_BUSY;
        { VkCommandBufferAllocateInfo ai={.sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,.commandPool=p->native,
              .level=VK_COMMAND_BUFFER_LEVEL_PRIMARY,.commandBufferCount=1};
          uint64_t native=0;rc=native_create("vkAllocateCommandBuffers",v->device,&ai,sizeof(ai),&native,true,unsafe);
          if(rc)return rc;
          *c=(struct transfer_command){.token=++serial,.native=native};
          *out=c->token;return RMI_OK; }
    default:break;
    }
    c=find_cmd(v,(int64_t)a[0],&p);if(!c)return RMI_ERR_NOENT;
    switch(op) {
    case T_FREE:
        if(a[1]!=(uint64_t)p->token)return RMI_ERR_NOENT;
        return free_cmd(v,p,c,unsafe);
    case T_RESET:
        if(!(p->flags&VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT)||a[1]&~(uint64_t)VK_COMMAND_BUFFER_RESET_RELEASE_RESOURCES_BIT)return RMI_ERR_INVAL;
        rc=simple("vkResetCommandBuffer",2,(uint64_t[]){c->native,a[1]},true,unsafe);
        if(!rc){unref(v,c);c->phase=T_INITIAL;c->once=false;}return rc;
    case T_BEGIN:
        if(c->phase!=T_INITIAL || a[1]&~(uint64_t)VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT)return RMI_ERR_INVAL;
        { VkCommandBufferBeginInfo bi={.sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,.flags=(uint32_t)a[1]};
          struct mesa_dc *d=mesa_dc_new();if(!d)return RMI_ERR_NOMEM;
          uint32_t o=mesa_dc_in(d,&bi,sizeof(bi));
          if(mesa_dc_call(d,"vkBeginCommandBuffer",2,(uint64_t[]){c->native,o},2,0)<0){mesa_dc_free(d);return RMI_ERR_NOMEM;}
          rc=native_run(d,true,NULL,0,unsafe);
          if(!rc){c->phase=T_RECORDING;c->once=a[1]!=0;}
          else *unsafe=true;
          return rc; }
    case T_FILL:case T_COPY:
        if(c->phase!=T_RECORDING)return RMI_ERR_INVAL;
        return op==T_FILL?record_fill(v,c,a,unsafe):record_copy(v,c,a,unsafe);
    case T_END:
        if(c->phase!=T_RECORDING)return RMI_ERR_INVAL;
        rc=barrier(c->native,true,unsafe);
        if(!rc)rc=simple("vkEndCommandBuffer",1,&c->native,true,unsafe);
        if(!rc)c->phase=T_EXECUTABLE;
        else *unsafe=true; /* Native command-buffer state may be invalid. */
        return rc;
    case T_SUBMIT:
        if(c->phase!=T_EXECUTABLE)return RMI_ERR_INVAL;
        return submit(v,c,unsafe);
    default:return RMI_ERR_INVAL;
    }
}

static int call(void *ctx,const rmi_value_t *a,int n,rmi_value_t *ret,int cap) {
    (void)ctx;
    struct process *p=rmi_caller();if(!p||p->abi!=PROC_ABI_RMI||p->exiting||p->done)return RMI_ERR_ACCESS;
    static const uint8_t counts[]={0,2,1,2,1,2,2,2,1,5,6,1};
    if(!a||n!=3||a[0].type!=RMI_INT||a[0].u.i<=0||a[1].type!=RMI_INT||
        a[1].u.i<0||(uint64_t)a[1].u.i>=sizeof(counts)||a[2].type!=RMI_BYTES||
        a[2].u.b.len!=counts[a[1].u.i]*8u||(a[2].u.b.len&&!a[2].u.b.data))return RMI_ERR_INVAL;
    if(!ret||cap<1)return RMI_ERR_TOOBIG;
    uint64_t args[6]={0};if(a[2].u.b.len)memcpy(args,a[2].u.b.data,a[2].u.b.len);
    struct gpu_vk_session_view v;
    int rc=gpu_vk_session_enter(p->pid,a[0].u.i,&v);if(rc)return rmi_error(rc);
    int64_t result=0;bool unsafe=false;
    rc=transfer(&v,(unsigned)a[1].u.i,args,&result,&unsafe);
    if(unsafe)gpu_vk_session_poison();
    gpu_vk_session_leave();
    if(rc)return rc;
    rmi_value_clear(ret);ret->type=RMI_INT;ret->u.i=result;return 1;
}
static const struct rmi_sym_def symbols[]={
    RMI_FUNC_DEF("call",RMI_ACCESS_PUBLIC_RW,call,NULL,"(session:int,opcode:int,operands:bytes)->int"),RMI_SYM_LAST
};
RMI_SPACE_REGISTER(gpu_vk_transfer,"Owner command pools, buffers and fenced buffer transfers",RMI_ACCESS_PUBLIC_READ,symbols);
