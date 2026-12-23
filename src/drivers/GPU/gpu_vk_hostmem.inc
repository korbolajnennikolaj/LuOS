// SPDX-License-Identifier: MIT
/* Page-isolated host allocation imports for linear staging buffers. Mesa and
 * the requesting process map the same fixed shmem pages, not a host heap
 * address or a copy. Lifetime is tied to the native VkDeviceMemory. */
/* Index and indirect command contents are parsed under an immutable lease:
 * they must never alias a mapping writable by a client. Other shader
 * inputs require device robust buffer access and exact import capability. */
static int host_buffer_usage(const struct gpu_vk_session_view *v,uint32_t usage,bool *eligible,bool *uncertain){
    const uint32_t staging=VK_BUFFER_USAGE_TRANSFER_SRC_BIT|VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    const uint32_t shader=VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT|VK_BUFFER_USAGE_STORAGE_BUFFER_BIT|VK_BUFFER_USAGE_VERTEX_BUFFER_BIT;
    *eligible=false;
    if(!v->software||!v->host_import_alignment||!usage||(usage&~(staging|shader)))return RMI_OK;
    if(!(usage&shader)){*eligible=true;return RMI_OK;} /* checked at device creation */
    if(!v->robust_buffer_access)return RMI_OK;
    VkPhysicalDeviceExternalBufferInfo bi={.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_BUFFER_INFO,
        .usage=usage|staging,.handleType=VK_EXTERNAL_MEMORY_HANDLE_TYPE_HOST_ALLOCATION_BIT_EXT};
    VkExternalBufferProperties props={.sType=VK_STRUCTURE_TYPE_EXTERNAL_BUFFER_PROPERTIES};
    struct mesa_dc *d=mesa_dc_new();if(!d)return RMI_ERR_NOMEM;
    uint32_t in=mesa_dc_in(d,&bi,sizeof(bi)),out=mesa_dc_in(d,&props,sizeof(props)),result=mesa_dc_out(d,sizeof(props));
    if(mesa_dc_call(d,"vkGetPhysicalDeviceExternalBufferProperties",3,(uint64_t[]){v->physical,in,out},6,0)<0||
       mesa_dc_call(d,"memcpy",3,(uint64_t[]){result,out,sizeof(props)},3,0)<0){mesa_dc_free(d);return RMI_ERR_NOMEM;}
    int rc=run(d,false,&props,sizeof(props),uncertain);if(rc)return rc;
    VkExternalMemoryProperties *ep=&props.externalMemoryProperties;
    *eligible=(ep->externalMemoryFeatures&VK_EXTERNAL_MEMORY_FEATURE_IMPORTABLE_BIT)&&
        !(ep->externalMemoryFeatures&VK_EXTERNAL_MEMORY_FEATURE_DEDICATED_ONLY_BIT)&&
        (ep->compatibleHandleTypes&VK_EXTERNAL_MEMORY_HANDLE_TYPE_HOST_ALLOCATION_BIT_EXT);
    return RMI_OK;
}
static void host_client_unmap(struct vres_memory *m) {
    if(m->user_proc){
        (void)mm_unmap_rmi_shared_exact(&m->user_proc->mm,m->shared,m->user_addr,m->shared_size);
        proc_put(m->user_proc);m->user_proc=NULL;m->user_addr=0;m->map_offset=0;m->map_bytes=0;
    }
}
static void host_backing_release(struct vres_memory *m,bool native_gone) {
    if(!m->shared)return;
    host_client_unmap(m);
    /* An uncertain host may still be executing a command. Its VMA retains
     * the backing until that process exits; never revoke it prematurely. */
    if(m->host_proc){
        if(native_gone)(void)mm_unmap_rmi_shared_exact(&m->host_proc->mm,m->shared,m->host_addr,m->shared_size);
        proc_put(m->host_proc);
    }
    ufile_put(m->shared);m->shared=NULL;m->host_proc=NULL;m->host_addr=0;
}
static int imported_memory_create(const struct gpu_vk_session_view *v,uint32_t type,
    struct vres_memory *m,uint64_t dedicated_native,bool *uncertain){
    struct mesa_dc *d=mesa_dc_new();if(!d)return RMI_ERR_NOMEM;
    const char name[]="vkGetMemoryHostPointerPropertiesEXT";
    uint32_t s=mesa_dc_in(d,name,sizeof(name));
    if(mesa_dc_call(d,"vkGetDeviceProcAddr",2,(uint64_t[]){v->device,s},2,0)<0){mesa_dc_free(d);return RMI_ERR_NOMEM;}
    uint64_t fn=0;int r=mesa_dc_run(d,&fn,1,NULL,0,VRES_TIMEOUT);mesa_dc_free(d);
    if(r){*uncertain=true;return err(r);}if(!fn)return RMI_ERR_NOIMPL;
    VkMemoryHostPointerPropertiesEXT props={.sType=VK_STRUCTURE_TYPE_MEMORY_HOST_POINTER_PROPERTIES_EXT};
    d=mesa_dc_new();if(!d)return RMI_ERR_NOMEM;
    uint32_t p=mesa_dc_in(d,&props,sizeof(props));
    if(mesa_dc_fnptr(d,5,(uint64_t[]){fn,v->device,VK_EXTERNAL_MEMORY_HANDLE_TYPE_HOST_ALLOCATION_BIT_EXT,m->host_addr,p},16,0)<0)goto oom;
    uint32_t bits=mesa_dc_out(d,4);
    if(mesa_dc_call(d,"memcpy",3,(uint64_t[]){bits,p+offsetof(VkMemoryHostPointerPropertiesEXT,memoryTypeBits),4},3,0)<0)goto oom;
    uint32_t mask=0;r=run(d,true,&mask,4,uncertain);if(r)return r;if(!(mask&(1u<<type)))return RMI_ERR_NOIMPL;
    VkImportMemoryHostPointerInfoEXT hi={.sType=VK_STRUCTURE_TYPE_IMPORT_MEMORY_HOST_POINTER_INFO_EXT,
       .handleType=VK_EXTERNAL_MEMORY_HANDLE_TYPE_HOST_ALLOCATION_BIT_EXT,.pHostPointer=(void *)(uintptr_t)m->host_addr};
    VkMemoryAllocateInfo ai={.sType=VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,.allocationSize=m->shared_size,.memoryTypeIndex=type};
    d=mesa_dc_new();if(!d)return RMI_ERR_NOMEM;
    uint32_t a=mesa_dc_in(d,&ai,sizeof(ai)),h=mesa_dc_in(d,&hi,sizeof(hi)),o=mesa_dc_out(d,8);
    mesa_dc_fix(d,a+offsetof(VkMemoryAllocateInfo,pNext),h);
    if(dedicated_native){
        VkMemoryDedicatedAllocateInfo di={.sType=VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO,.buffer=dedicated_native};
        uint32_t de=mesa_dc_in(d,&di,sizeof(di));mesa_dc_fix(d,h+offsetof(VkImportMemoryHostPointerInfoEXT,pNext),de);
    }
    if(mesa_dc_call(d,"vkAllocateMemory",4,(uint64_t[]){v->device,a,0,o},10,0)<0)goto oom;
    r=run(d,true,&m->native,8,uncertain);if(!r&&!m->native){*uncertain=true;return RMI_ERR_IO;}return r;
oom:mesa_dc_free(d);return RMI_ERR_NOMEM;
}
static int host_allocate_entered(struct gpu_vk_session_view v,uint64_t size,uint32_t type,struct vres_buffer *b,int64_t *token){
    const uint64_t quota=LUOS_GPU_SHARED_BUDGET;
    int r;
    if(!token||!size||size>(16ull<<20)||type>=32)return leave(RMI_ERR_INVAL,false);
    if(!v.host_import_alignment||!v.software)return leave(RMI_ERR_NOIMPL,false);
    uint64_t rounded=(size+4095)&~4095ull,total=0,shared=0;unsigned slot=VRES_SLOTS;
    for(unsigned i=0;i<VRES_SLOTS;i++){if(memories[i].token){total+=memories[i].size;shared+=memories[i].shared_size;}else if(slot==VRES_SLOTS)slot=i;}
    if(slot==VRES_SLOTS||serial==INT64_MAX||size>VRES_TOTAL-total||rounded>quota-shared)return leave(RMI_ERR_NOSPACE,false);
    bool uncertain=false;VkPhysicalDeviceMemoryProperties mp;
    if((r=memprops(&v,&mp,&uncertain)))return leave(r,uncertain);
    if(!(coherent_mask(&mp)&(1u<<type)))return leave(RMI_ERR_NOIMPL,false);
    if(mp.memoryTypes[type].heapIndex>=mp.memoryHeapCount||rounded>mp.memoryHeaps[mp.memoryTypes[type].heapIndex].size)return leave(RMI_ERR_NOMEM,false);
    if(b&&(!b->host_import||b->memory||size!=b->req.size||size!=rounded||!(b->req.memory_type_bits&(1u<<type))))return leave(RMI_ERR_INVAL,false);
    struct vres_memory m={.owner=v.owner,.session=v.session,.dedicated=b?b->token:0,.device=v.device,.size=size,.type=type,.shared_size=rounded};
    if(vfs_memfd_fixed("vk-coherent",rounded,&m.shared))return leave(RMI_ERR_NOMEM,false);
    m.host_proc=mesa_pinned_process_ref(v.epoch);
    if(!m.host_proc||mm_map_gpu_shared(&m.host_proc->mm,m.shared,rounded,&m.host_addr)){host_backing_release(&m,true);return leave(RMI_ERR_NOMEM,false);}
    if(!m.host_addr||m.host_addr%v.host_import_alignment){host_backing_release(&m,true);return leave(RMI_ERR_IO,false);}
    r=imported_memory_create(&v,type,&m,b?b->native:0,&uncertain);
    if(r){host_backing_release(&m,!uncertain);return leave(r,uncertain);}
    m.token=++serial;memories[slot]=m;*token=m.token;return leave(RMI_OK,false);
}
int gpu_vk_resource_allocate_shared(int owner,int64_t session,uint64_t size,uint32_t type,int64_t *token){
    struct gpu_vk_session_view v;int r=enter(owner,session,&v);if(r)return r;
    return host_allocate_entered(v,size,type,NULL,token);
}
int gpu_vk_resource_map_shared(int owner,int64_t session,int64_t token,uint64_t offset,uint64_t size,uint64_t *address){
    if(!address)return RMI_ERR_INVAL;
    struct gpu_vk_session_view v;int r=enter(owner,session,&v);if(r)return r;
    struct vres_memory *m=find_memory(&v,token);if(!m)return leave(RMI_ERR_NOENT,false);
    if(!m->shared)return leave(RMI_ERR_NOIMPL,false);
    if(m->user_proc)return leave(RMI_ERR_BUSY,false);
    if(offset>m->size)return leave(RMI_ERR_INVAL,false);
    if(size==UINT64_MAX)size=m->size-offset;
    if(!range(m->size,offset,size))return leave(RMI_ERR_INVAL,false);
    struct process *p=proc_find_ready_pid_ref(owner);
    if(!p||p->abi!=PROC_ABI_RMI||p->exiting||p->done){if(p)proc_put(p);return leave(RMI_ERR_ACCESS,false);}
    bool uncertain=false;uint64_t mapped=0;r=map(v.device,m->native,m->shared_size,&mapped,&uncertain);
    if(r){proc_put(p);return leave(r,uncertain);}
    uint64_t addr=0;
    if(mm_map_gpu_shared(&p->mm,m->shared,m->shared_size,&addr)){
        int ur=unmap(v.device,m->native,&uncertain);proc_put(p);return leave(ur?ur:RMI_ERR_NOMEM,uncertain);
    }
    m->user_proc=p;m->user_addr=addr;m->map_offset=offset;m->map_bytes=size;*address=addr+offset;
    return leave(RMI_OK,false);
}
int gpu_vk_resource_unmap_shared(int owner,int64_t session,int64_t token){
    struct gpu_vk_session_view v;int r=enter(owner,session,&v);if(r)return r;
    struct vres_memory *m=find_memory(&v,token);if(!m)return leave(RMI_ERR_NOENT,false);
    if(!m->shared||!m->user_proc)return leave(RMI_ERR_INVAL,false);
    bool uncertain=false;r=unmap(v.device,m->native,&uncertain);
    host_client_unmap(m);return leave(r,uncertain);
}
