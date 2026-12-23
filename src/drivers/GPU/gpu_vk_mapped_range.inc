// SPDX-License-Identifier: MIT
/* Flush/invalidate only the owner's currently mapped allocation window. Mesa
 * maps the full private import; never permit the application's smaller range
 * to grant access to padding or to another allocation. */
int gpu_vk_resource_mapped_range(int owner,int64_t sid,int64_t token,uint64_t off,uint64_t size,bool invalidate){
    struct gpu_vk_session_view v;int r=enter(owner,sid,&v);if(r)return r;
    struct vres_memory *m=find_memory(&v,token);
    if(!m)return leave(RMI_ERR_NOENT,false);
    if(!m->shared||!m->user_proc||m->user_proc->pid!=owner)return leave(RMI_ERR_ACCESS,false);
    if(off>m->size)return leave(RMI_ERR_INVAL,false);
    bool whole=size==UINT64_MAX;if(whole)size=m->size-off;
    if(off<m->map_offset||!range(m->map_bytes,off-m->map_offset,size))return leave(RMI_ERR_INVAL,false);
    bool uncertain=false;VkPhysicalDeviceProperties props={0};
    struct mesa_dc *d=mesa_dc_new();if(!d)return leave(RMI_ERR_NOMEM,false);
    uint32_t o=mesa_dc_out(d,sizeof(props));
    if(mesa_dc_call(d,"vkGetPhysicalDeviceProperties",2,(uint64_t[]){v.physical,o},2,0)<0)goto oom;
    r=run(d,false,&props,sizeof(props),&uncertain);if(r)return leave(r,uncertain);
    uint64_t atom=props.limits.nonCoherentAtomSize;
    if(!atom||(atom&(atom-1)))return leave(RMI_ERR_IO,true);
    if(off%atom||(!whole&&size%atom&&off+size!=m->shared_size))return leave(RMI_ERR_INVAL,false);
    VkMappedMemoryRange info={.sType=VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE,.memory=m->native,.offset=off,.size=whole?UINT64_MAX:size};
    d=mesa_dc_new();if(!d)return leave(RMI_ERR_NOMEM,false);
    uint32_t i=mesa_dc_in(d,&info,sizeof(info));
    if(mesa_dc_call(d,invalidate?"vkInvalidateMappedMemoryRanges":"vkFlushMappedMemoryRanges",3,(uint64_t[]){v.device,1,i},4,0)<0)goto oom;
    r=run(d,true,NULL,0,&uncertain);return leave(r,uncertain);
oom:mesa_dc_free(d);return leave(RMI_ERR_NOMEM,false);
}
