/* SPDX-License-Identifier: MIT */
/* Included after the existing RMI helpers. Owner tokens never encode Mesa handles. */
#include "drivers/GPU/gpu_vk_session.h"
static int vk_surface_err(int r) {
    if (r==GPU_ERR_TIMEOUT) return RMI_ERR_TIMEOUT;
    if (r==GPU_ERR_OVERFLOW) return RMI_ERR_TOOBIG;
    return scanout_err(r);
}
static int vk_surface_args(const rmi_value_t *a,int n,int want,rmi_value_t *ret,int cap,int results) {
    if (!a || n!=want) return RMI_ERR_INVAL;
    if (!ret || cap<results) return RMI_ERR_TOOBIG;
    for (int i=0;i<n;++i) if (a[i].type!=RMI_INT) return RMI_ERR_INVAL;
    return RMI_OK;
}
static int vk_surface_owner(void) {
    struct process *p=rmi_caller();
    return p && !p->exiting && !p->done?p->pid:-1;
}
static int vr_open(void *ctx,const rmi_value_t *a,int n,rmi_value_t *ret,int cap) {
    (void)ctx;
    int r=vk_surface_args(a,n,4,ret,cap,5);if (r) return r;
    if (a[0].u.i!=1 || a[3].u.i!=1 ||
        !((a[1].u.i==-1 && a[2].u.i==-1) || (a[1].u.i>=0 && a[1].u.i<GPU_DEVICE_MAX &&
          a[2].u.i>=0 && a[2].u.i<GPU_MON_MAX))) return RMI_ERR_INVAL;
    int owner=vk_surface_owner();if (owner<=0) return RMI_ERR_ACCESS;
    int64_t session;int w,h;
    r=gpu_vk_surface_open(owner,(int)a[1].u.i,(int)a[2].u.i,&session,&w,&h);
    if (r) return vk_surface_err(r);
    if (vk_surface_owner()!=owner) {gpu_vk_surface_close(owner,session);return RMI_ERR_NOENT;}
    int64_t fields[]={session,w,h,44,3}; /* VK_FORMAT_B8G8R8A8_UNORM, three slots */
    for (int i=0;i<5;++i) ret_int(ret+i,cap-i,fields[i]);
    return 5;
}
static int vr_acquire(void *ctx,const rmi_value_t *a,int n,rmi_value_t *ret,int cap) {
    (void)ctx;
    int r=vk_surface_args(a,n,1,ret,cap,2);if (r) return r;
    if (a[0].u.i<=0) return RMI_ERR_INVAL;
    int owner=vk_surface_owner();if (owner<=0) return RMI_ERR_ACCESS;
    int64_t image;int index;
    r=gpu_vk_surface_acquire(owner,a[0].u.i,&image,&index);if (r) return vk_surface_err(r);
    ret_int(ret,cap,image);ret_int(ret+1,cap-1,index);return 2;
}
static int vr_image(void *ctx,const rmi_value_t *a,int n,rmi_value_t *ret,int cap) {
    (void)ctx;
    int r=vk_surface_args(a,n,1,ret,cap,1);if (r) return r;
    if (a[0].u.i<=0) return RMI_ERR_INVAL;
    int owner=vk_surface_owner();if (owner<=0) return RMI_ERR_ACCESS;
    int64_t image;r=gpu_vk_image_create(owner,a[0].u.i,&image);
    return r?vk_surface_err(r):ret_int(ret,cap,image);
}
static int vr_begin(void *ctx,const rmi_value_t *a,int n,rmi_value_t *ret,int cap) {
    (void)ctx;
    int r=vk_surface_args(a,n,1,ret,cap,1);if (r) return r;
    if (a[0].u.i<=0) return RMI_ERR_INVAL;
    int owner=vk_surface_owner();if (owner<=0) return RMI_ERR_ACCESS;
    int64_t cmd;r=gpu_vk_cmd_begin(owner,a[0].u.i,&cmd);
    return r?vk_surface_err(r):ret_int(ret,cap,cmd);
}
static int vr_clear(void *ctx,const rmi_value_t *a,int n,rmi_value_t *ret,int cap) {
    (void)ctx;
    int r=vk_surface_args(a,n,4,ret,cap,1);if (r) return r;
    if (a[0].u.i<=0 || a[1].u.i<=0 || a[2].u.i<=0 || a[3].u.i<0 || a[3].u.i>UINT32_MAX) return RMI_ERR_INVAL;
    int owner=vk_surface_owner();if (owner<=0) return RMI_ERR_ACCESS;
    r=gpu_vk_cmd_clear(owner,a[0].u.i,a[1].u.i,a[2].u.i,(uint32_t)a[3].u.i);
    return r?vk_surface_err(r):ret_int(ret,cap,0);
}
static int vr_copy(void *ctx,const rmi_value_t *a,int n,rmi_value_t *ret,int cap) {
    (void)ctx;
    int r=vk_surface_args(a,n,4,ret,cap,1);if (r) return r;
    for (int i=0;i<4;++i) if (a[i].u.i<=0) return RMI_ERR_INVAL;
    int owner=vk_surface_owner();if (owner<=0) return RMI_ERR_ACCESS;
    r=gpu_vk_cmd_copy(owner,a[0].u.i,a[1].u.i,a[2].u.i,a[3].u.i);
    return r?vk_surface_err(r):ret_int(ret,cap,0);
}
static int vr_pipeline(void *ctx,const rmi_value_t *a,int n,rmi_value_t *ret,int cap) {
    (void)ctx;int r=vk_surface_args(a,n,2,ret,cap,1);if(r)return r;
    if(a[0].u.i<=0||a[1].u.i!=1)return RMI_ERR_INVAL;
    int owner=vk_surface_owner();if(owner<=0)return RMI_ERR_ACCESS;
    int64_t p;r=gpu_vk_pipeline_create(owner,a[0].u.i,1,&p);
    return r?vk_surface_err(r):ret_int(ret,cap,p);
}
static int vr_pipeline_ir(void *ctx,const rmi_value_t *a,int n,rmi_value_t *ret,int cap) {
    (void)ctx;
    if(!a||n!=2||a[0].type!=RMI_INT||a[0].u.i<=0||a[1].type!=RMI_BYTES)return RMI_ERR_INVAL;
    if(!ret||cap<1)return RMI_ERR_TOOBIG;
    int owner=vk_surface_owner();if(owner<=0)return RMI_ERR_ACCESS;
    int64_t p;int r=gpu_vk_pipeline_create_ir(owner,a[0].u.i,a[1].u.b.data,a[1].u.b.len,&p);
    return r?vk_surface_err(r):ret_int(ret,cap,p);
}
static int vr_upload(void *ctx,const rmi_value_t *a,int n,rmi_value_t *ret,int cap) {
    (void)ctx;if(!a||n!=3||a[0].type!=RMI_INT||a[1].type!=RMI_INT||
        a[2].type!=RMI_BYTES||a[0].u.i<=0||a[1].u.i<=0)return RMI_ERR_INVAL;
    if(!ret||cap<1)return RMI_ERR_TOOBIG;
    int owner=vk_surface_owner();if(owner<=0)return RMI_ERR_ACCESS;
    int r=gpu_vk_cmd_upload_vertices(owner,a[0].u.i,a[1].u.i,a[2].u.b.data,a[2].u.b.len);
    return r?vk_surface_err(r):ret_int(ret,cap,0);
}
static int vr_render_begin(void *ctx,const rmi_value_t *a,int n,rmi_value_t *ret,int cap) {
    (void)ctx;int r=vk_surface_args(a,n,4,ret,cap,1);if(r)return r;
    if(a[0].u.i<=0||a[1].u.i<=0||a[2].u.i<=0||a[3].u.i<0||a[3].u.i>UINT32_MAX)return RMI_ERR_INVAL;
    int owner=vk_surface_owner();if(owner<=0)return RMI_ERR_ACCESS;
    r=gpu_vk_cmd_render_begin(owner,a[0].u.i,a[1].u.i,a[2].u.i,(uint32_t)a[3].u.i);
    return r?vk_surface_err(r):ret_int(ret,cap,0);
}
static int vr_draw(void *ctx,const rmi_value_t *a,int n,rmi_value_t *ret,int cap) {
    (void)ctx;if(!a||n!=6||a[5].type!=RMI_BYTES)return RMI_ERR_INVAL;
    for(int i=0;i<5;++i)if(a[i].type!=RMI_INT)return RMI_ERR_INVAL;
    if(a[0].u.i<=0||a[1].u.i<=0||a[2].u.i<=0||a[3].u.i<0||a[3].u.i>UINT32_MAX||
        a[4].u.i<=0||a[4].u.i>UINT32_MAX)return RMI_ERR_INVAL;
    if(!ret||cap<1)return RMI_ERR_TOOBIG;
    int owner=vk_surface_owner();if(owner<=0)return RMI_ERR_ACCESS;
    int r=gpu_vk_cmd_draw(owner,a[0].u.i,a[1].u.i,a[2].u.i,(uint32_t)a[3].u.i,(uint32_t)a[4].u.i,a[5].u.b.data,a[5].u.b.len);
    return r?vk_surface_err(r):ret_int(ret,cap,0);
}
static int vr_pipeline_spirv(void *ctx,const rmi_value_t *a,int n,rmi_value_t *ret,int cap) {
    (void)ctx;
    if(!a || n!=5 || a[0].type!=RMI_INT || a[0].u.i<=0 || a[1].type!=RMI_BYTES || a[2].type!=RMI_BYTES ||
       a[3].type!=RMI_INT || a[4].type!=RMI_INT || a[3].u.i<0 || a[4].u.i<0 || a[3].u.i>64 || a[4].u.i>64) return RMI_ERR_INVAL;
    if(!ret || cap<1)return RMI_ERR_TOOBIG;
    int owner=vk_surface_owner();if(owner<=0)return RMI_ERR_ACCESS;
    int64_t pipeline;int r=gpu_vk_pipeline_create_spirv(owner,a[0].u.i,a[1].u.b.data,a[1].u.b.len,a[2].u.b.data,
        a[2].u.b.len,(uint32_t)a[3].u.i,(uint32_t)a[4].u.i,&pipeline);
    return r?vk_surface_err(r):ret_int(ret,cap,pipeline);
}
static int vr_pipeline_texture(void *ctx,const rmi_value_t *a,int n,rmi_value_t *ret,int cap) {
    (void)ctx;int r=vk_surface_args(a,n,3,ret,cap,1);if(r)return r;
    if(a[0].u.i<=0||a[1].u.i<=0||a[1].u.i>UINT32_MAX||a[2].u.i<=0||a[2].u.i>UINT32_MAX)return RMI_ERR_INVAL;
    int owner=vk_surface_owner();if(owner<=0)return RMI_ERR_ACCESS;
    int64_t p;r=gpu_vk_pipeline_create_texture(owner,a[0].u.i,(uint32_t)a[1].u.i,(uint32_t)a[2].u.i,&p);
    return r?vk_surface_err(r):ret_int(ret,cap,p);
}
static int vr_upload_texture(void *ctx,const rmi_value_t *a,int n,rmi_value_t *ret,int cap) {
    (void)ctx;if(!a||n!=3||a[2].type!=RMI_BYTES||a[0].type!=RMI_INT||a[1].type!=RMI_INT||a[0].u.i<=0||a[1].u.i<=0)return RMI_ERR_INVAL;
    if(!ret||cap<1)return RMI_ERR_TOOBIG;
    int owner=vk_surface_owner();if(owner<=0)return RMI_ERR_ACCESS;
    int r=gpu_vk_cmd_upload_texture(owner,a[0].u.i,a[1].u.i,a[2].u.b.data,a[2].u.b.len);
    return r?vk_surface_err(r):ret_int(ret,cap,0);
}
static int vr_upload_indices(void *ctx,const rmi_value_t *a,int n,rmi_value_t *ret,int cap) {
    (void)ctx;if(!a||n!=4||a[3].type!=RMI_BYTES)return RMI_ERR_INVAL;
    for(int i=0;i<3;++i)if(a[i].type!=RMI_INT)return RMI_ERR_INVAL;
    if(a[0].u.i<=0||a[1].u.i<=0||(a[2].u.i!=0&&a[2].u.i!=1))return RMI_ERR_INVAL;
    if(!ret||cap<1)return RMI_ERR_TOOBIG;
    int owner=vk_surface_owner();if(owner<=0)return RMI_ERR_ACCESS;
    int r=gpu_vk_cmd_upload_indices(owner,a[0].u.i,a[1].u.i,(uint32_t)a[2].u.i,a[3].u.b.data,a[3].u.b.len);
    return r?vk_surface_err(r):ret_int(ret,cap,0);
}
static int vr_draw_extended(const rmi_value_t *a,int n,rmi_value_t *ret,int cap,bool indexed) {
    if(!a||n!=(indexed?9:8)||a[n-1].type!=RMI_BYTES)return RMI_ERR_INVAL;
    for(int i=0;i<n-1;++i)if(a[i].type!=RMI_INT)return RMI_ERR_INVAL;
    for(int i=0;i<3;++i)if(a[i].u.i<=0)return RMI_ERR_INVAL;
    for(int i=3;i<n-1;++i){
        if(indexed&&i==5){if(a[i].u.i<INT32_MIN||a[i].u.i>INT32_MAX)return RMI_ERR_INVAL;}
        else if(a[i].u.i<0||a[i].u.i>UINT32_MAX)return RMI_ERR_INVAL;
    }
    if(!ret||cap<1)return RMI_ERR_TOOBIG;
    int owner=vk_surface_owner();if(owner<=0)return RMI_ERR_ACCESS;
    int r;
    if(indexed)r=gpu_vk_cmd_draw_indexed(owner,a[0].u.i,a[1].u.i,a[2].u.i,(uint32_t)a[3].u.i,(uint32_t)a[4].u.i,(int32_t)a[5].u.i,(uint32_t)a[6].u.i,(uint32_t)a[7].u.i,a[8].u.b.data,a[8].u.b.len);
    else r=gpu_vk_cmd_draw_instanced(owner,a[0].u.i,a[1].u.i,a[2].u.i,(uint32_t)a[3].u.i,(uint32_t)a[4].u.i,(uint32_t)a[5].u.i,(uint32_t)a[6].u.i,a[7].u.b.data,a[7].u.b.len);
    return r?vk_surface_err(r):ret_int(ret,cap,0);
}
static int vr_draw_instanced(void *ctx,const rmi_value_t *a,int n,rmi_value_t *ret,int cap) {
    (void)ctx;return vr_draw_extended(a,n,ret,cap,false);
}
static int vr_draw_indexed(void *ctx,const rmi_value_t *a,int n,rmi_value_t *ret,int cap) {
    (void)ctx;return vr_draw_extended(a,n,ret,cap,true);
}
#define VK_RMI_TWO(wrapper,fn) \
static int wrapper(void *ctx,const rmi_value_t *a,int n,rmi_value_t *ret,int cap) { \
    (void)ctx;int r=vk_surface_args(a,n,2,ret,cap,1);if (r) return r; \
    if (a[0].u.i<=0 || a[1].u.i<=0) return RMI_ERR_INVAL; \
    int owner=vk_surface_owner();if (owner<=0) return RMI_ERR_ACCESS; \
    r=fn(owner,a[0].u.i,a[1].u.i);return r?vk_surface_err(r):ret_int(ret,cap,0); \
}
VK_RMI_TWO(vr_render_end,gpu_vk_cmd_render_end)
VK_RMI_TWO(vr_end,gpu_vk_cmd_end)
VK_RMI_TWO(vr_submit,gpu_vk_queue_submit)
VK_RMI_TWO(vr_wait,gpu_vk_surface_wait)
#undef VK_RMI_TWO
static int vr_present(void *ctx,const rmi_value_t *a,int n,rmi_value_t *ret,int cap) {
    (void)ctx;
    int r=vk_surface_args(a,n,2,ret,cap,1);if (r) return r;
    if (a[0].u.i<=0 || a[1].u.i<=0) return RMI_ERR_INVAL;
    int owner=vk_surface_owner();if (owner<=0) return RMI_ERR_ACCESS;
    int64_t serial;r=gpu_vk_surface_present(owner,a[0].u.i,a[1].u.i,&serial);
    return r?vk_surface_err(r):ret_int(ret,cap,serial);
}
static int vr_close(void *ctx,const rmi_value_t *a,int n,rmi_value_t *ret,int cap) {
    (void)ctx;
    int r=vk_surface_args(a,n,1,ret,cap,1);if (r) return r;
    if (a[0].u.i<=0) return RMI_ERR_INVAL;
    int owner=vk_surface_owner();if (owner<=0) return RMI_ERR_ACCESS;
    r=gpu_vk_surface_close(owner,a[0].u.i);
    return r?vk_surface_err(r):ret_int(ret,cap,0);
}
/* Read-only physical-device queries in an existing owner session. The
 * caller supplies a zero scalar slot and a validated OUT-only pNext graph;
 * the only physical-device value is obtained under the session lock. */
static int vr_query_graph(void *ctx,const rmi_value_t *a,int n,rmi_value_t *ret,int cap) {
    (void)ctx;
    if (!a || n!=4 || a[0].type!=RMI_INT || a[0].u.i<=0 ||
        a[1].type!=RMI_STR || !a[1].u.s || a[2].type!=RMI_BYTES ||
        a[3].type!=RMI_BYTES || !a[2].u.b.data || a[2].u.b.len!=16)
        return RMI_ERR_INVAL;
    if (!ret || cap<1) return RMI_ERR_TOOBIG;
    int owner=vk_surface_owner();if (owner<=0) return RMI_ERR_ACCESS;
    uint16_t op;
    if (!strcmp(a[1].u.s,"vkGetPhysicalDeviceFeatures2")) op=GPU_CMD_VK_GET_PHYSICAL_DEVICE_FEATURES2;
    else if (!strcmp(a[1].u.s,"vkGetPhysicalDeviceProperties2")) op=GPU_CMD_VK_GET_PHYSICAL_DEVICE_PROPERTIES2;
    else return RMI_ERR_NOIMPL;
    const struct vg_command *cmd=vg_command_find(a[1].u.s);
    uint64_t args[VG_MAX_ARGS]={0};memcpy(args,a[2].u.b.data,16);
    struct vg_plan plan;
    if (!cmd || cmd->argc!=2 || cmd->has_ret || cmd->a[0].kind!=VG_SCALAR ||
        cmd->a[1].kind!=VG_OUT || args[0] ||
        !vg_validate(cmd,args,2,a[3].u.b.data,a[3].u.b.len,&plan))
        return RMI_ERR_INVAL;
    uint32_t len=a[3].u.b.len-8;
    const uint8_t *input=a[3].u.b.data+8;
    /* Query input contains only structure tags and server-validated pointer
     * offsets. Enforce zero for all other bytes (including optional counts
     * and padding) even if an RMI caller bypasses the native SDK. */
    uint8_t allowed[VG_DATA_MAX]={0};
    for (unsigned i=0;i<plan.nr;i++) {
        if (plan.r[i].len<4) return RMI_ERR_INVAL;
        memset(allowed+plan.r[i].off,1,4);
    }
    for (unsigned i=0;i<plan.nf;i++) memset(allowed+plan.f[i].where,1,8);
    for (uint32_t i=0;i<len;i++) if (!allowed[i] && input[i]) return RMI_ERR_INVAL;
    uint8_t *out=kmalloc(len);
    if (!out) return RMI_ERR_NOMEM;
    memset(out,0,len);
    struct gpu_vk_session_view view;
    int r=gpu_vk_session_enter(owner,a[0].u.i,&view);
    if (r) {kfree(out);return vk_surface_err(r);}
    args[0]=view.physical;
    if (!args[0]) {r=GPU_ERR_STATE;goto poison;}
    if ((r=gpu_cmd_begin(view.client))) goto poison;
    r=gpu_cmd_vk(view.client,op,2,args,a[3].u.b.data,(uint16_t)a[3].u.b.len,
                  (uint16_t)(len+GPU_RESULT_HDR));
    if (r) {gpu_cmd_abort(view.client);goto poison;}
    r=gpu_flush(view.client,3000);
    if (r) goto poison;
    uint16_t got=0;
    r=gpu_result(view.client,0,out,(uint16_t)len,&got);
    if (r) goto poison;
    if (got!=len) {r=GPU_ERR_DRM;goto poison;}
    /* The Mesa executor scrubs every graph pointer. Recheck at the kernel
     * boundary and refuse a malformed response rather than expose it. */
    for (unsigned i=0;i<plan.nf;i++)
        if (vg_get(out+plan.f[i].where,8)) {r=GPU_ERR_DRM;goto poison;}
    for (unsigned i=0;i<plan.nr;i++)
        if (memcmp(out+plan.r[i].off,input+plan.r[i].off,4)) {r=GPU_ERR_DRM;goto poison;}
    /* Bytes not owned by an output structure are never useful to the
     * caller. Keep the alignment gaps and initial reserved word zero. */
    memset(allowed,0,len);
    for (unsigned i=0;i<plan.nr;i++) memset(allowed+plan.r[i].off,1,plan.r[i].len);
    for (uint32_t i=0;i<len;i++) if (!allowed[i]) out[i]=0;
    gpu_vk_session_leave();
    r=rmi_value_set_bytes(ret,out,len);kfree(out);
    return r==RMI_OK?1:r;
poison:
    gpu_vk_session_poison();
    gpu_vk_session_leave();
    kfree(out);
    return vk_surface_err(r);
}
#include "rmi_gpu_vk_shader.inc"
#include "rmi_gpu_vk_query.inc"
#include "rmi_gpu_vk_pipeline_state.inc"
#define VK_SURFACE_RMI_SYMS \
    VK_PIPELINE_STATE_RMI_SYMS \
    VK_QUERY_RMI_SYMS \
    RMI_FUNC_DEF("vk_surface_shader_object",RMI_ACCESS_PUBLIC_RW,vr_shader_object,NULL,"(session:int,code:bytes|object:int)->int[]"), \
    RMI_FUNC_DEF("vk_surface_query_graph",RMI_ACCESS_PUBLIC_RW,vr_query_graph,NULL,"(session:int,name:str,args:bytes,payload:bytes)->bytes"), \
    RMI_FUNC_DEF("vk_surface_open",RMI_ACCESS_PUBLIC_RW,vr_open,NULL,"(version:int,dev:int,monitor:int,fullscreen:int)->(session:int,width:int,height:int,format:int,count:int)"), \
    RMI_FUNC_DEF("vk_surface_acquire",RMI_ACCESS_PUBLIC_RW,vr_acquire,NULL,"(session:int)->(image:int,index:int)"), \
    RMI_FUNC_DEF("vk_surface_image_create",RMI_ACCESS_PUBLIC_RW,vr_image,NULL,"(session:int)->image:int"), \
    RMI_FUNC_DEF("vk_surface_cmd_begin",RMI_ACCESS_PUBLIC_RW,vr_begin,NULL,"(session:int)->cmd:int"), \
    RMI_FUNC_DEF("vk_surface_cmd_clear_color_image",RMI_ACCESS_PUBLIC_RW,vr_clear,NULL,"(session:int,cmd:int,image:int,rgba:int)->int"), \
    RMI_FUNC_DEF("vk_surface_cmd_copy_image",RMI_ACCESS_PUBLIC_RW,vr_copy,NULL,"(session:int,cmd:int,src:int,dst:int)->int"), \
    RMI_FUNC_DEF("vk_surface_pipeline_create",RMI_ACCESS_PUBLIC_RW,vr_pipeline,NULL,"(session:int,program:int)->pipeline:int"), \
    RMI_FUNC_DEF("vk_surface_pipeline_create_ir",RMI_ACCESS_PUBLIC_RW,vr_pipeline_ir,NULL,"(session:int,expression:bytes)->pipeline:int"), \
    RMI_FUNC_DEF("vk_surface_cmd_upload_vertices",RMI_ACCESS_PUBLIC_RW,vr_upload,NULL,"(session:int,cmd:int,vertices:bytes)->int"), \
    RMI_FUNC_DEF("vk_surface_cmd_begin_render_pass",RMI_ACCESS_PUBLIC_RW,vr_render_begin,NULL,"(session:int,cmd:int,pipeline:int,clear_rgba:int)->int"), \
    RMI_FUNC_DEF("vk_surface_cmd_draw",RMI_ACCESS_PUBLIC_RW,vr_draw,NULL,"(session:int,cmd:int,pipeline:int,first:int,count:int,matrix:bytes)->int"), \
    RMI_FUNC_DEF("vk_surface_pipeline_create_spirv",RMI_ACCESS_PUBLIC_RW,vr_pipeline_spirv,NULL,"(session:int,vertex:bytes,fragment:bytes,width:int,height:int)->pipeline:int"), \
    RMI_FUNC_DEF("vk_surface_pipeline_create_texture",RMI_ACCESS_PUBLIC_RW,vr_pipeline_texture,NULL,"(session:int,width:int,height:int)->pipeline:int"), \
    RMI_FUNC_DEF("vk_surface_cmd_upload_texture",RMI_ACCESS_PUBLIC_RW,vr_upload_texture,NULL,"(session:int,cmd:int,rgba8:bytes)->int"), \
    RMI_FUNC_DEF("vk_surface_cmd_upload_indices",RMI_ACCESS_PUBLIC_RW,vr_upload_indices,NULL,"(session:int,cmd:int,index_type:int,indices:bytes)->int"), \
    RMI_FUNC_DEF("vk_surface_cmd_draw_instanced",RMI_ACCESS_PUBLIC_RW,vr_draw_instanced,NULL,"(session:int,cmd:int,pipeline:int,first:int,count:int,instances:int,first_instance:int,matrix:bytes)->int"), \
    RMI_FUNC_DEF("vk_surface_cmd_draw_indexed",RMI_ACCESS_PUBLIC_RW,vr_draw_indexed,NULL,"(session:int,cmd:int,pipeline:int,first:int,count:int,vertex_offset:int,instances:int,first_instance:int,matrix:bytes)->int"), \
    RMI_FUNC_DEF("vk_surface_cmd_end_render_pass",RMI_ACCESS_PUBLIC_RW,vr_render_end,NULL,"(session:int,cmd:int)->int"), \
    RMI_FUNC_DEF("vk_surface_cmd_end",RMI_ACCESS_PUBLIC_RW,vr_end,NULL,"(session:int,cmd:int)->int"), \
    RMI_FUNC_DEF("vk_surface_queue_submit",RMI_ACCESS_PUBLIC_RW,vr_submit,NULL,"(session:int,cmd:int)->int"), \
    RMI_FUNC_DEF("vk_surface_present",RMI_ACCESS_PUBLIC_RW,vr_present,NULL,"(session:int,image:int)->serial:int"), \
    RMI_FUNC_DEF("vk_surface_wait",RMI_ACCESS_PUBLIC_RW,vr_wait,NULL,"(session:int,serial:int)->int"), \
    RMI_FUNC_DEF("vk_surface_close",RMI_ACCESS_PUBLIC_RW,vr_close,NULL,"(session:int)->int"),
