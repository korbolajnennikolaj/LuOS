/* SPDX-License-Identifier: MIT */
#include "drivers/GPU/gpu_vk_transfer.h"
#include "drivers/GPU/gpu_vk_descriptors.h"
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
#define VK_REGION_QUOTA 4096u
#define VK_REGION_BYTES (256ull<<20)
#define WAIT_MS 5000u
#define TRANSFER_TOKEN_BASE 0x4000000000000000LL
enum {T_FAMILY=0,T_CREATE_POOL,T_DESTROY_POOL,T_RESET_POOL,T_ALLOC,T_FREE,T_RESET,T_BEGIN,T_END,T_FILL,T_COPY,T_SUBMIT,
      T_FENCE_CREATE,T_FENCE_DESTROY,T_FENCE_GET,T_FENCE_RESET,T_FENCE_WAIT,T_SUBMIT_FENCE,T_SEM_CREATE,T_SEM_DESTROY,T_SUBMIT_SYNC,T_IMAGE_BARRIER,T_BUFFER_TO_IMAGE,T_IMAGE_TO_BUFFER,T_MD_BIND,T_MD_PUSH,T_GRAPH_BIND,T_GRAPH_VERTEX,T_GRAPH_VIEWPORT,T_GRAPH_SCISSOR,T_GRAPH_DRAW,T_GRAPH_INDEX,T_GRAPH_INDEXED,T_GRAPH_INDIRECT};
enum {T_INITIAL,T_RECORDING,T_EXECUTABLE,T_COMPLETE};
struct cmd_image { int64_t token,acquisition; uint32_t before,after; bool discard,full_defined,ownership_acquired; };
/* Exact index ranges retained by the immutable command-buffer lease. This
 * is a bounded index inspection cache, not an application-controlled hint. */
struct frozen_range { int64_t id; uint64_t start; uint32_t count, width, min, max; };
#define FROZEN_RANGE_CACHE 256u
struct transfer_command {
    int64_t token;
    uint64_t native;
    unsigned phase, refs,regions,extra_barriers;uint64_t region_bytes;
    bool once,rendering;
    unsigned images,views; struct cmd_image image[REFS]; int64_t view[REFS];
    unsigned md_layout_count,md_set_count;int64_t md_layout[REFS],md_set[REFS];
    unsigned writes_n,frozen_n;int64_t writes[REFS],frozen[REFS];
    unsigned graphics_count;int64_t graphics[REFS];
    struct {
        int64_t current,vb[4],set_layout,sets[8],push_layout,image[9],index;
        uint32_t index_width;uint64_t index_offset;
        uint64_t off[4],initialized[2],work;
        unsigned topology,draws,checked_indices,attached,colors,fmt[4],depth,vw,vh,sx,sy,sw,sh,rx,ry,rw,rh;
        bool scissor,scope;
    } g;
    unsigned nranges, indexed_invocations;
    struct frozen_range ranges[FROZEN_RANGE_CACHE];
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
#define FENCES 16u
#define FENCE_SLICE_NS 2000000ull
struct transfer_fence {
    int owner;
    int64_t session, token;
    uint64_t device, native;
};
static struct transfer_fence fences[FENCES];

static struct transfer_fence *find_fence(const struct gpu_vk_session_view *v, uint64_t token) {
    if (!token || token > INT64_MAX) return NULL;
    for (unsigned i = 0; i < FENCES; ++i) {
        struct transfer_fence *f = &fences[i];
        if ((uint64_t)f->token == token && f->owner == v->owner &&
            f->session == v->session && f->device == v->device) return f;
    }
    return NULL;
}

#define SEMAPHORES 32u
#define SYNC_COUNT 4u
struct transfer_semaphore {
    int owner;
    int64_t session,token;
    uint64_t device,native;
    bool signaled;
};
static struct transfer_semaphore semaphores[SEMAPHORES];
static struct transfer_semaphore *find_sem(const struct gpu_vk_session_view *v,uint64_t token) {
    for(unsigned i=0;token && i<SEMAPHORES;i++) {
        struct transfer_semaphore *s=&semaphores[i];
        if((uint64_t)s->token==token && s->owner==v->owner && s->device==v->device && s->session==v->session)return s;
    }
    return NULL;
}
struct binary_submit {
    unsigned nw,ns;
    uint64_t wait[SYNC_COUNT],signal[SYNC_COUNT];
    uint32_t stages[SYNC_COUNT];
    struct transfer_semaphore *consume[SYNC_COUNT],*produce[SYNC_COUNT];
};
/* The private graphics queue is synchronously retired. A wait on a token
 * which has no completed producer would deadlock this same session. */
static int prepare_sync(const struct gpu_vk_session_view *v,const uint64_t *a,unsigned argc,struct binary_submit *b){
    if(argc<4 || a[2]>SYNC_COUNT || a[3]>SYNC_COUNT || argc!=4+2*a[2]+a[3])return RMI_ERR_INVAL;
    b->nw=(unsigned)a[2];b->ns=(unsigned)a[3];
    for(unsigned i=0;i<b->nw;i++){
        struct transfer_semaphore *s=find_sem(v,a[4+2*i]);if(!s)return RMI_ERR_NOENT;
        uint64_t stages=a[5+2*i];
        /* Portable baseline queue stages; do not enable optional geometry,
         * tessellation, compute or extension stages on an unqueried queue. */
        const unsigned allowed=VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT|VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT|
            VK_PIPELINE_STAGE_VERTEX_INPUT_BIT|VK_PIPELINE_STAGE_VERTEX_SHADER_BIT|
            VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT|VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT|
            VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT|VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT|
            VK_PIPELINE_STAGE_TRANSFER_BIT|VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT|
            VK_PIPELINE_STAGE_ALL_GRAPHICS_BIT|VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
        if(!s->signaled || !stages || (stages & ~(uint64_t)allowed))return RMI_ERR_INVAL;
        for(unsigned j=0;j<i;j++)if(b->consume[j]==s)return RMI_ERR_INVAL;
        b->consume[i]=s;b->wait[i]=s->native;b->stages[i]=(uint32_t)stages;
    }
    for(unsigned i=0;i<b->ns;i++){
        struct transfer_semaphore *s=find_sem(v,a[4+2*b->nw+i]);if(!s)return RMI_ERR_NOENT;
        bool consumed=false;
        for(unsigned j=0;j<b->nw;j++)if(b->consume[j]==s)consumed=true;
        for(unsigned j=0;j<i;j++)if(b->produce[j]==s)return RMI_ERR_INVAL;
        if(s->signaled && !consumed)return RMI_ERR_INVAL;
        b->produce[i]=s;b->signal[i]=s->native;
    }
    return RMI_OK;
}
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
#include "gpu_vk_transfer_leases.inc"
static void unref(const struct gpu_vk_session_view *v,struct transfer_command *c) {
    c->nranges=c->indexed_invocations=0;index_unfreeze(v,c,0);c->writes_n=0;c->regions=0;c->region_bytes=0;c->extra_barriers=0;
    while(c->graphics_count)gpu_vk_profile_pipeline_unref_locked(v,c->graphics[--c->graphics_count]);
    memset(&c->g,0,sizeof(c->g));
    while(c->md_set_count)gpu_vk_mixed_set_unref_locked(v,c->md_set[--c->md_set_count]);
    while(c->md_layout_count)gpu_vk_mixed_pipeline_unref_locked(v,c->md_layout[--c->md_layout_count]);
    while(c->views)gpu_vk_resource_view_unref_locked(v,c->view[--c->views]);
    while(c->images)gpu_vk_resource_image_unref_locked(v,c->image[--c->images].token);
    c->rendering=false;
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
    int rc=index_write_check(v,c,token);if(rc)return rc;
    rc=gpu_vk_resource_buffer_ref_locked(v,token,VK_BUFFER_USAGE_TRANSFER_DST_BIT,off,size,&native);
    if(rc)return rc;
    c->pinned[c->refs++]=token;
    rc=barrier(c->native,false,unsafe);
    if(!rc)rc=simple("vkCmdFillBuffer",5,(uint64_t[]){c->native,native,off,size,a[4]},false,unsafe);
    if(!rc)index_write_commit(c,token);
    if(rc && !*unsafe)gpu_vk_resource_buffer_unref_locked(v,c->pinned[--c->refs]);
    return rc;
}
static int record_copy(const struct gpu_vk_session_view *v,struct transfer_command *c,const uint64_t *a,bool *unsafe) {
    int64_t st=(int64_t)a[1],dt=(int64_t)a[2];
    uint64_t so=a[3],to=a[4],size=a[5],src=0,dst=0;
    if(st<=0||dt<=0||!size||size==UINT64_MAX||size>UINT64_MAX-so||size>UINT64_MAX-to||
        (st==dt && so<to+size && to<so+size))return RMI_ERR_INVAL;
    if(c->regions>=VK_REGION_QUOTA||size>VK_REGION_BYTES-c->region_bytes)return RMI_ERR_TOOBIG;
    bool src_known=index_known(c->pinned,c->refs,st);
    bool dst_known=st==dt||index_known(c->pinned,c->refs,dt);
    if((unsigned)!src_known+(unsigned)!dst_known>REFS-c->refs)return RMI_ERR_TOOBIG;
    unsigned before=c->refs;
    int rc=index_write_check(v,c,dt);if(rc)return rc;
    rc=gpu_vk_resource_buffer_ref_locked(v,st,VK_BUFFER_USAGE_TRANSFER_SRC_BIT,so,size,&src);
    if(rc)return rc;
    if(src_known)gpu_vk_resource_buffer_unref_locked(v,st);else c->pinned[c->refs++]=st;
    rc=gpu_vk_resource_buffer_ref_locked(v,dt,VK_BUFFER_USAGE_TRANSFER_DST_BIT,to,size,&dst);
    if(rc){while(c->refs>before)gpu_vk_resource_buffer_unref_locked(v,c->pinned[--c->refs]);return rc;}
    if(dst_known)gpu_vk_resource_buffer_unref_locked(v,dt);else c->pinned[c->refs++]=dt;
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
    if(!rc){index_write_commit(c,dt);c->regions++;c->region_bytes+=size;}
    if(rc && !*unsafe)while(c->refs>before)gpu_vk_resource_buffer_unref_locked(v,c->pinned[--c->refs]);
    return rc;
}
/* Positive Vulkan results are normal synchronization outcomes, distinct
 * from e.g. a transport timeout. Only fixed, trusted command names and
 * native handles resolved inside the current owner/session reach Mesa. */
static int fence_result(struct mesa_dc *d, int expected, int64_t *out, bool *unsafe) {
    uint64_t raw = UINT64_MAX;
    int tr = mesa_dc_run(d, &raw, 1, NULL, 0, WAIT_MS);
    mesa_dc_free(d);
    if (tr) { *unsafe = true; return rmi_error(tr); }
    int32_t result = (int32_t)raw;
    if (result == VK_SUCCESS || result == expected) { *out = result; return RMI_OK; }
    if (result == -4 /* VK_ERROR_DEVICE_LOST */) *unsafe = true;
    return result == VK_ERROR_OUT_OF_HOST_MEMORY || result == VK_ERROR_OUT_OF_DEVICE_MEMORY
           ? RMI_ERR_NOMEM : RMI_ERR_IO;
}

static int fence_status(const struct transfer_fence *f, int64_t *out, bool *unsafe) {
    struct mesa_dc *d = mesa_dc_new();
    if (!d) return RMI_ERR_NOMEM;
    if (mesa_dc_call(d, "vkGetFenceStatus", 2, (uint64_t[]){f->device, f->native}, 0, 0) < 0) {
        mesa_dc_free(d); return RMI_ERR_NOMEM;
    }
    return fence_result(d, VK_NOT_READY, out, unsafe);
}

static int fence_op(const struct gpu_vk_session_view *v, unsigned op, const uint64_t *a,
                    unsigned argc, int64_t *out, bool *unsafe) {
    struct transfer_fence *f;
    if (op == T_FENCE_CREATE) {
        if (argc != 1 || (a[0] & ~(uint64_t)VK_FENCE_CREATE_SIGNALED_BIT)) return RMI_ERR_INVAL;
        unsigned i;
        for (i = 0; i < FENCES && fences[i].token; ++i) {}
        if (i == FENCES || serial == INT64_MAX) return RMI_ERR_NOSPACE;
        VkFenceCreateInfo info = {.sType=VK_STRUCTURE_TYPE_FENCE_CREATE_INFO,.flags=(uint32_t)a[0]};
        uint64_t native;
        int rc = native_create("vkCreateFence", v->device, &info, sizeof(info), &native, false, unsafe);
        if (rc) return rc;
        fences[i] = (struct transfer_fence){v->owner, v->session, ++serial, v->device, native};
        *out = serial;
        return RMI_OK;
    }
    if (op == T_FENCE_GET || op == T_FENCE_DESTROY) {
        if (argc != 1) return RMI_ERR_INVAL;
        f = find_fence(v, a[0]);
        if (!f) return RMI_ERR_NOENT;
        if (op == T_FENCE_GET) return fence_status(f, out, unsafe);
        int rc = simple("vkDestroyFence", 3, (uint64_t[]){v->device,f->native,0}, false, unsafe);
        if (!rc) memset(f, 0, sizeof(*f));
        return rc;
    }
    unsigned skip = op == T_FENCE_WAIT ? 2 : 0;
    if (argc <= skip || argc - skip > FENCES ||
        (skip && (a[0] > 1 || a[1] > FENCE_SLICE_NS))) return RMI_ERR_INVAL;
    unsigned count = argc - skip;
    uint64_t native[FENCES];
    for (unsigned i = 0; i < count; ++i) {
        f = find_fence(v, a[skip+i]);
        if (!f) return RMI_ERR_NOENT;
        for (unsigned j = 0; j < i; ++j) if (native[j] == f->native) return RMI_ERR_INVAL;
        native[i] = f->native;
    }
    struct mesa_dc *d = mesa_dc_new();
    if (!d) return RMI_ERR_NOMEM;
    uint32_t buf = mesa_dc_in(d, native, count * sizeof(*native));
    int rc = skip ? mesa_dc_call(d, "vkWaitForFences", 5, (uint64_t[]){v->device,count,buf,a[0],a[1]}, 4, 0)
                  : mesa_dc_call(d, "vkResetFences", 3, (uint64_t[]){v->device,count,buf}, 4, 0);
    if (rc < 0) { mesa_dc_free(d); return RMI_ERR_NOMEM; }
    return fence_result(d, skip ? VK_TIMEOUT : VK_SUCCESS, out, unsafe);
}

#include "../../../userspace/rmi/libc/include/rmi/vk_dynamic_wire.h"
#include "gpu_vk_transfer_images.inc"

static int submit(const struct gpu_vk_session_view *v,struct transfer_command *c,struct transfer_fence *external,struct binary_submit *b,bool *unsafe) {
    if(c){int checked=checked_layouts(v,c);if(checked)return checked;}
    uint64_t fence=external ? external->native : 0;
    VkFenceCreateInfo fi={.sType=VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    int rc;
    if (external) {
        int64_t status = 0;
        rc = fence_status(external, &status, unsafe);
        if (!rc && status != VK_NOT_READY) return RMI_ERR_INVAL;
    } else rc=native_create("vkCreateFence",v->device,&fi,sizeof(fi),&fence,false,unsafe);
    if(rc)return rc;
    VkSubmitInfo si={.sType=VK_STRUCTURE_TYPE_SUBMIT_INFO,.commandBufferCount=c?1u:0u,
        .waitSemaphoreCount=b?b->nw:0,.signalSemaphoreCount=b?b->ns:0};
    struct mesa_dc *d=mesa_dc_new();
    if(!d){rc=RMI_ERR_NOMEM;goto done;}
    uint32_t io=mesa_dc_in(d,&si,sizeof(si));
    if(c)mesa_dc_fix(d,io+offsetof(VkSubmitInfo,pCommandBuffers),mesa_dc_in(d,&c->native,8));
    if(b && b->nw){
        mesa_dc_fix(d,io+offsetof(VkSubmitInfo,pWaitSemaphores),mesa_dc_in(d,b->wait,8*b->nw));
        mesa_dc_fix(d,io+offsetof(VkSubmitInfo,pWaitDstStageMask),mesa_dc_in(d,b->stages,4*b->nw));
    }
    if(b && b->ns)
        mesa_dc_fix(d,io+offsetof(VkSubmitInfo,pSignalSemaphores),mesa_dc_in(d,b->signal,8*b->ns));
    if(mesa_dc_call(d,"vkQueueSubmit",4,(uint64_t[]){v->queue,1,io,fence},4,0)<0){mesa_dc_free(d);rc=RMI_ERR_NOMEM;goto done;}
    rc=native_run(d,true,NULL,0,unsafe);
    if(rc) {*unsafe=true;goto done;}
    /* A positive Vulkan timeout only means that work is pending. The first
     * software draw may compile a shader variant on the queue worker. Keep
     * resources pinned and distinguish pending work from host transport loss.
     * Each native wait and the total number of slices are both bounded. */
    unsigned slices=c&&c->g.work&&v->software?1200u:40u;
    int64_t status=VK_TIMEOUT;
    for(unsigned j=0;j<slices&&status==VK_TIMEOUT;j++){
        d=mesa_dc_new();if(!d){rc=RMI_ERR_NOMEM;break;}
        uint32_t f=mesa_dc_in(d,&fence,8);
        if(mesa_dc_call(d,"vkWaitForFences",5,(uint64_t[]){v->device,1,f,1,25000000ULL},4,0)<0){
            mesa_dc_free(d);rc=RMI_ERR_NOMEM;break;
        }
        rc=fence_result(d,VK_TIMEOUT,&status,unsafe);
        if(rc)break;
    }
    if(!rc&&status!=VK_SUCCESS)rc=RMI_ERR_TIMEOUT;
    if(rc)*unsafe=true;
    else {
        if(c) {
            for(unsigned i=0;i<c->images;i++){
                if(c->image[i].acquisition && gpu_vk_wsi_finalize_standard_locked(v,c->image[i].token,c->image[i].acquisition)){
                    rc=RMI_ERR_IO;*unsafe=true;goto done;}
                gpu_vk_resource_image_commit_locked(v,c->image[i].token,c->image[i].after);
            }
            if(c->once){
                /* Native fence SUCCESS and committed image state above.
                 * A one-time primary is no longer executable and cannot be
                 * replayed. Its buffer leases may now retire; executable or
                 * uncertain command buffers retain every ref as before. */
                c->phase=T_COMPLETE;
                unref(v,c);
            }
        }
        if(b){
            for(unsigned i=0;i<b->nw;i++)b->consume[i]->signaled=false;
            for(unsigned i=0;i<b->ns;i++)b->produce[i]->signaled=true;
        }
    }
done:
    if(!external && !*unsafe && fence) {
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
    for (unsigned i = 0; i < FENCES; ++i) {
        struct transfer_fence *f = &fences[i];
        if (!f->token || f->owner != owner || f->session != session) continue;
        if (host_alive && ok && simple("vkDestroyFence", 3,
            (uint64_t[]){f->device,f->native,0}, false, &unsafe)) ok=false;
        memset(f, 0, sizeof(*f));
    }
    for(unsigned i=0;i<SEMAPHORES;i++){
        struct transfer_semaphore *s=&semaphores[i];
        if(!s->token || s->owner!=owner || s->session!=session)continue;
        if(host_alive && ok && simple("vkDestroySemaphore",3,(uint64_t[]){s->device,s->native,0},false,&unsafe))ok=false;
        memset(s,0,sizeof(*s));
    }
    return ok&&!unsafe;
}
#include "gpu_vk_transfer_mixed.inc"
#include "gpu_vk_transfer_graphics.inc"
#include "gpu_vk_transfer_indexed.inc"
static int transfer(const struct gpu_vk_session_view *v,unsigned op,const uint64_t *a,unsigned argc,int64_t *out,bool *unsafe) {
    *out=0;
    if (op >= T_FENCE_CREATE && op <= T_FENCE_WAIT) return fence_op(v, op, a, argc, out, unsafe);
    struct transfer_pool *p=NULL;
    struct transfer_command *c=NULL;
    int rc;
    switch(op) {
    case T_SEM_CREATE:{
        if(serial==INT64_MAX)return RMI_ERR_TOOBIG;
        for(unsigned i=0;i<SEMAPHORES;i++)if(!semaphores[i].token){
            VkSemaphoreCreateInfo si={.sType=VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
            uint64_t native=0;rc=native_create("vkCreateSemaphore",v->device,&si,sizeof(si),&native,false,unsafe);
            if(rc)return rc;
            semaphores[i]=(struct transfer_semaphore){.owner=v->owner,.session=v->session,.token=++serial,.device=v->device,.native=native};
            *out=semaphores[i].token;return RMI_OK;
        }
        return RMI_ERR_BUSY;
    }
    case T_SEM_DESTROY:{
        struct transfer_semaphore *s=find_sem(v,a[0]);if(!s)return RMI_ERR_NOENT;
        rc=simple("vkDestroySemaphore",3,(uint64_t[]){v->device,s->native,0},false,unsafe);
        if(!rc)memset(s,0,sizeof(*s));
        return rc;
    }
    case T_SUBMIT_SYNC:{
        struct binary_submit sync={0};rc=prepare_sync(v,a,argc,&sync);if(rc)return rc;
        struct transfer_fence *f=a[1]?find_fence(v,a[1]):NULL;
        if(a[1]&&!f)return RMI_ERR_NOENT;
        if(a[0]){
            c=find_cmd(v,(int64_t)a[0],&p);if(!c)return RMI_ERR_NOENT;
            if(c->phase!=T_EXECUTABLE)return RMI_ERR_INVAL;
        }
        return submit(v,c,f,&sync,unsafe);
    }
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
    case T_GRAPH_INDEX:case T_GRAPH_INDEXED:case T_GRAPH_INDIRECT:
        if(c->phase!=T_RECORDING)return RMI_ERR_INVAL;
        if(op==T_GRAPH_INDEX)return graph_index_bind(v,c,a,unsafe);
        return graph_indexed(v,c,a,op==T_GRAPH_INDIRECT,unsafe);
    case T_GRAPH_BIND:case T_GRAPH_VERTEX:case T_GRAPH_VIEWPORT:case T_GRAPH_SCISSOR:case T_GRAPH_DRAW:
        if(c->phase!=T_RECORDING)return RMI_ERR_INVAL;
        if(op==T_GRAPH_BIND)return graph_bind(v,c,(int64_t)a[1],unsafe);
        if(op==T_GRAPH_VERTEX)return graph_vertex(v,c,a,argc,unsafe);
        if(op==T_GRAPH_DRAW)return graph_draw(v,c,a,unsafe,NULL,0,0,0);
        return graph_viewport(c,a,op==T_GRAPH_VIEWPORT,unsafe);
    case T_MD_BIND:case T_MD_PUSH:return cmd_md_record(v,c,a,argc,op==T_MD_BIND,unsafe);
    case T_IMAGE_BARRIER:
        if(c->phase!=T_RECORDING||c->rendering)return RMI_ERR_INVAL;
        return image_barrier(v,c,a,unsafe);
    case T_BUFFER_TO_IMAGE:case T_IMAGE_TO_BUFFER:
        if(c->phase!=T_RECORDING||c->rendering)return RMI_ERR_INVAL;
        return image_copy(v,c,a,op==T_BUFFER_TO_IMAGE,unsafe);
    case T_FILL:case T_COPY:
        if(c->phase!=T_RECORDING||c->rendering)return RMI_ERR_INVAL;
        return op==T_FILL?record_fill(v,c,a,unsafe):record_copy(v,c,a,unsafe);
    case T_END:
        if(c->phase!=T_RECORDING||c->rendering)return RMI_ERR_INVAL;
        rc=barrier(c->native,true,unsafe);
        if(!rc)rc=simple("vkEndCommandBuffer",1,&c->native,true,unsafe);
        if(!rc)c->phase=T_EXECUTABLE;
        else *unsafe=true; /* Native command-buffer state may be invalid. */
        return rc;
    case T_SUBMIT:case T_SUBMIT_FENCE: {
        if(c->phase!=T_EXECUTABLE)return RMI_ERR_INVAL;
        struct transfer_fence *f = op == T_SUBMIT_FENCE ? find_fence(v, a[1]) : NULL;
        if (op == T_SUBMIT_FENCE && !f) return RMI_ERR_NOENT;
        return submit(v,c,f,NULL,unsafe);
    }
    default:return RMI_ERR_INVAL;
    }
}

/* Trusted WSI callers already hold the same session guard. Never consume a
 * client token by hand: both acquire and present use actual VkQueueSubmit. */
static int wsi_sync(const struct gpu_vk_session_view *v,uint64_t *a,unsigned n) {
    int64_t ignore=0;bool unsafe=false;
    int r=transfer(v,T_SUBMIT_SYNC,a,n,&ignore,&unsafe);
    if(unsafe)gpu_vk_session_poison();
    if(r==RMI_OK)return GPU_OK;
    if(r==RMI_ERR_NOMEM)return GPU_ERR_NOMEM;
    if(r==RMI_ERR_INVAL || r==RMI_ERR_NOENT)return GPU_ERR_PARAM;
    if(r==RMI_ERR_TIMEOUT)return GPU_ERR_TIMEOUT;
    return GPU_ERR_DRM;
}
int gpu_vk_transfer_wsi_signal_locked(const struct gpu_vk_session_view *v,uint64_t sem,uint64_t fence) {
    if(!v || (!sem && !fence))return GPU_ERR_PARAM;
    uint64_t a[]={0,fence,0,sem?1u:0u,sem};
    return wsi_sync(v,a,sem?5:4);
}
int gpu_vk_transfer_wsi_wait_locked(const struct gpu_vk_session_view *v,const uint64_t *sems,unsigned n) {
    if(!v || n>SYNC_COUNT || (n&&!sems))return GPU_ERR_PARAM;
    if(!n)return GPU_OK;
    uint64_t a[4+2*SYNC_COUNT]={0,0,n,0};
    for(unsigned i=0;i<n;i++){a[4+2*i]=sems[i];a[5+2*i]=VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;}
    return wsi_sync(v,a,4+2*n);
}

static int call(void *ctx,const rmi_value_t *a,int n,rmi_value_t *ret,int cap) {
    (void)ctx;
    struct process *p=rmi_caller();if(!p||p->abi!=PROC_ABI_RMI||p->exiting||p->done)return RMI_ERR_ACCESS;
    static const uint8_t counts[]={0,2,1,2,1,2,2,2,1,5,6,1,1,1,1,255,255,2,0,1,255,13,15,15,255,255,2,255,7,5,5,4,6,5};
    if(!a||n!=3||a[0].type!=RMI_INT||a[0].u.i<=0||a[1].type!=RMI_INT||
        a[1].u.i<0||(uint64_t)a[1].u.i>=sizeof(counts)||a[2].type!=RMI_BYTES||
        a[2].u.b.len>8u*37u||(a[2].u.b.len&7u)||
        (counts[a[1].u.i]!=255 && a[2].u.b.len!=counts[a[1].u.i]*8u)||(a[2].u.b.len&&!a[2].u.b.data))return RMI_ERR_INVAL;
    if(!ret||cap<1)return RMI_ERR_TOOBIG;
    uint64_t args[37]={0};if(a[2].u.b.len)memcpy(args,a[2].u.b.data,a[2].u.b.len);
    struct gpu_vk_session_view v;
    int rc=gpu_vk_session_enter(p->pid,a[0].u.i,&v);if(rc)return rmi_error(rc);
    int64_t result=0;bool unsafe=false;
    rc=transfer(&v,(unsigned)a[1].u.i,args,a[2].u.b.len/8u,&result,&unsafe);
    if(unsafe)gpu_vk_session_poison();
    gpu_vk_session_leave();
    if(rc)return rc;
    rmi_value_clear(ret);ret->type=RMI_INT;ret->u.i=result;return 1;
}
#include "gpu_vk_transfer_batch.inc"
static const struct rmi_sym_def symbols[]={
    RMI_FUNC_DEF("clear_image",RMI_ACCESS_PUBLIC_RW,clear_image,NULL,"(s:int,cmd:int,image:int,layout:int,depth:int,value:bytes,ranges:bytes)->int"),
    RMI_FUNC_DEF("copy_image",RMI_ACCESS_PUBLIC_RW,copy_image,NULL,"(s:int,cmd:int,src:int,srcLayout:int,dst:int,dstLayout:int,regions:bytes)->int"),
    RMI_FUNC_DEF("image_batch",RMI_ACCESS_PUBLIC_RW,image_batch,NULL,"(s:int,cmd:int,buf:int,image:int,layout:int,upload:int,regions:bytes)->int"),
    RMI_FUNC_DEF("dependency",RMI_ACCESS_PUBLIC_RW,record_dependency,NULL,"(s:int,cmd:int,buf:int,offset:int,size:int,srcStage:int,dstStage:int,srcAccess:int,dstAccess:int)->int"),
    RMI_FUNC_DEF("call",RMI_ACCESS_PUBLIC_RW,call,NULL,"(session:int,opcode:int,operands:bytes)->int"),RMI_SYM_LAST
};
RMI_SPACE_REGISTER(gpu_vk_transfer,"Owner command pools, buffers and fenced buffer transfers",RMI_ACCESS_PUBLIC_READ,symbols);
