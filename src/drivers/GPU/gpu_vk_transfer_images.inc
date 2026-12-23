/* SPDX-License-Identifier: MIT */
/* Vulkan layout validation is done at recording *and* submission. Multiple
 * command buffers may record against the same starting state; completion of
 * another command in between must not allow stale oldLayouts through. */
static struct cmd_image *cmd_image_get(const struct gpu_vk_session_view *v,struct transfer_command *c,
    int64_t token,struct gpu_vk_image_state *state,int *rc){
    for(unsigned i=0;i<c->images;i++)if(c->image[i].token==token){
        *rc=gpu_vk_resource_image_info_locked(v,token,state,false);if(!*rc&&state->acquisition!=c->image[i].acquisition)*rc=RMI_ERR_INVAL;return *rc?NULL:&c->image[i];}
    if(c->images>=REFS){*rc=RMI_ERR_TOOBIG;return NULL;}
    *rc=gpu_vk_resource_image_info_locked(v,token,state,true);if(*rc)return NULL;
    struct cmd_image *x=&c->image[c->images++];*x=(struct cmd_image){.token=token,.acquisition=state->acquisition,.before=state->layout,.after=state->layout};
    return x;
}
static bool allowed_layout(const struct gpu_vk_image_state *s,uint32_t layout){
    switch(layout){
    case VK_IMAGE_LAYOUT_UNDEFINED:case VK_IMAGE_LAYOUT_GENERAL:return true;
    case VK_IMAGE_LAYOUT_PRESENT_SRC_KHR:return s->acquisition!=0;
    case VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL:return !!(s->spec.usage&VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
    case VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL:return !!(s->spec.usage&VK_IMAGE_USAGE_TRANSFER_DST_BIT);
    case VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL:return !!(s->spec.usage&VK_IMAGE_USAGE_SAMPLED_BIT);
    case VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL:return !!(s->spec.usage&VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT);
    case VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL:return !!(s->spec.usage&VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT);
    default:return false;
    }
}
static int image_barrier(const struct gpu_vk_session_view *v,struct transfer_command *c,const uint64_t *a,bool *unsafe){
    struct gpu_vk_image_state state;int rc=gpu_vk_resource_image_info_locked(v,(int64_t)a[1],&state,false);if(rc)return rc;
    uint32_t old=a[2],next=a[3];
    /* Whole image transitions only: never assign the state of one subresource
     * to other levels or layers. Unsupported partial ranges are not emitted. */
    if(a[2]>UINT32_MAX||a[3]>UINT32_MAX||!a[4]||!a[5]||a[4]>0x1ffff||a[5]>0x1ffff||
       a[6]>0x1ffff||a[7]>0x1ffff||a[8]!=state.aspect||a[9]||a[11]||
       (a[10]!=state.spec.levels&&a[10]!=UINT32_MAX)||(a[12]!=state.spec.layers&&a[12]!=UINT32_MAX)||
       !allowed_layout(&state,old)||!allowed_layout(&state,next)||next==VK_IMAGE_LAYOUT_UNDEFINED)return RMI_ERR_INVAL;
    unsigned previous=c->images;
    struct cmd_image *x=cmd_image_get(v,c,(int64_t)a[1],&state,&rc);if(!x)return rc;
    if(old!=VK_IMAGE_LAYOUT_UNDEFINED&&old!=x->after)return RMI_ERR_INVAL;
    VkImageMemoryBarrier b={.sType=VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .srcAccessMask=old==VK_IMAGE_LAYOUT_UNDEFINED?0:VK_ACCESS_MEMORY_READ_BIT|VK_ACCESS_MEMORY_WRITE_BIT,
        .dstAccessMask=VK_ACCESS_MEMORY_READ_BIT|VK_ACCESS_MEMORY_WRITE_BIT,.oldLayout=old==VK_IMAGE_LAYOUT_PRESENT_SRC_KHR?VK_IMAGE_LAYOUT_GENERAL:old,.newLayout=next==VK_IMAGE_LAYOUT_PRESENT_SRC_KHR?VK_IMAGE_LAYOUT_GENERAL:next,
        .srcQueueFamilyIndex=UINT32_MAX,.dstQueueFamilyIndex=UINT32_MAX,
        .image=state.native,.subresourceRange={state.aspect,0,state.spec.levels,0,state.spec.layers}};
    struct mesa_dc *d=mesa_dc_new();if(!d)return RMI_ERR_NOMEM;
    /* A reused hardware scanout image was released to FOREIGN on the
     * preceding present. Import it with the paired GENERAL layout before
     * the application's first ordinary layout transition. */
    if(state.acquisition&&!v->software&&state.layout==VK_IMAGE_LAYOUT_PRESENT_SRC_KHR&&!x->ownership_acquired){
        VkImageMemoryBarrier acquire={.sType=VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
            .dstAccessMask=VK_ACCESS_MEMORY_READ_BIT|VK_ACCESS_MEMORY_WRITE_BIT,
            .oldLayout=VK_IMAGE_LAYOUT_GENERAL,.newLayout=VK_IMAGE_LAYOUT_GENERAL,
            .srcQueueFamilyIndex=~2u,.dstQueueFamilyIndex=v->family,
            .image=state.native,.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1}};
        uint32_t ao=mesa_dc_in(d,&acquire,sizeof(acquire));
        if(mesa_dc_call(d,"vkCmdPipelineBarrier",10,(uint64_t[]){c->native,VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,0,0,0,0,0,1,ao},1u<<9,0)<0){mesa_dc_free(d);return RMI_ERR_NOMEM;}
    }
    uint32_t bo=mesa_dc_in(d,&b,sizeof(b));
    if(mesa_dc_call(d,"vkCmdPipelineBarrier",10,(uint64_t[]){c->native,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,0,0,0,0,0,1,bo},1u<<9,0)<0){mesa_dc_free(d);return RMI_ERR_NOMEM;}
    rc=native_run(d,false,NULL,0,unsafe);
    if(!rc){if(state.acquisition)x->ownership_acquired=true;if(c->images>previous && old==VK_IMAGE_LAYOUT_UNDEFINED)x->discard=true;if(old==VK_IMAGE_LAYOUT_UNDEFINED)x->full_defined=false;x->after=next;}
    return rc;
}
static int record_regions(const struct gpu_vk_session_view *,struct transfer_command *,int64_t,int64_t,uint32_t,bool,const VkBufferImageCopy *,unsigned,bool *);
static int image_copy(const struct gpu_vk_session_view *v,struct transfer_command *c,const uint64_t *a,bool upload,bool *unsafe){
    if(a[3]>UINT32_MAX||a[11]>INT32_MAX||a[12]>INT32_MAX)return RMI_ERR_INVAL;
    for(unsigned i=5;i<=14;i++)if(a[i]>UINT32_MAX)return RMI_ERR_INVAL;
    VkBufferImageCopy reg={.bufferOffset=a[4],.bufferRowLength=a[5],.bufferImageHeight=a[6],
        .imageSubresource={a[7],a[8],a[9],a[10]},.imageOffset={a[11],a[12],0},.imageExtent={a[13],a[14],1}};
    return record_regions(v,c,a[1],a[2],a[3],upload,&reg,1,unsafe);
}
static int checked_layouts(const struct gpu_vk_session_view *v,struct transfer_command *c) {
    for(unsigned i=0;i<c->images;i++){struct gpu_vk_image_state s;int r=gpu_vk_resource_image_info_locked(v,c->image[i].token,&s,false);
        if(r)return r;
        if(s.acquisition!=c->image[i].acquisition)return RMI_ERR_INVAL;
        if(s.acquisition&&(!c->image[i].full_defined||c->image[i].after!=VK_IMAGE_LAYOUT_PRESENT_SRC_KHR))return RMI_ERR_INVAL;
        if(!c->image[i].discard && s.layout!=c->image[i].before)return RMI_ERR_INVAL;}
    return RMI_OK;
}
int gpu_vk_transfer_render_begin_locked(const struct gpu_vk_session_view *v,int64_t cmd,const int64_t *views,unsigned count,uint64_t *out){
    if(!v||!out||!views||!count||count>9)return GPU_ERR_PARAM;
    struct transfer_pool *p;struct transfer_command *c=find_cmd(v,cmd,&p);
    if(!c||c->phase!=T_RECORDING||c->rendering || c->views+count>REFS)return GPU_ERR_STATE;
    unsigned views_before=c->views,images_before=c->images;
    int64_t attached[9];
    for(unsigned i=0;i<count;i++){
        int64_t image=0;int r=gpu_vk_resource_view_ref_locked(v,views[i],&image);if(r)goto reject;
        c->view[c->views++]=views[i];
        for (unsigned j=0;j<i;j++) if (attached[j]==image) goto reject;
        attached[i]=image;
        struct gpu_vk_image_state s;struct cmd_image *x=cmd_image_get(v,c,image,&s,&r);if(!x)goto reject;
        if(x->after!=VK_IMAGE_LAYOUT_GENERAL && x->after!=(s.aspect==VK_IMAGE_ASPECT_COLOR_BIT?
            VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL:VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL))goto reject;
    }
    c->g.scope=false;c->rendering=true;*out=c->native;return GPU_OK;
reject:
    while(c->views>views_before)gpu_vk_resource_view_unref_locked(v,c->view[--c->views]);
    while(c->images>images_before)gpu_vk_resource_image_unref_locked(v,c->image[--c->images].token);
    return GPU_ERR_PARAM;
}
int gpu_vk_transfer_render_end_locked(const struct gpu_vk_session_view *v,int64_t cmd,uint64_t *out){
    if(!v||!out)return GPU_ERR_PARAM;struct transfer_pool *p;struct transfer_command *c=find_cmd(v,cmd,&p);
    if(!c||c->phase!=T_RECORDING||!c->rendering)return GPU_ERR_STATE;c->rendering=false;*out=c->native;return GPU_OK;
}
int gpu_vk_transfer_render_layout_locked(const struct gpu_vk_session_view *v,int64_t cmd,int64_t view,uint32_t *layout){
    if(!v||!layout)return GPU_ERR_PARAM;
    struct transfer_pool *p;struct transfer_command *c=find_cmd(v,cmd,&p);
    if(!c||c->phase!=T_RECORDING)return GPU_ERR_STATE;
    int64_t image=0;int r=gpu_vk_resource_view_ref_locked(v,view,&image);
    if(r)return GPU_ERR_PARAM;gpu_vk_resource_view_unref_locked(v,view);
    for(unsigned i=0;i<c->images;i++)if(c->image[i].token==image){*layout=c->image[i].after;return GPU_OK;}
    struct gpu_vk_image_state s;r=gpu_vk_resource_image_info_locked(v,image,&s,false);
    if(r)return GPU_ERR_PARAM;*layout=s.layout;return GPU_OK;
}
/* Readback must never expose uninitialized scanout pixels. A new acquisition
 * requires full-image initialization; partial updates are allowed only after
 * that same command initialized the entire image and preserved its contents. */
int gpu_vk_transfer_validate_wsi_render_locked(const struct gpu_vk_session_view *v,int64_t cmd,const struct rmi_vk_dynamic_render *w){
    struct transfer_pool *p;struct transfer_command *c=find_cmd(v,cmd,&p);
    if(!c||c->phase!=T_RECORDING||!w)return GPU_ERR_STATE;
    for(unsigned j=0;j<w->color_count;j++){
        if(!w->color[j].view)continue;
        int64_t image=0;if(gpu_vk_resource_view_ref_locked(v,(int64_t)w->color[j].view,&image))return GPU_ERR_PARAM;
        gpu_vk_resource_view_unref_locked(v,(int64_t)w->color[j].view);
        struct gpu_vk_image_state s;if(gpu_vk_resource_image_info_locked(v,image,&s,false))return GPU_ERR_PARAM;
        if(!s.acquisition)continue;
        bool defined=false;
        for(unsigned i=0;i<c->images;i++)if(c->image[i].token==image&&c->image[i].acquisition==s.acquisition)defined=c->image[i].full_defined;
        if(w->color[j].store_op!=VK_ATTACHMENT_STORE_OP_STORE)return GPU_ERR_PARAM;
        if(w->color[j].load_op==VK_ATTACHMENT_LOAD_OP_LOAD){if(!defined)return GPU_ERR_PARAM;}
        else if(w->color[j].load_op==VK_ATTACHMENT_LOAD_OP_CLEAR){if(!defined&&(w->x||w->y||w->width!=s.spec.w||w->height!=s.spec.h||w->layers!=1))return GPU_ERR_PARAM;}
        else return GPU_ERR_PARAM;
    }
    return GPU_OK;
}
/* Called only after the dynamic provider has validated each actual attachment.
 * Unsupported layouts still support clear/copy but do not enable drawing. */
void gpu_vk_transfer_draw_scope_locked(const struct gpu_vk_session_view *v,int64_t cmd,const struct rmi_vk_dynamic_render *w){
    struct transfer_pool *p;struct transfer_command *c=find_cmd(v,cmd,&p);if(!c||!c->rendering||!w)return;
    c->g.scope=false;c->g.attached=0;c->g.depth=0;c->g.colors=0;
    for(unsigned j=0;j<w->color_count;j++){
        if(!w->color[j].view)continue;
        int64_t image=0;
        if(!gpu_vk_resource_view_ref_locked(v,(int64_t)w->color[j].view,&image)){
            gpu_vk_resource_view_unref_locked(v,(int64_t)w->color[j].view);
            for(unsigned i=0;i<c->images;i++)if(c->image[i].token==image&&c->image[i].acquisition)c->image[i].full_defined=true;
        }
    }
    if((!w->color_count&&!w->depth_present)||w->color_count>4||w->layers!=1||w->stencil_present)return;
    for(unsigned j=0;j<w->color_count+w->depth_present;j++){
        int64_t view=j<w->color_count?(int64_t)w->color[j].view:(int64_t)w->depth.view;
        uint64_t native;uint32_t fmt,width,height,layers;int64_t image;
        if(!view||gpu_vk_resources_resolve_view_locked(v,view,&native,&fmt,&width,&height,&layers)||
           gpu_vk_resource_view_ref_locked(v,view,&image))return;
        gpu_vk_resource_view_unref_locked(v,view);c->g.image[c->g.attached++]=image;
        if(j<w->color_count)c->g.fmt[j]=fmt;else c->g.depth=fmt;
    }
    c->g.rx=w->x;c->g.ry=w->y;c->g.rw=w->width;c->g.rh=w->height;c->g.colors=w->color_count;c->g.scope=true;
}
