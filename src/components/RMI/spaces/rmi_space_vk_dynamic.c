// SPDX-License-Identifier: MIT
/* Typed dynamic rendering on the protected native device. An actual Mesa
 * command is issued only after checking owner/session, the active command,
 * every view, layer/extent, image layout and retained resource lifetime. */
#include "components/RMI/rmi_spaces.h"
#include "drivers/GPU/gpu_core.h"
#include "drivers/GPU/gpu_vk_session.h"
#include "drivers/GPU/mesa.h"
#include "drivers/GPU/mesa_vk_defs.h"
#include "drivers/GPU/mesa_vk_uapi.h"
#include "kernel/proc/process.h"
#include "../../../../userspace/rmi/libc/include/rmi/vk_dynamic_wire.h"
#include <stddef.h>
#include <string.h>

extern int gpu_vk_resources_resolve_view_locked(const struct gpu_vk_session_view*,int64_t,uint64_t*,uint32_t*,uint32_t*,uint32_t*,uint32_t*) __attribute__((weak));
extern int gpu_vk_transfer_render_layout_locked(const struct gpu_vk_session_view*,int64_t,int64_t,uint32_t*) __attribute__((weak));
extern int gpu_vk_transfer_render_begin_locked(const struct gpu_vk_session_view*,int64_t,const int64_t*,unsigned,uint64_t*) __attribute__((weak));
extern void gpu_vk_transfer_draw_scope_locked(const struct gpu_vk_session_view*,int64_t,const struct rmi_vk_dynamic_render*) __attribute__((weak));
extern int gpu_vk_transfer_validate_wsi_render_locked(const struct gpu_vk_session_view*,int64_t,const struct rmi_vk_dynamic_render*) __attribute__((weak));
extern int gpu_vk_transfer_render_end_locked(const struct gpu_vk_session_view*,int64_t,uint64_t*) __attribute__((weak));

/* The old generated kernel UAPI approximates VkClearValue as a 32-bit
 * scalar. Dynamic rendering requires the actual 16-byte union and LP64
 * member layout (72 bytes); use an explicit trusted ABI structure here.
 * Do not pass the inaccurate generated attachment through to Mesa. */
struct native_attachment {
    uint32_t sType,pad0;
    uint64_t pNext,view;
    uint32_t layout,resolveMode;
    uint64_t resolveView;
    uint32_t resolveLayout,loadOp,storeOp,clear[4];
};
_Static_assert(sizeof(struct native_attachment)==72,"VkRenderingAttachmentInfo LP64");
_Static_assert(offsetof(struct native_attachment,clear)==52,"VkClearValue offset");
_Static_assert(sizeof(struct VkRenderingInfo)==72,"VkRenderingInfo LP64");
_Static_assert(offsetof(struct VkRenderingInfo,pColorAttachments)==48,"VkRenderingInfo arrays");
static int result(int r){switch(r){case GPU_OK:return RMI_OK;case GPU_ERR_PARAM:return RMI_ERR_INVAL;
case GPU_ERR_NOMEM:return RMI_ERR_NOMEM;case GPU_ERR_BUSY:return RMI_ERR_BUSY;case GPU_ERR_STATE:return RMI_ERR_NOENT;
case GPU_ERR_UNSUPPORTED:return RMI_ERR_NOIMPL;case GPU_ERR_TIMEOUT:return RMI_ERR_TIMEOUT;default:return RMI_ERR_IO;}}
static bool depth_format(uint32_t f){return (f>=VK_FORMAT_D16_UNORM&&f<=VK_FORMAT_D32_SFLOAT)||(f>=VK_FORMAT_D16_UNORM_S8_UINT&&f<=VK_FORMAT_D32_SFLOAT_S8_UINT);}
static bool stencil_format(uint32_t f){return f==VK_FORMAT_S8_UINT||(f>=VK_FORMAT_D16_UNORM_S8_UINT&&f<=VK_FORMAT_D32_SFLOAT_S8_UINT);}
static int attachment(const struct gpu_vk_session_view *v,int64_t cmd,const struct rmi_vk_dynamic_render *w,
    const struct rmi_vk_dynamic_attachment *a,unsigned aspect,struct native_attachment *out){
    memset(out,0,sizeof(*out));out->sType=VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
    if(a->reserved||a->load_op>VK_ATTACHMENT_LOAD_OP_DONT_CARE||a->store_op>VK_ATTACHMENT_STORE_OP_DONT_CARE)return GPU_ERR_PARAM;
    if(!a->view){if(aspect!=VK_IMAGE_ASPECT_COLOR_BIT)return GPU_ERR_PARAM;out->loadOp=VK_ATTACHMENT_LOAD_OP_DONT_CARE;out->storeOp=VK_ATTACHMENT_STORE_OP_DONT_CARE;return GPU_OK;}
    if(a->view>INT64_MAX)return GPU_ERR_PARAM;
    if(a->layout!=VK_IMAGE_LAYOUT_GENERAL&&a->layout!=(aspect==VK_IMAGE_ASPECT_COLOR_BIT?VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL:VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL))return GPU_ERR_UNSUPPORTED;
    uint64_t native=0;uint32_t fmt=0,width=0,height=0,layers=0;
    int r=gpu_vk_resources_resolve_view_locked(v,(int64_t)a->view,&native,&fmt,&width,&height,&layers);if(r)return r;
    uint32_t tracked=0;r=gpu_vk_transfer_render_layout_locked(v,cmd,(int64_t)a->view,&tracked);if(r)return r;
    if(tracked!=a->layout)return GPU_ERR_PARAM;
    if(!native||!width||!height||!layers||w->x>width||w->width>width-w->x||w->y>height||w->height>height-w->y||w->layers>layers)return GPU_ERR_PARAM;
    if(aspect==VK_IMAGE_ASPECT_COLOR_BIT){if(depth_format(fmt)||stencil_format(fmt)||!fmt)return GPU_ERR_PARAM;}
    else if(aspect==VK_IMAGE_ASPECT_DEPTH_BIT){if(!depth_format(fmt))return GPU_ERR_PARAM;
        if(a->load_op==VK_ATTACHMENT_LOAD_OP_CLEAR&&a->clear[0]>0x3f800000u&&a->clear[0]!=0x80000000u)return GPU_ERR_PARAM;}
    else if(!stencil_format(fmt))return GPU_ERR_PARAM;
    out->view=native;out->layout=a->layout;out->loadOp=a->load_op;out->storeOp=a->store_op;memcpy(out->clear,a->clear,sizeof(out->clear));return GPU_OK;
}
static int begin_locked(const struct gpu_vk_session_view *v,int64_t cmd,const struct rmi_vk_dynamic_render *w){
    if(!v->dynamic_rendering||!gpu_vk_resources_resolve_view_locked||!gpu_vk_transfer_render_layout_locked||!gpu_vk_transfer_render_begin_locked)return GPU_ERR_UNSUPPORTED;
    if(w->version!=RMI_VK_DYNAMIC_VERSION||w->reserved||!w->width||!w->height||!w->layers||w->x>INT32_MAX||w->y>INT32_MAX||
       w->color_count>RMI_VK_DYNAMIC_COLORS||w->depth_present>1||w->stencil_present>1)return GPU_ERR_PARAM;
    struct native_attachment colors[RMI_VK_DYNAMIC_COLORS],depth,stencil;
    int64_t views[RMI_VK_DYNAMIC_COLORS+2];unsigned count=0;
    for(unsigned i=0;i<w->color_count;i++){
        int rc=attachment(v,cmd,w,&w->color[i],VK_IMAGE_ASPECT_COLOR_BIT,&colors[i]);if(rc)return rc;
        if(w->color[i].view){for(unsigned j=0;j<count;j++)if(views[j]==(int64_t)w->color[i].view)return GPU_ERR_PARAM;views[count++]=(int64_t)w->color[i].view;}
    }
    if(w->depth_present){int rc=attachment(v,cmd,w,&w->depth,VK_IMAGE_ASPECT_DEPTH_BIT,&depth);if(rc)return rc;
        for(unsigned j=0;j<count;j++)if(views[j]==(int64_t)w->depth.view)return GPU_ERR_PARAM;
        views[count++]=(int64_t)w->depth.view;}
    if(w->stencil_present){int rc=attachment(v,cmd,w,&w->stencil,VK_IMAGE_ASPECT_STENCIL_BIT,&stencil);if(rc)return rc;
        if(w->depth_present&&w->depth.view!=w->stencil.view)return GPU_ERR_UNSUPPORTED;
        if(!w->depth_present){for(unsigned j=0;j<count;j++)if(views[j]==(int64_t)w->stencil.view)return GPU_ERR_PARAM;views[count++]=(int64_t)w->stencil.view;}}
    if(!count)return GPU_ERR_UNSUPPORTED;
    if(gpu_vk_transfer_validate_wsi_render_locked){int r=gpu_vk_transfer_validate_wsi_render_locked(v,cmd,w);if(r)return r;}
    uint64_t native_cmd=0;int rc=gpu_vk_transfer_render_begin_locked(v,cmd,views,count,&native_cmd);if(rc)return rc;
    if(gpu_vk_transfer_draw_scope_locked)gpu_vk_transfer_draw_scope_locked(v,cmd,w);
    /* From here a failed marshal or ambiguous host response makes recording
     * state uncertain. Revoke the whole protected session instead of allowing
     * subsequent calls to use partially retained objects. */
    struct mesa_dc *d=mesa_dc_new();if(!d){gpu_vk_session_poison();return GPU_ERR_NOMEM;}
    struct VkRenderingInfo info={.sType=VK_STRUCTURE_TYPE_RENDERING_INFO,.renderArea={{(int32_t)w->x,(int32_t)w->y},{w->width,w->height}},
                                 .layerCount=w->layers,.colorAttachmentCount=w->color_count};
    uint32_t root=mesa_dc_in(d,&info,sizeof(info));
    if(w->color_count){uint32_t off=mesa_dc_in(d,colors,w->color_count*sizeof(colors[0]));mesa_dc_fix(d,root+offsetof(struct VkRenderingInfo,pColorAttachments),off);}
    if(w->depth_present){uint32_t off=mesa_dc_in(d,&depth,sizeof(depth));mesa_dc_fix(d,root+offsetof(struct VkRenderingInfo,pDepthAttachment),off);}
    if(w->stencil_present){uint32_t off=mesa_dc_in(d,&stencil,sizeof(stencil));mesa_dc_fix(d,root+offsetof(struct VkRenderingInfo,pStencilAttachment),off);}
    if(mesa_dc_call(d,"vkCmdBeginRendering",2,(uint64_t[]){native_cmd,root},2,0)<0){mesa_dc_free(d);gpu_vk_session_poison();return GPU_ERR_NOMEM;}
    uint64_t ignored=0;rc=mesa_dc_run(d,&ignored,1,NULL,0,5000);mesa_dc_free(d);if(rc)gpu_vk_session_poison();return rc;
}
static int end_locked(const struct gpu_vk_session_view *v,int64_t token){
    if(!v->dynamic_rendering||!gpu_vk_transfer_render_end_locked)return GPU_ERR_UNSUPPORTED;
    uint64_t native=0;int r=gpu_vk_transfer_render_end_locked(v,token,&native);if(r)return r;
    struct mesa_dc *d=mesa_dc_new();if(!d){gpu_vk_session_poison();return GPU_ERR_NOMEM;}
    if(mesa_dc_call(d,"vkCmdEndRendering",1,&native,0,0)<0){mesa_dc_free(d);gpu_vk_session_poison();return GPU_ERR_NOMEM;}
    uint64_t ignored=0;r=mesa_dc_run(d,&ignored,1,NULL,0,5000);mesa_dc_free(d);if(r)gpu_vk_session_poison();return r;
}
static int begin(void *ctx,const rmi_value_t *a,int n,rmi_value_t *out,int cap){
    (void)ctx;struct process *p=rmi_caller();if(!p||p->exiting||p->done)return RMI_ERR_ACCESS;
    if(!a||n!=3||cap<1||a[0].type!=RMI_INT||a[0].u.i<=0||a[1].type!=RMI_INT||a[1].u.i<=0||a[2].type!=RMI_BYTES||
       !a[2].u.b.data||a[2].u.b.len!=sizeof(struct rmi_vk_dynamic_render))return RMI_ERR_INVAL;
    struct rmi_vk_dynamic_render w;memcpy(&w,a[2].u.b.data,sizeof(w));struct gpu_vk_session_view v;
    int r=gpu_vk_session_enter(p->pid,a[0].u.i,&v);if(r)return result(r);
    r=begin_locked(&v,a[1].u.i,&w);gpu_vk_session_leave();if(r)return result(r);
    rmi_value_clear(out);out->type=RMI_INT;out->u.i=0;return 1;
}
static int end(void *ctx,const rmi_value_t *a,int n,rmi_value_t *out,int cap){
    (void)ctx;struct process *p=rmi_caller();if(!p||p->exiting||p->done)return RMI_ERR_ACCESS;
    if(!a||n!=2||cap<1||a[0].type!=RMI_INT||a[0].u.i<=0||a[1].type!=RMI_INT||a[1].u.i<=0)return RMI_ERR_INVAL;
    struct gpu_vk_session_view v;int r=gpu_vk_session_enter(p->pid,a[0].u.i,&v);if(r)return result(r);
    r=end_locked(&v,a[1].u.i);gpu_vk_session_leave();if(r)return result(r);
    rmi_value_clear(out);out->type=RMI_INT;out->u.i=0;return 1;
}
static const struct rmi_sym_def symbols[]={
    RMI_FUNC_DEF("begin",RMI_ACCESS_PUBLIC_RW,begin,NULL,"(session:int, cmd:int, rendering:bytes) -> int"),
    RMI_FUNC_DEF("end",RMI_ACCESS_PUBLIC_RW,end,NULL,"(session:int, cmd:int) -> int"),
    RMI_SYM_LAST,
};
RMI_SPACE_REGISTER(gpu_vk_dynamic,"Checked native Vulkan dynamic attachments",RMI_ACCESS_PUBLIC_READ,symbols);
