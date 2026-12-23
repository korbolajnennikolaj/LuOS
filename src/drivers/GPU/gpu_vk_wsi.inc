/* SPDX-License-Identifier: MIT
 * Native compatibility WSI. Included by the existing managed Vulkan session;
 * the pinned host, ownership checks, real queue completion and presentation
 * remain in the same guard. Not a general Vulkan ICD. */
extern int gpu_vk_transfer_wsi_signal_locked(const struct gpu_vk_session_view *,uint64_t,uint64_t) __attribute__((weak));
extern int gpu_vk_transfer_wsi_wait_locked(const struct gpu_vk_session_view *,const uint64_t *,unsigned) __attribute__((weak));

static uint32_t vks_wsi_usage(void){
    return VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT|((vk_session.pt.software||vk_session.images.copy)?VK_IMAGE_USAGE_TRANSFER_DST_BIT:0);
}
/* Software readback copies as soon as GPU completion is known; only the
 * hardware KMS lease synchronizes presentation to a display page flip. */
static uint32_t vks_wsi_mode(void){return vk_session.pt.software?0u:2u;} /* IMMEDIATE / FIFO */
int gpu_vk_wsi_info(int owner,int64_t session,struct gpu_vk_wsi_info *out){
    if(!out)return GPU_ERR_PARAM;
    int rc=vks_enter(owner,session);if(rc)return rc;
    *out=(struct gpu_vk_wsi_info){vk_session.pt.fb_w,vk_session.pt.fb_h,VK_FORMAT_B8G8R8A8_UNORM,
        (uint32_t)vk_session.images.n,vks_wsi_usage(),vk_session.family,vks_wsi_mode()};
    gpu_vk_session_leave();return GPU_OK;
}
int gpu_vk_session_enabled_features(int owner,int64_t session,uint32_t out[3]){
    if(!out)return GPU_ERR_PARAM;
    struct gpu_vk_session_view v;int rc=gpu_vk_session_enter(owner,session,&v);if(rc)return rc;
    out[0]=v.api_version;out[1]=v.robust_buffer_access;out[2]=v.dynamic_rendering;
    gpu_vk_session_leave();return GPU_OK;
}
int gpu_vk_wsi_create(int owner,int64_t session,uint32_t width,uint32_t height,uint32_t format,uint32_t count,uint32_t usage,uint32_t mode,int64_t *swap){
    if(!swap||!width||!height||!count||!usage)return GPU_ERR_PARAM;
    int rc=vks_enter(owner,session);if(rc)return rc;
    if(vk_session.wsi_swapchain||vk_session.phase!=VKS_FREE)rc=GPU_ERR_BUSY;
    else if(width!=vk_session.pt.fb_w||height!=vk_session.pt.fb_h||format!=VK_FORMAT_B8G8R8A8_UNORM||
       count>(uint32_t)vk_session.images.n||(usage&~vks_wsi_usage())||mode!=vks_wsi_mode())rc=GPU_ERR_UNSUPPORTED;
    else {
        int64_t token=vk_token();int64_t slots[VKZ_BUFS]={0};
        if(!token)rc=GPU_ERR_OVERFLOW;
        for(int i=0;!rc&&i<vk_session.images.n;i++)if(!(slots[i]=vk_token()))rc=GPU_ERR_OVERFLOW;
        if(!rc){vk_session.wsi_swapchain=token;memcpy(vk_session.wsi_images,slots,sizeof(slots));*swap=token;}
    }
    gpu_vk_session_leave();return rc;
}
int gpu_vk_wsi_destroy(int owner,int64_t session,int64_t swap){
    int rc=vks_enter(owner,session);if(rc)return rc;
    if(swap<=0||swap!=vk_session.wsi_swapchain)rc=GPU_ERR_STATE;
    else if(vk_session.phase!=VKS_FREE)rc=GPU_ERR_BUSY;
    else {
        for(int i=0;i<vk_session.images.n;i++)if(vk_session.wsi_views[i]||vk_session.wsi_image_refs[i]||vk_session.wsi_view_refs[i])rc=GPU_ERR_BUSY;
        if(!rc){vk_session.wsi_swapchain=0;memset(vk_session.wsi_images,0,sizeof(vk_session.wsi_images));}
    }
    gpu_vk_session_leave();return rc;
}
int gpu_vk_wsi_images(int owner,int64_t session,int64_t swap,int64_t tokens[3]){
    if(!tokens)return GPU_ERR_PARAM;
    int rc=vks_enter(owner,session);if(rc)return rc;
    if(swap<=0||swap!=vk_session.wsi_swapchain||vk_session.images.n!=3)rc=GPU_ERR_STATE;
    else memcpy(tokens,vk_session.wsi_images,3*sizeof(*tokens));
    gpu_vk_session_leave();return rc;
}
static int vks_wsi_slot(int64_t token,const int64_t slots[VKZ_BUFS]){
    if(token<=0||!vk_session.wsi_swapchain)return -1;
    for(int i=0;i<vk_session.images.n;i++)if(token==slots[i])return i;
    return -1;
}
static bool vks_wsi_guard(const struct gpu_vk_session_view *v){
    return v&&v->owner==vk_session.owner&&v->session==vk_session.token&&v->device==vk_session.r.dev&&vk_session_live();
}
int gpu_vk_wsi_resolve_image_locked(const struct gpu_vk_session_view *v,int64_t token,bool acquired,uint64_t *image){
    if(!image||!vks_wsi_guard(v))return GPU_ERR_STATE;
    int i=vks_wsi_slot(token,vk_session.wsi_images);
    if(i<0||(acquired&&(!vk_session.image_token||i!=vk_session.current)))return GPU_ERR_STATE;
    *image=vk_session.images.image[i];return *image?GPU_OK:GPU_ERR_STATE;
}
int gpu_vk_wsi_resolve_view_locked(const struct gpu_vk_session_view *v,int64_t token,bool acquired,uint64_t *view){
    if(!view||!vks_wsi_guard(v))return GPU_ERR_STATE;
    int i=vks_wsi_slot(token,vk_session.wsi_views);
    if(i<0||(acquired&&(!vk_session.image_token||i!=vk_session.current)))return GPU_ERR_STATE;
    *view=vk_session.images.view[i];return *view?GPU_OK:GPU_ERR_STATE;
}
/* The session already owns immutable identity-color views on these images.
 * A checked logical view token refers to precisely that real VkImageView. */
int gpu_vk_wsi_view_create(int owner,int64_t session,int64_t image,uint32_t format,int64_t *view){
    if(!view||format!=VK_FORMAT_B8G8R8A8_UNORM)return GPU_ERR_PARAM;
    int rc=vks_enter(owner,session);if(rc)return rc;
    int i=vks_wsi_slot(image,vk_session.wsi_images);
    if(i<0)rc=GPU_ERR_STATE;
    else if(vk_session.wsi_views[i])rc=GPU_ERR_BUSY;
    else if(!vk_session.images.view[i])rc=GPU_ERR_STATE;
    else {int64_t token=vk_token();if(!token)rc=GPU_ERR_OVERFLOW;else vk_session.wsi_views[i]=*view=token;}
    gpu_vk_session_leave();return rc;
}
int gpu_vk_wsi_view_destroy(int owner,int64_t session,int64_t view){
    int rc=vks_enter(owner,session);if(rc)return rc;
    int i=vks_wsi_slot(view,vk_session.wsi_views);
    if(i<0)rc=GPU_ERR_STATE;
    else if(vk_session.wsi_view_refs[i]||(vk_session.phase!=VKS_FREE&&vk_session.current==i))rc=GPU_ERR_BUSY;
    else vk_session.wsi_views[i]=0;
    gpu_vk_session_leave();return rc;
}
int gpu_vk_wsi_acquire(int owner,int64_t session,int64_t swap,uint64_t semaphore,uint64_t fence,int *index){
    if(!index)return GPU_ERR_PARAM;
    struct gpu_vk_session_view v;int rc=gpu_vk_session_enter(owner,session,&v);if(rc)return rc;
    if(swap<=0||swap!=vk_session.wsi_swapchain)rc=GPU_ERR_STATE;
    else if(vk_session.phase!=VKS_FREE)rc=GPU_ERR_BUSY;
    else if((semaphore||fence)&&!gpu_vk_transfer_wsi_signal_locked)rc=GPU_ERR_UNSUPPORTED;
    else {
        int64_t acquired=0;rc=vks_acquire_locked(&acquired,index);
        if(!rc&&(semaphore||fence)) {rc=gpu_vk_transfer_wsi_signal_locked(&v,semaphore,fence);if(rc)vk_session_fail(rc);}
    }
    gpu_vk_session_leave();return rc;
}
int gpu_vk_wsi_present(int owner,int64_t session,int64_t swap,int index,const uint64_t *wait,unsigned count,int64_t *serial){
    if(!serial||count>16||(count&&!wait))return GPU_ERR_PARAM;
    struct gpu_vk_session_view v;int rc=gpu_vk_session_enter(owner,session,&v);if(rc)return rc;
    if(swap<=0||swap!=vk_session.wsi_swapchain||index<0||index>=vk_session.images.n||index!=vk_session.current||vk_session.phase!=VKS_GPU_READY)rc=GPU_ERR_STATE;
    else if(count&&!gpu_vk_transfer_wsi_wait_locked)rc=GPU_ERR_UNSUPPORTED;
    else {
        if(count)rc=gpu_vk_transfer_wsi_wait_locked(&v,wait,count);
        if(!rc)rc=vks_present_locked(vk_session.image_token,serial);
    }
    gpu_vk_session_leave();return rc;
}

/* Standard transfer commands may access only the currently acquired
 * scanout image. Persistent logical tokens alone do not confer access:
 * the short-lived acquisition id is checked again at queue submission. */
static int vks_wsi_acquired_slot(const struct gpu_vk_session_view *v,int64_t token,bool view){
    if(!vks_wsi_guard(v)||vk_session.phase!=VKS_ACQUIRED||!vk_session.image_token)return -1;
    int i=vks_wsi_slot(token,view?vk_session.wsi_views:vk_session.wsi_images);
    return i==vk_session.current?i:-1;
}
int gpu_vk_wsi_image_state_locked(const struct gpu_vk_session_view *v,int64_t token,struct gpu_vk_image_state *s,bool pin){
    int i=vks_wsi_acquired_slot(v,token,false);
    if(i<0||!s||!vk_session.images.image[i]||(pin&&vk_session.wsi_image_refs[i]==UINT32_MAX))return GPU_ERR_STATE;
    *s=(struct gpu_vk_image_state){.spec={.format=VK_FORMAT_B8G8R8A8_UNORM,.w=vk_session.pt.fb_w,.h=vk_session.pt.fb_h,.levels=1,.layers=1,.usage=vks_wsi_usage()},
        .native=vk_session.images.image[i],.layout=vk_session.foreign[i]?VK_IMAGE_LAYOUT_PRESENT_SRC_KHR:VK_IMAGE_LAYOUT_UNDEFINED,
        .aspect=VK_IMAGE_ASPECT_COLOR_BIT,.bytes=4,.acquisition=vk_session.image_token};
    if(pin)vk_session.wsi_image_refs[i]++;
    return GPU_OK;
}
int gpu_vk_wsi_view_state_locked(const struct gpu_vk_session_view *v,int64_t token,uint64_t *native,uint32_t *format,uint32_t *width,uint32_t *height,uint32_t *layers){
    int i=vks_wsi_acquired_slot(v,token,true);
    if(i<0||!native||!format||!width||!height||!layers||!vk_session.images.view[i])return GPU_ERR_STATE;
    *native=vk_session.images.view[i];*format=VK_FORMAT_B8G8R8A8_UNORM;*width=vk_session.pt.fb_w;*height=vk_session.pt.fb_h;*layers=1;return GPU_OK;
}
int gpu_vk_wsi_view_ref_locked(const struct gpu_vk_session_view *v,int64_t token,int64_t *image){
    int i=vks_wsi_acquired_slot(v,token,true);
    if(i<0||!image||!vk_session.images.view[i]||vk_session.wsi_view_refs[i]==UINT32_MAX)return GPU_ERR_STATE;
    *image=vk_session.wsi_images[i];vk_session.wsi_view_refs[i]++;return GPU_OK;
}
void gpu_vk_wsi_ref_drop_locked(const struct gpu_vk_session_view *v,int64_t token,bool view){
    if(!v||v->owner!=vk_session.owner||v->session!=vk_session.token||v->device!=vk_session.r.dev)return;
    int i=vks_wsi_slot(token,view?vk_session.wsi_views:vk_session.wsi_images);
    uint32_t *refs=view?vk_session.wsi_view_refs:vk_session.wsi_image_refs;
    if(i>=0&&refs[i])refs[i]--;
}
/* Called after the application's native fence signalled. The software WSI
 * image is physically GENERAL, not a driver-owned VkSwapchainKHR image.
 * Use the independent session command buffer for software readback or
 * hardware FOREIGN ownership release; publish readiness only when its
 * actual queue fence completes. */
int gpu_vk_wsi_finalize_standard_locked(const struct gpu_vk_session_view *v,int64_t token,int64_t acquisition){
    int i=vks_wsi_acquired_slot(v,token,false);
    if(i<0||!acquisition||acquisition!=vk_session.image_token)return GPU_ERR_STATE;
    int rc=vks_dc_simple("vkResetCommandBuffer",2,(uint64_t[]){vk_session.r.cmdbuf,0},true);if(rc)return rc;
    struct VkCommandBufferBeginInfo begin={.sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,.flags=VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
    struct mesa_dc *d=mesa_dc_new();if(!d)return GPU_ERR_NOMEM;
    uint32_t o=mesa_dc_in(d,&begin,sizeof(begin));
    if(mesa_dc_call(d,"vkBeginCommandBuffer",2,(uint64_t[]){vk_session.r.cmdbuf,o},2,0)<0){mesa_dc_free(d);return GPU_ERR_NOMEM;}
    if((rc=vks_dc_done(d,true,NULL,0)))return rc;
    if(vk_session.pt.software){
        rc=vks_record_barrier(vk_session.images.image[i],VK_IMAGE_LAYOUT_GENERAL,VK_QUEUE_FAMILY_IGNORED,VK_QUEUE_FAMILY_IGNORED,
            VK_ACCESS_MEMORY_WRITE_BIT,VK_ACCESS_TRANSFER_READ_BIT,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT);
        if(!rc)rc=vks_sw_record_copy();
    }else rc=vks_record_barrier(vk_session.images.image[i],VK_IMAGE_LAYOUT_GENERAL,vk_session.family,VKS_FOREIGN,
        VK_ACCESS_MEMORY_WRITE_BIT,0,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT);
    if(!rc)rc=vks_dc_simple("vkEndCommandBuffer",1,&vk_session.r.cmdbuf,true);
    if(rc)return rc;
    d=mesa_dc_new();if(!d)return GPU_ERR_NOMEM;
    uint32_t f=mesa_dc_in(d,&vk_session.fence,8);
    if(mesa_dc_call(d,"vkResetFences",3,(uint64_t[]){vk_session.r.dev,1,f},4,0)<0){mesa_dc_free(d);return GPU_ERR_NOMEM;}
    if((rc=vks_dc_done(d,true,NULL,0)))return rc;
    d=mesa_dc_new();if(!d)return GPU_ERR_NOMEM;
    VkSubmitInfo si={.sType=VK_STRUCTURE_TYPE_SUBMIT_INFO,.commandBufferCount=1};
    uint32_t co=mesa_dc_in(d,&vk_session.r.cmdbuf,8),io=mesa_dc_in(d,&si,sizeof(si));
    mesa_dc_fix(d,io+offsetof(VkSubmitInfo,pCommandBuffers),co);
    if(mesa_dc_call(d,"vkQueueSubmit",4,(uint64_t[]){vk_session.r.queue,1,io,vk_session.fence},4,0)<0){mesa_dc_free(d);return GPU_ERR_NOMEM;}
    if((rc=vks_dc_done(d,true,NULL,0)))return rc;
    if(vk_session.pt.software){if((rc=vks_sw_wait_fence(vk_session.r.dev,vk_session.fence)))return rc;}
    else{
        d=mesa_dc_new();if(!d)return GPU_ERR_NOMEM;
        f=mesa_dc_in(d,&vk_session.fence,8);
        if(mesa_dc_call(d,"vkWaitForFences",5,(uint64_t[]){vk_session.r.dev,1,f,1,VKS_MAX_WAIT_NS},4,0)<0){mesa_dc_free(d);return GPU_ERR_NOMEM;}
        if((rc=vks_dc_done(d,true,NULL,0)))return rc;
    }
    vk_session.phase=VKS_GPU_READY;vk_session.foreign[i]=true;vk_session.target_filled=true;vk_session.cmd_token=0;
    return GPU_OK;
}
