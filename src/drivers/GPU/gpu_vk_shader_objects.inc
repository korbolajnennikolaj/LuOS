/* SPDX-License-Identifier: MIT */
#include "gpu_vk_spirv_policy.h"
static int vks_enter(int owner,int64_t token);
static int vks_spirv_validate_host(const uint32_t *words,uint32_t bytes);

/* Device-local shader objects own their driver handle. Pipelines use the
 * modules only during creation, as required by Vulkan, and never retain
 * ownership. Revoked hosts are not called during cleanup. */
static bool vks_module_get_interface_locked(int64_t token,uint32_t stage,bool textured,uint64_t *native,uint32_t *mask) {
    if(!native || !mask || token<=0)return false;
    for(unsigned i=0;i<VKS_APP_SHADERS;i++){
        struct vks_app_shader *m=&vk_session.shaders[i];
        if(m->token==(uint64_t)token && m->stage==stage && (stage==0 || m->texture==textured)) {
            *native=m->native;*mask=m->ubo_mask;return true;
        }
    }
    return false;
}
static bool vks_module_get_locked(int64_t token,uint32_t stage,bool textured,uint64_t *native) {
    uint32_t mask=0;return vks_module_get_interface_locked(token,stage,textured,native,&mask)&&!mask;
}
static bool vks_shader_drop_locked(void) {
    for(unsigned i=0;i<VKS_APP_SHADERS;i++){
        struct vks_app_shader *m=&vk_session.shaders[i];
        if(m->native && vks_dc_simple("vkDestroyShaderModule",3,(uint64_t[]){vk_session.r.dev,m->native,0},false))return false;
        memset(m,0,sizeof(*m));
    }
    return true;
}
int gpu_vk_shader_create(int owner,int64_t session,const void *bytes,uint32_t len,int32_t *vkresult,int64_t *token) {
    if(!token || !vkresult || !bytes || len<20 || (len&3) || len>4*VKS_SPV_MAX_WORDS)return GPU_ERR_PARAM;
    *token=0;*vkresult=0;
    int rc=vks_enter(owner,session);if(rc)return rc;
    uint32_t *words=kmalloc(len);
    if(!words){gpu_vk_session_leave();return GPU_ERR_NOMEM;}
    memcpy(words,bytes,len);
    unsigned slot=0;
    while(slot<VKS_APP_SHADERS && vk_session.shaders[slot].token)slot++;
    if(slot==VKS_APP_SHADERS){rc=GPU_ERR_OVERFLOW;goto out;}
    int64_t serial=vk_token();if(serial<=0 || (uint64_t)serial>0x00ffffffffffffffULL){rc=GPU_ERR_OVERFLOW;goto out;}
    bool tex=false;uint32_t stage=0,mask=0;
    if(!vks_spirv_policy_reflect(words,len/4,0,false,&mask)){
        stage=4;
        if(!vks_spirv_policy_reflect(words,len/4,4,false,&mask)){
            tex=true;
            if(!vks_spirv_policy_reflect(words,len/4,4,true,&mask)){rc=GPU_ERR_UNSUPPORTED;goto out;}
        }
    }
    rc=vks_spirv_validate_host(words,len);
    if(rc){if(rc!=GPU_ERR_PARAM) gpu_vk_session_poison();goto out;}
    struct mesa_dc *d=mesa_dc_new();if(!d){rc=GPU_ERR_NOMEM;goto out;}
    VkShaderModuleCreateInfo ci={.sType=VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,.codeSize=len};
    uint32_t code=mesa_dc_in(d,words,len),info=mesa_dc_in(d,&ci,sizeof(ci)),handle=mesa_dc_out(d,8);
    mesa_dc_fix(d,info+offsetof(VkShaderModuleCreateInfo,pCode),code);
    if(mesa_dc_call(d,"vkCreateShaderModule",4,(uint64_t[]){vk_session.r.dev,info,0,handle},10,0)<0){
        mesa_dc_free(d);rc=GPU_ERR_NOMEM;goto out;
    }
    uint64_t raw=UINT64_MAX,native=0;
    rc=mesa_dc_run(d,&raw,1,&native,8,VKS_FD_TIMEOUT);mesa_dc_free(d);
    if(rc){gpu_vk_session_poison();goto out;}
    *vkresult=(int32_t)raw;
    if(*vkresult)goto out;
    if(!native){gpu_vk_session_poison();rc=GPU_ERR_DRM;goto out;}
    uint64_t key=0x5300000000000000ULL|(uint64_t)serial;
    vk_session.shaders[slot]=(struct vks_app_shader){.token=key,.native=native,.stage=stage,.texture=tex,.ubo_mask=mask};
    *token=(int64_t)key;
out:
    kfree(words);gpu_vk_session_leave();return rc;
}
int gpu_vk_shader_destroy(int owner,int64_t session,int64_t token) {
    int rc=vks_enter(owner,session);if(rc)return rc;
    if(!token){gpu_vk_session_leave();return GPU_OK;}
    rc=GPU_ERR_STATE;
    for(unsigned i=0;i<VKS_APP_SHADERS;i++){
        struct vks_app_shader *m=&vk_session.shaders[i];
        if(m->token!=(uint64_t)token)continue;
        rc=vks_dc_simple("vkDestroyShaderModule",3,(uint64_t[]){vk_session.r.dev,m->native,0},false);
        if(rc)gpu_vk_session_poison();else memset(m,0,sizeof(*m));
        break;
    }
    gpu_vk_session_leave();return rc;
}
