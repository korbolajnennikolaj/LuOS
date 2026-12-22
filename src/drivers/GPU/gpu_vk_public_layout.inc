/* SPDX-License-Identifier: MIT */
#include "drivers/GPU/gpu_vk_public_layout.h"
#define VKS_PUBLIC_LAYOUT_MAX 8u
#define VKS_LAYOUT_TAG 0x5000000000000000ULL
#define VKS_PASS_TAG 0x5200000000000000ULL
#define VKS_SERIAL_MASK 0x00ffffffffffffffULL
struct vks_public_layout {
    int64_t session,token,descriptor_layout;
    uint64_t native;
};
static struct vks_public_layout vks_public_layouts[VKS_PUBLIC_LAYOUT_MAX];
static bool vks_pipeline_state_valid(const rmi_vk_pipeline_state_t *state);
static int vks_variant_build_locked(const uint32_t *vertex,uint32_t vertex_bytes,const uint32_t *fragment,
    uint32_t fragment_bytes,uint64_t native_vs,uint64_t native_fs,uint32_t texw,uint32_t texh,
    const rmi_vk_pipeline_state_t *state,uint64_t native_descriptor_layout,int64_t descriptor_layout,uint32_t uniform_mask,int64_t *pipeline);

static struct vks_public_layout *vks_public_layout_find(int64_t token) {
    if(token<=0)return NULL;
    for(unsigned i=0;i<VKS_PUBLIC_LAYOUT_MAX;i++)
        if(vks_public_layouts[i].token==token && vks_public_layouts[i].session==vk_session.token)
            return &vks_public_layouts[i];
    return NULL;
}
static bool vks_public_layout_matches_locked(int64_t token,int64_t descriptor_layout) {
    struct vks_public_layout *p=vks_public_layout_find(token);
    return p && p->descriptor_layout==descriptor_layout;
}
/* Drop public layouts before their descriptor layout references and device
 * are destroyed. Revoked or ambiguous hosts are never contacted. */
static bool vks_public_layout_drop_locked(const struct gpu_vk_session_view *v,bool host) {
    for(unsigned i=0;i<VKS_PUBLIC_LAYOUT_MAX;i++){
        struct vks_public_layout *p=&vks_public_layouts[i];
        if(!p->token || p->session!=v->session)continue;
        if(host && p->native && vks_dc_simple("vkDestroyPipelineLayout",3,(uint64_t[]){v->device,p->native,0},false))host=false;
        if(p->descriptor_layout)gpu_vk_descriptor_layout_unref_locked(v,p->descriptor_layout);
        memset(p,0,sizeof(*p));
    }
    return host;
}
int gpu_vk_public_layout_create(int owner,int64_t token,int64_t descriptor_layout,int64_t *out) {
    if(!out||descriptor_layout<0)return GPU_ERR_PARAM;
    int rc=vks_enter(owner,token);if(rc)return rc;
    struct gpu_vk_session_view view=vks_locked_view();
    if(vk_session.phase!=VKS_FREE){rc=GPU_ERR_STATE;goto done;}
    struct vks_public_layout *p=NULL;
    for(unsigned i=0;i<VKS_PUBLIC_LAYOUT_MAX;i++)if(!vks_public_layouts[i].token){p=&vks_public_layouts[i];break;}
    if(!p){rc=GPU_ERR_BUSY;goto done;}
    int64_t serial=vk_token();if(serial<=0||(uint64_t)serial>VKS_SERIAL_MASK){rc=GPU_ERR_OVERFLOW;goto done;}
    uint64_t native_set=0,layout=0;
    uint32_t bindings=0,vert=0,frag=0;
    if(descriptor_layout&&gpu_vk_descriptor_layout_ref_locked(&view,descriptor_layout,&native_set,&bindings,&vert,&frag)){
        rc=GPU_ERR_PARAM;goto done;
    }
    VkPushConstantRange range={VK_SHADER_STAGE_VERTEX_BIT,0,64};
    VkPipelineLayoutCreateInfo ci={.sType=VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,.setLayoutCount=descriptor_layout?1:0,
        .pushConstantRangeCount=1};
    struct mesa_dc *d=mesa_dc_new();
    if(!d){rc=GPU_ERR_NOMEM;goto unref;}
    uint32_t ri=mesa_dc_in(d,&range,sizeof(range)),info=mesa_dc_in(d,&ci,sizeof(ci)),result=mesa_dc_out(d,8);
    mesa_dc_fix(d,info+offsetof(VkPipelineLayoutCreateInfo,pPushConstantRanges),ri);
    if(descriptor_layout){
        uint32_t set=mesa_dc_in(d,&native_set,8);
        mesa_dc_fix(d,info+offsetof(VkPipelineLayoutCreateInfo,pSetLayouts),set);
    }
    if(mesa_dc_call(d,"vkCreatePipelineLayout",4,(uint64_t[]){view.device,info,0,result},10,0)<0){
        mesa_dc_free(d);rc=GPU_ERR_NOMEM;goto unref;
    }
    uint64_t status=UINT64_MAX;
    rc=mesa_dc_run(d,&status,1,&layout,8,VKS_FD_TIMEOUT);mesa_dc_free(d);
    if(rc || (!(int32_t)status&&!layout)){
        gpu_vk_session_poison();if(!rc)rc=GPU_ERR_DRM;goto unref;
    }
    if((int32_t)status){rc=GPU_ERR_DRM;goto unref;}
    *p=(struct vks_public_layout){.session=token,.token=(int64_t)(VKS_LAYOUT_TAG|(uint64_t)serial),.descriptor_layout=descriptor_layout,.native=layout};
    *out=p->token;goto done;
unref:
    if(descriptor_layout)gpu_vk_descriptor_layout_unref_locked(&view,descriptor_layout);
done:
    gpu_vk_session_leave();return rc;
}
int gpu_vk_public_layout_destroy(int owner,int64_t token,int64_t layout) {
    int rc=vks_enter(owner,token);if(rc)return rc;
    if(!layout){gpu_vk_session_leave();return GPU_OK;}
    struct vks_public_layout *p=vks_public_layout_find(layout);
    if(!p||vk_session.phase!=VKS_FREE)rc=GPU_ERR_STATE;
    else if((rc=vks_dc_simple("vkDestroyPipelineLayout",3,(uint64_t[]){vk_session.r.dev,p->native,0},false)))
        gpu_vk_session_poison();
    else {
        struct gpu_vk_session_view v=vks_locked_view();
        if(p->descriptor_layout)gpu_vk_descriptor_layout_unref_locked(&v,p->descriptor_layout);
        memset(p,0,sizeof(*p));
    }
    gpu_vk_session_leave();return rc;
}
int gpu_vk_public_renderpass(int owner,int64_t token,int64_t *pass,uint32_t *w,uint32_t *h) {
    if(!pass||!w||!h||token<=0||(uint64_t)token>VKS_SERIAL_MASK)return GPU_ERR_PARAM;
    int rc=vks_enter(owner,token);if(rc)return rc;
    *pass=(int64_t)(VKS_PASS_TAG|(uint64_t)token);*w=vk_session.pt.fb_w;*h=vk_session.pt.fb_h;
    gpu_vk_session_leave();return GPU_OK;
}
/* Standard creation consumes a real public layout's descriptor definition.
 * A compatible native layout is created independently by the managed
 * variant builder, retaining its own descriptor-layout reference, so
 * destroying the public layout does not invalidate this pipeline. */
int gpu_vk_public_pipeline_create(int owner,int64_t token,int64_t pass,int64_t layout,
    int64_t vs,int64_t fs,const void *state,uint32_t len,int64_t *pipeline) {
    if(!pipeline||!state||len!=RMI_VK_PIPELINE_STATE_BYTES||token<=0||(uint64_t)token>VKS_SERIAL_MASK||
        pass!=(int64_t)(VKS_PASS_TAG|(uint64_t)token))return GPU_ERR_PARAM;
    rmi_vk_pipeline_state_t safe;memcpy(&safe,state,sizeof(safe));
    if(!vks_pipeline_state_valid(&safe))return GPU_ERR_PARAM;
    int rc=vks_enter(owner,token);if(rc)return rc;
    struct vks_public_layout *p=vks_public_layout_find(layout);
    uint64_t v=0,f=0,native_set=0;
    uint32_t vs_mask=0,fs_mask=0,bindings=0,visible_v=0,visible_f=0;
    struct gpu_vk_session_view view=vks_locked_view();
    if(vk_session.phase!=VKS_FREE || !p || !vks_module_get_interface_locked(vs,0,false,&v,&vs_mask) ||
        !vks_module_get_interface_locked(fs,4,false,&f,&fs_mask))rc=GPU_ERR_STATE;
    else if(!p->descriptor_layout){
        if(vs_mask||fs_mask)rc=GPU_ERR_PARAM;
        else rc=vks_variant_build_locked(NULL,0,NULL,0,v,f,0,0,&safe,0,0,0,pipeline);
    }else{
        int64_t desc=p->descriptor_layout; /* snapshot: helper may retire session */
        if(gpu_vk_descriptor_layout_ref_locked(&view,desc,&native_set,&bindings,&visible_v,&visible_f))rc=GPU_ERR_PARAM;
        else {
            if((vs_mask&~visible_v)||(fs_mask&~visible_f)||((vs_mask|fs_mask)&~bindings))rc=GPU_ERR_PARAM;
            else rc=vks_variant_build_locked(NULL,0,NULL,0,v,f,0,0,&safe,native_set,desc,vs_mask|fs_mask,pipeline);
            if(rc&&vk_session.token==token)gpu_vk_descriptor_layout_unref_locked(&view,desc);
        }
    }
    gpu_vk_session_leave();return rc;
}
