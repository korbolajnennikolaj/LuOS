/* SPDX-License-Identifier: MIT */
#include "drivers/GPU/mesa_vk_defs.h"
#include "../../../../userspace/rmi/libc/include/rmi/vk_query_wire.h"

/* Do not enter the driver with caller-selected handles, function names,
 * raw pointers, pNext chains or arbitrary enum/flag extension values. */
static bool vr_query_core_format(int64_t f) {return f>=1 && f<=184;}
static int vr_physical_query(void *ctx,const rmi_value_t *a,int n,rmi_value_t *ret,int cap) {
    (void)ctx;
    int r=vk_surface_args(a,n,8,ret,cap,1);if(r)return r;
    int64_t session=a[0].u.i,op=a[1].u.i,format=a[2].u.i,type=a[3].u.i,
        tiling=a[4].u.i,usage=a[5].u.i,flags=a[6].u.i,count=a[7].u.i;
    if(session<=0)return RMI_ERR_INVAL;
    const char *name=NULL;
    uint32_t len=0;
    union {
        VkPhysicalDeviceProperties properties;
        VkPhysicalDeviceFeatures features;
        VkPhysicalDeviceMemoryProperties memory;
        VkFormatProperties format;
        struct {uint32_t count;VkQueueFamilyProperties rows[RMI_VK_QUERY_MAX_FAMILIES];} queue;
        struct {VkImageFormatProperties properties;int32_t result;} image;
    } out;
    memset(&out,0,sizeof(out));
    switch(op) {
    case RMI_VK_QUERY_PROPERTIES:name="vkGetPhysicalDeviceProperties";len=sizeof(out.properties);break;
    case RMI_VK_QUERY_FEATURES:name="vkGetPhysicalDeviceFeatures";len=sizeof(out.features);break;
    case RMI_VK_QUERY_MEMORY:name="vkGetPhysicalDeviceMemoryProperties";len=sizeof(out.memory);break;
    case RMI_VK_QUERY_FORMAT:
        if(!vr_query_core_format(format))return RMI_ERR_INVAL;
        name="vkGetPhysicalDeviceFormatProperties";len=sizeof(out.format);break;
    case RMI_VK_QUERY_QUEUE_FAMILIES:
        if(count < -1 || count>UINT32_MAX)return RMI_ERR_INVAL;
        name="vkGetPhysicalDeviceQueueFamilyProperties";break;
    case RMI_VK_QUERY_IMAGE_FORMAT:
        if(!vr_query_core_format(format)||type<0||type>2||tiling<0||tiling>1||
            usage<=0||(usage&~0xffULL)||flags<0||
            (flags&~(VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT|VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT)) ||
            ((flags&VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT) && type!=VK_IMAGE_TYPE_2D) ||
            ((usage&VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT) &&
             ((usage&~(VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT|VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT|
                 VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT|VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT)) ||
              !(usage&(VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT|VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT|VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT)))))
            return RMI_ERR_INVAL;
        name="vkGetPhysicalDeviceImageFormatProperties";len=sizeof(out.image.properties);break;
    default:return RMI_ERR_NOIMPL;
    }
    if(op!=RMI_VK_QUERY_IMAGE_FORMAT && (type||tiling||usage||flags))return RMI_ERR_INVAL;
    if(op!=RMI_VK_QUERY_IMAGE_FORMAT && op!=RMI_VK_QUERY_FORMAT && format)return RMI_ERR_INVAL;
    if(op!=RMI_VK_QUERY_QUEUE_FAMILIES && count)return RMI_ERR_INVAL;
    int owner=vk_surface_owner();if(owner<=0)return RMI_ERR_ACCESS;
    struct gpu_vk_session_view view;
    r=gpu_vk_session_enter(owner,session,&view);
    if(r)return vk_surface_err(r);
    struct mesa_dc *d=NULL;
    if(!view.physical){r=GPU_ERR_STATE;goto poison;}
    if(op==RMI_VK_QUERY_QUEUE_FAMILIES) {
        uint32_t actual=0;
        d=mesa_dc_new();if(!d){r=GPU_ERR_NOMEM;goto done;}
        uint32_t co=mesa_dc_out(d,4);
        if(mesa_dc_call(d,name,3,(uint64_t[]){view.physical,co,0},2,0)<0){r=GPU_ERR_NOMEM;goto done;}
        r=mesa_dc_run(d,NULL,0,&actual,4,3000);mesa_dc_free(d);d=NULL;
        if(r)goto poison;
        if(!actual || actual>RMI_VK_QUERY_MAX_FAMILIES){r=GPU_ERR_UNSUPPORTED;goto done;}
        if(count==-1) {out.queue.count=actual;len=4;goto success;}
        if((uint64_t)count<actual)actual=(uint32_t)count;
        if(!actual){len=4;goto success;}
        d=mesa_dc_new();if(!d){r=GPU_ERR_NOMEM;goto done;}
        /* Vulkan count is INOUT, initially bounded by our allocated array.
         * Copy the driver-updated count out after it has populated that array. */
        co=mesa_dc_in(d,&actual,4);
        uint32_t bytes=actual*sizeof(VkQueueFamilyProperties);
        uint32_t rows=mesa_dc_out(d,bytes);
        uint8_t packed[RMI_VK_QUERY_MAX_FAMILIES*sizeof(VkQueueFamilyProperties)+4]={0};
        if(mesa_dc_call(d,name,3,(uint64_t[]){view.physical,co,rows},6,0)<0){r=GPU_ERR_NOMEM;goto done;}
        uint32_t result_count=mesa_dc_out(d,4);
        if(mesa_dc_call(d,"memcpy",3,(uint64_t[]){result_count,co,4},3,0)<0){r=GPU_ERR_NOMEM;goto done;}
        r=mesa_dc_run(d,NULL,0,packed,bytes+4,3000);
        if(r)goto poison;
        memcpy(&out.queue.count,packed+bytes,4);
        if(out.queue.count>actual){r=GPU_ERR_DRM;goto poison;}
        memcpy(out.queue.rows,packed,out.queue.count*sizeof(VkQueueFamilyProperties));
        len=4+out.queue.count*sizeof(VkQueueFamilyProperties);
    } else {
        d=mesa_dc_new();if(!d){r=GPU_ERR_NOMEM;goto done;}
        uint32_t bo=mesa_dc_out(d,len);
        int q;
        if(op==RMI_VK_QUERY_FORMAT)
            q=mesa_dc_call(d,name,3,(uint64_t[]){view.physical,format,bo},4,0);
        else if(op==RMI_VK_QUERY_IMAGE_FORMAT)
            q=mesa_dc_call(d,name,7,(uint64_t[]){view.physical,format,type,tiling,usage,flags,bo},64,0);
        else q=mesa_dc_call(d,name,2,(uint64_t[]){view.physical,bo},2,0);
        if(q<0){r=GPU_ERR_NOMEM;goto done;}
        uint64_t native=0;
        r=mesa_dc_run(d,&native,1,&out,len,3000);
        if(r)goto poison;
        if(op==RMI_VK_QUERY_IMAGE_FORMAT) {
            out.image.result=(int32_t)native;
            if(out.image.result)memset(&out.image.properties,0,sizeof(out.image.properties));
            len=sizeof(out.image.properties)+4;
        } else if(op==RMI_VK_QUERY_PROPERTIES) {
            if(!out.properties.apiVersion || out.properties.deviceType>4 ||
                !memchr(out.properties.deviceName,0,sizeof(out.properties.deviceName))) {r=GPU_ERR_DRM;goto poison;}
        } else if(op==RMI_VK_QUERY_MEMORY) {
            if(!out.memory.memoryTypeCount || out.memory.memoryTypeCount>32 ||
                !out.memory.memoryHeapCount || out.memory.memoryHeapCount>16){r=GPU_ERR_DRM;goto poison;}
            for(uint32_t i=0;i<out.memory.memoryTypeCount;++i)
                if(out.memory.memoryTypes[i].heapIndex>=out.memory.memoryHeapCount){r=GPU_ERR_DRM;goto poison;}
        }
    }
success:
    mesa_dc_free(d);gpu_vk_session_leave();
    r=rmi_value_set_bytes(ret,(uint8_t*)&out,len);return r==RMI_OK?1:r;
poison:
    gpu_vk_session_poison();
done:
    mesa_dc_free(d);gpu_vk_session_leave();return vk_surface_err(r);
}
#define VK_QUERY_RMI_SYMS \
 RMI_FUNC_DEF("vk_surface_query_physical",RMI_ACCESS_PUBLIC_RW,vr_physical_query,NULL, \
 "(session:int,query:int,format:int,type:int,tiling:int,usage:int,flags:int,count:int)->bytes"),
