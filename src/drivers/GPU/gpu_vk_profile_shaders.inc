/* SPDX-License-Identifier: MIT */
/* Dedicated per-device modules for the canonical, bounded Mesa profile.
 * Native driver handles and reflected metadata are never accepted as input
 * from an RMI caller. Graphics pipeline creation consumes both atomically
 * under the same owner/session guard. */
#include "../../../userspace/rmi/libc/include/rmi/vk_bounded_wire.h"
#define MD_MODULES 64u
struct md_module {struct basis b;struct luos_shader_info info;};
static struct md_module md_modules[MD_MODULES];
static uint64_t shader_serial;
static struct md_module *md_module_find(const struct gpu_vk_session_view *v,int64_t token){
    for(unsigned n=0;n<MD_MODULES;n++)if(match(&md_modules[n].b,v,token))return md_modules+n;return NULL;
}
int gpu_vk_profile_module_create(int owner,int64_t session,const void *data,uint32_t bytes,int64_t *token){
    if(!data||!token||bytes<20||bytes>LUOS_BOUNDED_WORDS*4||(bytes&3))return RMI_ERR_INVAL;*token=0;
    struct gpu_vk_session_view v;int rc=enter(owner,session,&v);if(rc)return rc;
    if(!v.robust_buffer_access||!v.dynamic_rendering)return leave(RMI_ERR_NOIMPL,false);
    unsigned at=0;while(at<MD_MODULES&&md_modules[at].b.token)at++;
    if(at==MD_MODULES||shader_serial>=0x00ffffffffffffffULL)return leave(RMI_ERR_NOSPACE,false);
    struct mesa_dc *d=mesa_dc_new();if(!d)return leave(RMI_ERR_NOMEM,false);
    struct luos_shader_result result={0};uint32_t input=mesa_dc_in(d,data,bytes),out=mesa_dc_out(d,sizeof(result));
    if(mesa_dc_call(d,"luosCreateBoundedShader2",5,(uint64_t[]){v.device,input,bytes/4,out,LUOS_SHADER_READONLY_BUFFER|LUOS_SHADER_PROVEN_LOOPS|(v.robust_image_access?LUOS_SHADER_ROBUST_IMAGE:0)},10,0)<0){mesa_dc_free(d);return leave(RMI_ERR_NOMEM,false);}
    uint64_t raw=UINT64_MAX;rc=mesa_dc_run(d,&raw,1,&result,sizeof(result),DESC_TIMEOUT);mesa_dc_free(d);if(rc)return leave(err(rc),true);
    int32_t vr=(int32_t)raw;
    if(vr==-8 /* VK_ERROR_FEATURE_NOT_PRESENT */)return leave(RMI_ERR_NOIMPL,false);
    if(vr==VK_ERROR_OUT_OF_DEVICE_MEMORY||vr==VK_ERROR_OUT_OF_HOST_MEMORY)return leave(RMI_ERR_NOMEM,false);
    const struct luos_shader_info *s=&result.info;
    if(vr!=VK_SUCCESS||!result.module||s->version!=1||(s->stage!=VK_SHADER_STAGE_VERTEX_BIT&&s->stage!=VK_SHADER_STAGE_FRAGMENT_BIT)||
       s->resources>LUOS_BOUNDED_RES||s->push_bytes>256||!s->blocks||s->blocks>LUOS_BOUNDED_BLOCKS||s->words>LUOS_BOUNDED_CANON_WORDS)return leave(RMI_ERR_IO,true);
    int64_t id=(int64_t)(0x5700000000000000ULL|++shader_serial);
    md_modules[at]=(struct md_module){.b={.owner=v.owner,.session=v.session,.token=id,.device=v.device,.native=result.module},.info=*s};
    *token=id;return leave(RMI_OK,false);
}
int gpu_vk_profile_module_destroy(int owner,int64_t session,int64_t token){
    struct gpu_vk_session_view v;int rc=enter(owner,session,&v);if(rc)return rc;
    struct md_module *m=md_module_find(&v,token);if(!m)return leave(RMI_ERR_NOENT,false);
    bool uncertain=false;rc=destroy("vkDestroyShaderModule",v.device,m->b.native,&uncertain);if(!rc)memset(m,0,sizeof(*m));return leave(rc,uncertain);
}
static bool md_module_drop(int owner,int64_t session,bool host,bool *uncertain){
    for(unsigned n=0;n<MD_MODULES;n++){struct md_module *m=md_modules+n;if(!m->b.token||m->b.owner!=owner||m->b.session!=session)continue;
        if(host&&destroy("vkDestroyShaderModule",m->b.device,m->b.native,uncertain))host=false;memset(m,0,sizeof(*m));}return host;
}
