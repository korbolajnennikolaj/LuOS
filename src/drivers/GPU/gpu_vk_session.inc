/* SPDX-License-Identifier: MIT
 * Included in gpu_demo_vk.c to share private, trusted Vulkan allocation and
 * DMA-BUF export helpers. The public protocol only deals in owner tokens.
 */
#include "drivers/GPU/gpu_vk_session.h"
#include "drivers/GPU/gpu_vk_resources.h"
#include "drivers/GPU/gpu_vk_descriptors.h"
#include "../../../userspace/rmi/libc/include/rmi/vk_pipeline_state_wire.h"

#define VKS_FOREIGN (~2u) /* VK_QUEUE_FAMILY_FOREIGN_EXT */
#define VKS_FD_TIMEOUT 5000
#define VKS_MAX_PHYSICAL 16
#define VKS_MAX_FAMILY 32
#define VKS_OFFSCREEN 2
#define VKS_ACCESS_TRANSFER (VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_TRANSFER_READ_BIT)
#define VKS_MAX_WAIT_NS 1000000000ULL
#define VKS_API_1_3 0x00403000u

extern int gpu_client_open_exclusive_api(int dev_idx,uint8_t api);
/* Hook from optional managed-buffer provider, if integrated. */
extern bool gpu_vk_transfer_drop(int owner,int64_t session,bool host_alive);
extern bool gpu_vk_resources_drop(int owner,int64_t session,bool host_alive);
extern bool gpu_vk_buffers_drop(int owner,int64_t session,bool host_alive) __attribute__((weak));

enum vks_phase { VKS_FREE, VKS_ACQUIRED, VKS_RECORDING, VKS_RENDERING, VKS_EXECUTABLE, VKS_GPU_READY };
struct vks_owned_image {
    uint64_t image, memory, view;
    int64_t token;
    bool initialized, filled;
};
struct vks_pipeline_variant {
    int64_t token;
    uint64_t pipeline,layout;
    uint32_t topology, required_uniforms;
    int64_t descriptor_layout;
};
struct vks_app_shader {uint64_t token,native;uint32_t stage;bool texture;uint32_t ubo_mask;};
#define VKS_APP_SHADERS 16
static struct {
    struct vks_app_shader shaders[VKS_APP_SHADERS];
    int owner;
    int64_t token, image_token, cmd_token, serial, pipeline_token;
    int64_t wsi_swapchain,wsi_images[VKZ_BUFS],wsi_views[VKZ_BUFS];
    uint32_t wsi_image_refs[VKZ_BUFS],wsi_view_refs[VKZ_BUFS];
    int64_t bound_pipeline,bound_set;
    int64_t retained_sets[32];
    unsigned retained_count;
    struct vks_pipeline_variant variants[RMI_VK_PIPELINE_MAX_VARIANTS];
    uint32_t vertices, index_count, index_type;
    uint32_t indices[GPU_VK_SURFACE_MAX_INDICES];
    uint32_t epoch, family, api_version;
    uint32_t host_import_alignment;
    uint64_t buffer_image_granularity;
    bool poisoned, robust_buffer_access, dynamic_rendering, robust_image_access, indirect_first_instance;
    enum vks_phase phase;
    int current;
    struct vks v;
    struct vkres r;
    struct vkzc images;
    struct vks_owned_image off[VKS_OFFSCREEN];
    bool foreign[VKZ_BUFS], target_filled;
    uint64_t fence;
    struct {uint64_t buffer, memory, mapped; uint32_t bytes;} readback;
    gpu_present pt;
} vk_session;
static int64_t vk_session_serial;
static int vk_session_busy;

static void vk_session_lock(void) {
    while (__atomic_exchange_n(&vk_session_busy,1,__ATOMIC_ACQ_REL)) scheduler_sleep_ms(1);
}
static void vk_session_unlock(void) { __atomic_store_n(&vk_session_busy,0,__ATOMIC_RELEASE); }
static int64_t vk_token(void) {
    if (vk_session_serial==INT64_MAX) return 0;
    return ++vk_session_serial;
}
static bool vk_session_live(void) {
    return vk_session.token && !vk_session.poisoned && mesa_ready() &&
        vk_session.epoch==mesa_epoch_get() && gpu_present_lease_alive(&vk_session.pt);
}

/* Exact signed Vulkan VkResult and separate transport error. Only our own
 * trusted code constructs calls; untrusted names, handles and pointers never
 * enter this path. */
static int vks_dc_done(struct mesa_dc *d,bool result,void *out,uint32_t len) {
    if (!d) return GPU_ERR_NOMEM;
    uint64_t ret=UINT64_MAX;
    int r=mesa_dc_run(d,&ret,1,out,len,VKS_FD_TIMEOUT);
    mesa_dc_free(d);
    if (r) return r;
    if (!result || (int32_t)ret==0) return GPU_OK;
    return (int32_t)ret==2 /* VK_TIMEOUT */ ? GPU_ERR_TIMEOUT : GPU_ERR_DRM;
}
static int vks_dc_simple(const char *name,uint8_t n,const uint64_t *a,bool result) {
    struct mesa_dc *d=mesa_dc_new();
    if (!d) return GPU_ERR_NOMEM;
    if (mesa_dc_call(d,name,n,a,0,0)<0) { mesa_dc_free(d);return GPU_ERR_NOMEM; }
    return vks_dc_done(d,result,NULL,0);
}
static int vks_dc_create(const char *name,uint64_t parent,const void *info,uint32_t len,uint64_t *object) {
    struct mesa_dc *d=mesa_dc_new();
    if (!d) return GPU_ERR_NOMEM;
    uint32_t i=mesa_dc_in(d,info,len),o=mesa_dc_out(d,8);
    *object=0;
    if (mesa_dc_call(d,name,4,(uint64_t[]){parent,i,0,o},(1u<<1)|(1u<<3),0)<0) {
        mesa_dc_free(d);return GPU_ERR_NOMEM;
    }
    int r=vks_dc_done(d,true,object,8);
    return r?r:*object?GPU_OK:GPU_ERR_DRM;
}
static int vks_dc_instance(uint64_t *instance) {
    struct mesa_dc *d=mesa_dc_new();
    if(!d)return GPU_ERR_NOMEM;
    uint32_t version=0,o_version=mesa_dc_out(d,sizeof(version));
    if(mesa_dc_call(d,"vkEnumerateInstanceVersion",1,(uint64_t[]){o_version},1,0)<0){mesa_dc_free(d);return GPU_ERR_NOMEM;}
    int rc=vks_dc_done(d,true,&version,sizeof(version));if(rc)return rc;
    if(version<VK_API_VERSION_1_1)return GPU_ERR_UNSUPPORTED;
    vk_session.api_version=version<VKS_API_1_3?version:VKS_API_1_3;
    d=mesa_dc_new();if(!d)return GPU_ERR_NOMEM;
    VkApplicationInfo ai={.sType=VK_STRUCTURE_TYPE_APPLICATION_INFO,.apiVersion=vk_session.api_version};
    VkInstanceCreateInfo ci={.sType=VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    uint32_t a=mesa_dc_in(d,&ai,sizeof(ai)),i=mesa_dc_in(d,&ci,sizeof(ci)),o=mesa_dc_out(d,8);
    mesa_dc_fix(d,i+offsetof(VkInstanceCreateInfo,pApplicationInfo),a);
    *instance=0;
    if (mesa_dc_call(d,"vkCreateInstance",3,(uint64_t[]){i,0,o},5,0)<0) {mesa_dc_free(d);return GPU_ERR_NOMEM;}
    int r=vks_dc_done(d,true,instance,8);
    return r?r:*instance?GPU_OK:GPU_ERR_DRM;
}

/* Linux LKPI dev_t uses 20 minor bits. Compare actual DRM identity reported
 * by Vulkan, not ICD enumeration order or the Mesa GL renderer string. */
static bool vks_drm_match(const struct VkPhysicalDeviceDrmPropertiesEXT *p,const struct gpu_device *gpu) {
    return (p->hasPrimary && gpu->primary_devt &&
        p->primaryMajor==(int64_t)(gpu->primary_devt>>20) && p->primaryMinor==(int64_t)(gpu->primary_devt&0xfffff)) ||
        (p->hasRender && gpu->render_devt &&
        p->renderMajor==(int64_t)(gpu->render_devt>>20) && p->renderMinor==(int64_t)(gpu->render_devt&0xfffff));
}
static int vks_drm_props(uint64_t pdev,struct VkPhysicalDeviceDrmPropertiesEXT *out) {
    struct mesa_dc *d=mesa_dc_new();
    if (!d) return GPU_ERR_NOMEM;
    struct VkPhysicalDeviceProperties2 p={.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
    struct VkPhysicalDeviceDrmPropertiesEXT drm={.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRM_PROPERTIES_EXT};
    uint32_t i=mesa_dc_in(d,&p,sizeof(p)),dr=mesa_dc_in(d,&drm,sizeof(drm));
    mesa_dc_fix(d,i+offsetof(struct VkPhysicalDeviceProperties2,pNext),dr);
    if (mesa_dc_call(d,"vkGetPhysicalDeviceProperties2",2,(uint64_t[]){pdev,i},2,0)<0) goto oom;
    /* Copy only the scalar DRM property record into an explicit return area;
     * its pNext is initially NULL and not used by the kernel afterwards. */
    uint32_t o=mesa_dc_out(d,sizeof(drm));
    if (mesa_dc_call(d,"memcpy",3,(uint64_t[]){o,dr,sizeof(drm)},3,0)<0) goto oom;
    memset(out,0,sizeof(*out));
    return vks_dc_done(d,false,out,sizeof(*out));
oom:
    mesa_dc_free(d);return GPU_ERR_NOMEM;
}

static int vks_cpu_physical(uint64_t device,bool *cpu) {
    VkPhysicalDeviceProperties props={0};
    struct mesa_dc *d=mesa_dc_new();if (!d) return GPU_ERR_NOMEM;
    uint32_t o=mesa_dc_out(d,sizeof(props));
    if (mesa_dc_call(d,"vkGetPhysicalDeviceProperties",2,(uint64_t[]){device,o},2,0)<0) {
        mesa_dc_free(d);return GPU_ERR_NOMEM;
    }
    int r=vks_dc_done(d,false,&props,sizeof(props));
    *cpu=!r && props.deviceType==VK_PHYSICAL_DEVICE_TYPE_CPU;
    return r;
}

static int vks_pick_physical(uint64_t instance,const struct gpu_device *gpu,uint64_t *physical) {
    struct mesa_dc *d=mesa_dc_new();
    if (!d) return GPU_ERR_NOMEM;
    uint32_t n=0,o=mesa_dc_out(d,4);
    if (mesa_dc_call(d,"vkEnumeratePhysicalDevices",3,(uint64_t[]){instance,o,0},2,0)<0) {mesa_dc_free(d);return GPU_ERR_NOMEM;}
    int r=vks_dc_done(d,true,&n,4);
    if (r) return r;
    if (!n || n>VKS_MAX_PHYSICAL) return GPU_ERR_UNSUPPORTED;
    d=mesa_dc_new();if (!d) return GPU_ERR_NOMEM;
    uint32_t count=mesa_dc_in(d,&n,4),list=mesa_dc_out(d,n*8);
    if (mesa_dc_call(d,"vkEnumeratePhysicalDevices",3,(uint64_t[]){instance,count,list},6,0)<0) {mesa_dc_free(d);return GPU_ERR_NOMEM;}
    uint64_t values[VKS_MAX_PHYSICAL]={0};
    r=vks_dc_done(d,true,values,n*8);
    if (r) return r;
    for (uint32_t j=0;j<n;++j) if (values[j]) {
        if (!gpu) {
            bool cpu=false;
            r=vks_cpu_physical(values[j],&cpu);
            if (r) return r;
            if (cpu) {*physical=values[j];return GPU_OK;}
            continue;
        }
        struct VkPhysicalDeviceDrmPropertiesEXT props;
        r=vks_drm_props(values[j],&props);
        if (r) return r;
        if (vks_drm_match(&props,gpu)) {*physical=values[j];return GPU_OK;}
    }
    return GPU_ERR_UNSUPPORTED;
}
static int vks_pick_family(uint64_t physical,uint32_t *family) {
    struct mesa_dc *d=mesa_dc_new();if (!d) return GPU_ERR_NOMEM;
    uint32_t n=0,o=mesa_dc_out(d,4);
    if (mesa_dc_call(d,"vkGetPhysicalDeviceQueueFamilyProperties",3,(uint64_t[]){physical,o,0},2,0)<0) {mesa_dc_free(d);return GPU_ERR_NOMEM;}
    int r=vks_dc_done(d,false,&n,4);
    if (r) return r;
    if (!n || n>VKS_MAX_FAMILY) return GPU_ERR_UNSUPPORTED;
    d=mesa_dc_new();if (!d) return GPU_ERR_NOMEM;
    uint32_t count=mesa_dc_in(d,&n,4),list=mesa_dc_out(d,n*sizeof(struct VkQueueFamilyProperties));
    if (mesa_dc_call(d,"vkGetPhysicalDeviceQueueFamilyProperties",3,(uint64_t[]){physical,count,list},6,0)<0) {mesa_dc_free(d);return GPU_ERR_NOMEM;}
    struct VkQueueFamilyProperties q[VKS_MAX_FAMILY]={0};
    r=vks_dc_done(d,false,q,n*sizeof(q[0]));
    if (r) return r;
    for (uint32_t i=0;i<n;++i) if (q[i].queueCount && (q[i].queueFlags&VK_QUEUE_GRAPHICS_BIT)) {*family=i;return GPU_OK;}
    return GPU_ERR_UNSUPPORTED;
}

/* Query the physical device from the same pinned host and negotiate only
 * actual enables. Dynamic rendering is enabled on core Vulkan 1.3 devices;
 * no KHR extension or unsupported command is advertised by this feature bit.
 * Robust access does not relax the managed shader/resource admission policy. */
static int vks_query_device_features(uint64_t phys){
    VkPhysicalDeviceProperties props={0};struct mesa_dc *d=mesa_dc_new();if(!d)return GPU_ERR_NOMEM;
    uint32_t o=mesa_dc_out(d,sizeof(props));
    if(mesa_dc_call(d,"vkGetPhysicalDeviceProperties",2,(uint64_t[]){phys,o},2,0)<0){mesa_dc_free(d);return GPU_ERR_NOMEM;}
    int rc=vks_dc_done(d,false,&props,sizeof(props));if(rc)return rc;
    if(props.limits.bufferImageGranularity && !(props.limits.bufferImageGranularity&(props.limits.bufferImageGranularity-1)))
        vk_session.buffer_image_granularity=props.limits.bufferImageGranularity;
    if(props.apiVersion<vk_session.api_version)vk_session.api_version=props.apiVersion;
    if(vk_session.api_version<VK_API_VERSION_1_1)return GPU_ERR_UNSUPPORTED;
    struct VkPhysicalDeviceFeatures2 f={.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
    struct VkPhysicalDeviceDynamicRenderingFeatures dyn={.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DYNAMIC_RENDERING_FEATURES};
    struct VkPhysicalDeviceImageRobustnessFeatures image={.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_ROBUSTNESS_FEATURES};
    bool query_dynamic=vk_session.api_version>=VKS_API_1_3;
    d=mesa_dc_new();if(!d)return GPU_ERR_NOMEM;
    uint32_t fi=mesa_dc_in(d,&f,sizeof(f)),di=0,ii=0;
    if(query_dynamic){di=mesa_dc_in(d,&dyn,sizeof(dyn));ii=mesa_dc_in(d,&image,sizeof(image));
        mesa_dc_fix(d,fi+offsetof(struct VkPhysicalDeviceFeatures2,pNext),di);mesa_dc_fix(d,di+offsetof(struct VkPhysicalDeviceDynamicRenderingFeatures,pNext),ii);}
    if(mesa_dc_call(d,"vkGetPhysicalDeviceFeatures2",2,(uint64_t[]){phys,fi},2,0)<0)goto oom;
    uint32_t fo=mesa_dc_out(d,sizeof(f));
    if(mesa_dc_call(d,"memcpy",3,(uint64_t[]){fo,fi,sizeof(f)},3,0)<0)goto oom;
    if(query_dynamic){uint32_t doff=mesa_dc_out(d,sizeof(dyn));if(mesa_dc_call(d,"memcpy",3,(uint64_t[]){doff,di,sizeof(dyn)},3,0)<0)goto oom;
        uint32_t io=mesa_dc_out(d,sizeof(image));if(mesa_dc_call(d,"memcpy",3,(uint64_t[]){io,ii,sizeof(image)},3,0)<0)goto oom;}
    uint8_t bytes[sizeof(f)+sizeof(dyn)+sizeof(image)]={0};
    rc=vks_dc_done(d,false,bytes,sizeof(f)+(query_dynamic?sizeof(dyn)+sizeof(image):0));if(rc)return rc;
    memcpy(&f,bytes,sizeof(f));if(query_dynamic){memcpy(&dyn,bytes+sizeof(f),sizeof(dyn));memcpy(&image,bytes+sizeof(f)+sizeof(dyn),sizeof(image));}
    vk_session.robust_buffer_access=f.features.robustBufferAccess==1;
    vk_session.indirect_first_instance=f.features.drawIndirectFirstInstance==1;
    vk_session.robust_image_access=query_dynamic&&image.robustImageAccess==1;
    vk_session.dynamic_rendering=query_dynamic&&dyn.dynamicRendering==1;return GPU_OK;
oom:mesa_dc_free(d);return GPU_ERR_NOMEM;
}
/* Native extension negotiation. The extension list stays in the trusted
 * host's call blob; copy just the fixed, bounded name prefixes into the
 * kernel. No host address or unsupported capability is exposed to ring 3. */
static uint32_t vks_external_host_alignment(uint64_t phys){
    const char extension[]="VK_EXT_external_memory_host";
    enum { MAX_EXT=190, CHUNK=32, NAME_BYTES=sizeof(extension) };
    struct mesa_dc *d=mesa_dc_new();if(!d)return 0;
    uint32_t n=0,out=mesa_dc_out(d,4);
    if(mesa_dc_call(d,"vkEnumerateDeviceExtensionProperties",4,(uint64_t[]){phys,0,out,0},4,0)<0){mesa_dc_free(d);return 0;}
    if(vks_dc_done(d,true,&n,4)||!n||n>MAX_EXT)return 0;
    bool found=false;
    for(uint32_t base=0;base<n&&!found;base+=CHUNK){
        uint32_t k=n-base<CHUNK?n-base:CHUNK;
        d=mesa_dc_new();if(!d)return 0;
        uint32_t co=mesa_dc_in(d,&n,4),list=mesa_dc_in(d,NULL,n*sizeof(VkExtensionProperties));
        if(mesa_dc_call(d,"vkEnumerateDeviceExtensionProperties",4,(uint64_t[]){phys,0,co,list},12,0)<0)goto probe_fail;
        uint32_t count=mesa_dc_out(d,4);
        if(mesa_dc_call(d,"memcpy",3,(uint64_t[]){count,co,4},3,0)<0)goto probe_fail;
        for(uint32_t i=0;i<k;i++){
            uint32_t name=mesa_dc_out(d,NAME_BYTES);
            if(mesa_dc_call(d,"memcpy",3,(uint64_t[]){name,list+(base+i)*sizeof(VkExtensionProperties),NAME_BYTES},3,0)<0)goto probe_fail;
        }
        uint8_t raw[4+CHUNK*NAME_BYTES]={0};
        if(vks_dc_done(d,true,raw,4+k*NAME_BYTES))return 0;
        uint32_t returned=0;memcpy(&returned,raw,4);
        if(returned!=n)return 0;
        for(uint32_t i=0;i<k;i++)if(!memcmp(raw+4+i*NAME_BYTES,extension,NAME_BYTES)){found=true;break;}
    }
    if(!found)return 0;
    struct VkPhysicalDeviceExternalBufferInfo bi={.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_BUFFER_INFO,
        .usage=VK_BUFFER_USAGE_TRANSFER_SRC_BIT|VK_BUFFER_USAGE_TRANSFER_DST_BIT,
        .handleType=VK_EXTERNAL_MEMORY_HANDLE_TYPE_HOST_ALLOCATION_BIT_EXT};
    struct VkExternalBufferProperties bp={.sType=VK_STRUCTURE_TYPE_EXTERNAL_BUFFER_PROPERTIES};
    d=mesa_dc_new();if(!d)return 0;
    uint32_t b=mesa_dc_in(d,&bi,sizeof(bi)),p=mesa_dc_in(d,&bp,sizeof(bp));
    if(mesa_dc_call(d,"vkGetPhysicalDeviceExternalBufferProperties",3,(uint64_t[]){phys,b,p},6,0)<0)goto probe_fail;
    uint32_t bo=mesa_dc_out(d,sizeof(bp));
    if(mesa_dc_call(d,"memcpy",3,(uint64_t[]){bo,p,sizeof(bp)},3,0)<0)goto probe_fail;
    if(vks_dc_done(d,false,&bp,sizeof(bp)))return 0;
    if(!(bp.externalMemoryProperties.externalMemoryFeatures&VK_EXTERNAL_MEMORY_FEATURE_IMPORTABLE_BIT)||
       (bp.externalMemoryProperties.externalMemoryFeatures&VK_EXTERNAL_MEMORY_FEATURE_DEDICATED_ONLY_BIT)||
       !(bp.externalMemoryProperties.compatibleHandleTypes&VK_EXTERNAL_MEMORY_HANDLE_TYPE_HOST_ALLOCATION_BIT_EXT))return 0;
    struct VkPhysicalDeviceProperties2 props={.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
    struct VkPhysicalDeviceExternalMemoryHostPropertiesEXT hp={.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_MEMORY_HOST_PROPERTIES_EXT};
    d=mesa_dc_new();if(!d)return 0;
    uint32_t po=mesa_dc_in(d,&props,sizeof(props)),ho=mesa_dc_in(d,&hp,sizeof(hp));
    mesa_dc_fix(d,po+offsetof(struct VkPhysicalDeviceProperties2,pNext),ho);
    if(mesa_dc_call(d,"vkGetPhysicalDeviceProperties2",2,(uint64_t[]){phys,po},2,0)<0)goto probe_fail;
    uint32_t a=mesa_dc_out(d,8);
    if(mesa_dc_call(d,"memcpy",3,(uint64_t[]){a,ho+offsetof(struct VkPhysicalDeviceExternalMemoryHostPropertiesEXT,minImportedHostPointerAlignment),8},3,0)<0)goto probe_fail;
    uint64_t alignment=0;if(vks_dc_done(d,false,&alignment,8))return 0;
    /* The private shared-memory allocator maps page-aligned ranges. More
     * restrictive drivers require an aligned-VMA allocator; fail closed. */
    if(!alignment||alignment>4096||(alignment&(alignment-1)))return 0;
    return (uint32_t)alignment;
probe_fail:
    mesa_dc_free(d);return 0;
}
static int vks_create_device(uint64_t phys,uint32_t family,uint64_t *device) {
    static const char *names[]={"VK_KHR_external_memory_fd","VK_EXT_external_memory_dma_buf",
        "VK_EXT_queue_family_foreign","VK_EXT_physical_device_drm","VK_EXT_external_memory_host"};
    int features=vks_query_device_features(phys);if(features)return features;
    vk_session.host_import_alignment=vk_session.pt.software?vks_external_host_alignment(phys):0;
    if(vk_session.host_import_alignment)LOG_INFO("Vulkan host-coherent staging imports: alignment %u",vk_session.host_import_alignment);
    struct mesa_dc *d=mesa_dc_new();if (!d) return GPU_ERR_NOMEM;
    float prio=1.f;uint64_t strings[4]={0};
    VkPhysicalDeviceFeatures enabled={.robustBufferAccess=vk_session.robust_buffer_access,.drawIndirectFirstInstance=vk_session.indirect_first_instance};
    struct VkPhysicalDeviceDynamicRenderingFeatures dyn={.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DYNAMIC_RENDERING_FEATURES,.dynamicRendering=vk_session.dynamic_rendering};
    VkDeviceQueueCreateInfo q={.sType=VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,.queueFamilyIndex=family,.queueCount=1};
    VkDeviceCreateInfo ci={.sType=VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,.queueCreateInfoCount=1,.enabledExtensionCount=vk_session.pt.software?(vk_session.host_import_alignment?1:0):4};
    uint32_t po=mesa_dc_in(d,&prio,sizeof(prio)),qo=mesa_dc_in(d,&q,sizeof(q)),
        co=mesa_dc_in(d,&ci,sizeof(ci)),so=mesa_dc_in(d,strings,sizeof(strings));
    mesa_dc_fix(d,qo+offsetof(VkDeviceQueueCreateInfo,pQueuePriorities),po);
    mesa_dc_fix(d,co+offsetof(VkDeviceCreateInfo,pQueueCreateInfos),qo);
    uint32_t fo=mesa_dc_in(d,&enabled,sizeof(enabled));mesa_dc_fix(d,co+offsetof(VkDeviceCreateInfo,pEnabledFeatures),fo);
    uint32_t chain=co+offsetof(VkDeviceCreateInfo,pNext);
    if(vk_session.dynamic_rendering){uint32_t off=mesa_dc_in(d,&dyn,sizeof(dyn));mesa_dc_fix(d,chain,off);chain=off+offsetof(struct VkPhysicalDeviceDynamicRenderingFeatures,pNext);}
    if(vk_session.robust_image_access){struct VkPhysicalDeviceImageRobustnessFeatures image={.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_ROBUSTNESS_FEATURES,.robustImageAccess=1};
        uint32_t off=mesa_dc_in(d,&image,sizeof(image));mesa_dc_fix(d,chain,off);}
    if (ci.enabledExtensionCount) mesa_dc_fix(d,co+offsetof(VkDeviceCreateInfo,ppEnabledExtensionNames),so);
    for (uint32_t i=0;i<ci.enabledExtensionCount;++i) {
        const char *extension_name=names[vk_session.pt.software?4:i];
        uint32_t name=mesa_dc_in(d,extension_name,(uint32_t)strlen(extension_name)+1);
        mesa_dc_fix(d,so+8*i,name);
    }
    uint32_t o=mesa_dc_out(d,8);*device=0;
    if (mesa_dc_call(d,"vkCreateDevice",4,(uint64_t[]){phys,co,0,o},10,0)<0) {mesa_dc_free(d);return GPU_ERR_NOMEM;}
    int r=vks_dc_done(d,true,device,8);
    return r?r:*device?GPU_OK:GPU_ERR_UNSUPPORTED;
}

static int vks_create_pool(void) {
    struct vkres *r=&vk_session.r;
    VkCommandPoolCreateInfo pi={.sType=VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
        .flags=VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,.queueFamilyIndex=vk_session.family};
    int e=vks_dc_create("vkCreateCommandPool",r->dev,&pi,sizeof(pi),&r->pool);
    if (e) return e;
    struct mesa_dc *d=mesa_dc_new();if (!d) return GPU_ERR_NOMEM;
    VkCommandBufferAllocateInfo ci={.sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .commandPool=r->pool,.level=VK_COMMAND_BUFFER_LEVEL_PRIMARY,.commandBufferCount=1};
    uint32_t i=mesa_dc_in(d,&ci,sizeof(ci)),o=mesa_dc_out(d,8);
    if (mesa_dc_call(d,"vkAllocateCommandBuffers",3,(uint64_t[]){r->dev,i,o},6,0)<0) {mesa_dc_free(d);return GPU_ERR_NOMEM;}
    e=vks_dc_done(d,true,&r->cmdbuf,8);if (e || !r->cmdbuf) return e?e:GPU_ERR_DRM;
    struct VkFenceCreateInfo fi={.sType=VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    return vks_dc_create("vkCreateFence",r->dev,&fi,sizeof(fi),&vk_session.fence);
}
static int vks_get_queue(void) {
    struct vkres *r=&vk_session.r;
    struct mesa_dc *d=mesa_dc_new();if (!d) return GPU_ERR_NOMEM;
    uint32_t o=mesa_dc_out(d,8);
    if (mesa_dc_call(d,"vkGetDeviceQueue",4,(uint64_t[]){r->dev,vk_session.family,0,o},8,0)<0) {mesa_dc_free(d);return GPU_ERR_NOMEM;}
    int e=vks_dc_done(d,false,&r->queue,8);
    return e?e:r->queue?GPU_OK:GPU_ERR_DRM;
}

/* Device must advertise this exact external linear image usage. */
static int vks_check_export(uint64_t physical,uint32_t w,uint32_t h) {
    struct mesa_dc *d=mesa_dc_new();if (!d) return GPU_ERR_NOMEM;
    struct VkPhysicalDeviceExternalImageFormatInfo ex={.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_IMAGE_FORMAT_INFO,
        .handleType=VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT};
    struct VkPhysicalDeviceImageFormatInfo2 in={.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_FORMAT_INFO_2,
        .format=VK_FORMAT_B8G8R8A8_UNORM,.type=VK_IMAGE_TYPE_2D,.tiling=VK_IMAGE_TILING_LINEAR,
        .usage=VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT|VK_IMAGE_USAGE_TRANSFER_DST_BIT};
    struct VkExternalImageFormatProperties ext={.sType=VK_STRUCTURE_TYPE_EXTERNAL_IMAGE_FORMAT_PROPERTIES};
    struct VkImageFormatProperties2 props={.sType=VK_STRUCTURE_TYPE_IMAGE_FORMAT_PROPERTIES_2};
    uint32_t eo=mesa_dc_in(d,&ex,sizeof(ex)),io=mesa_dc_in(d,&in,sizeof(in)),
        xo=mesa_dc_in(d,&ext,sizeof(ext)),po=mesa_dc_in(d,&props,sizeof(props));
    mesa_dc_fix(d,io+offsetof(struct VkPhysicalDeviceImageFormatInfo2,pNext),eo);
    mesa_dc_fix(d,po+offsetof(struct VkImageFormatProperties2,pNext),xo);
    if (mesa_dc_call(d,"vkGetPhysicalDeviceImageFormatProperties2",3,(uint64_t[]){physical,io,po},6,0)<0) goto oom;
    /* Preserve VkResult before the two trusted memcpy calls; the first
     * return belongs to vkGetPhysicalDeviceImageFormatProperties2. */
    uint32_t a=mesa_dc_out(d,sizeof(props));
    if (mesa_dc_call(d,"memcpy",3,(uint64_t[]){a,po,sizeof(props)},3,0)<0) goto oom;
    uint32_t b=mesa_dc_out(d,sizeof(ext));
    if (mesa_dc_call(d,"memcpy",3,(uint64_t[]){b,xo,sizeof(ext)},3,0)<0) goto oom;
    uint8_t bytes[sizeof(props)+sizeof(ext)]={0};
    int r=vks_dc_done(d,true,bytes,sizeof(bytes));if (r) return r;
    memcpy(&props,bytes,sizeof(props));memcpy(&ext,bytes+sizeof(props),sizeof(ext));
    const VkImageFormatProperties *p=&props.imageFormatProperties;
    const VkExternalMemoryProperties *e=&ext.externalMemoryProperties;
    return (p->maxExtent.width>=w && p->maxExtent.height>=h && p->maxExtent.depth &&
        p->maxMipLevels && p->maxArrayLayers && (p->sampleCounts&VK_SAMPLE_COUNT_1_BIT) &&
        (e->externalMemoryFeatures&VK_EXTERNAL_MEMORY_FEATURE_EXPORTABLE_BIT) &&
        (e->compatibleHandleTypes&VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT))?GPU_OK:GPU_ERR_UNSUPPORTED;
oom:
    mesa_dc_free(d);return GPU_ERR_NOMEM;
}
static int vks_get_memprops(VkPhysicalDeviceMemoryProperties *p) {
    struct mesa_dc *d=mesa_dc_new();if (!d) return GPU_ERR_NOMEM;
    uint32_t o=mesa_dc_out(d,sizeof(*p));
    if (mesa_dc_call(d,"vkGetPhysicalDeviceMemoryProperties",2,(uint64_t[]){vk_session.r.pdev,o},2,0)<0) {mesa_dc_free(d);return GPU_ERR_NOMEM;}
    memset(p,0,sizeof(*p));
    int r=vks_dc_done(d,false,p,sizeof(*p));
    return r?r:p->memoryTypeCount && p->memoryTypeCount<=32?GPU_OK:GPU_ERR_DRM;
}

#include "gpu_vk_software.inc"
#include "gpu_vk_shader_objects.inc"

static struct gpu_vk_session_view vks_locked_view(void) {
    return (struct gpu_vk_session_view){.client=vk_session.v.cl,.owner=vk_session.owner,.session=vk_session.token,
        .epoch=vk_session.epoch,.family=vk_session.family,.physical=vk_session.r.pdev,.software=vk_session.pt.software,
        .device=vk_session.r.dev,.queue=vk_session.r.queue,.api_version=vk_session.api_version,
        .robust_buffer_access=vk_session.robust_buffer_access,.dynamic_rendering=vk_session.dynamic_rendering,.robust_image_access=vk_session.robust_image_access,.indirect_first_instance=vk_session.indirect_first_instance,
        .host_import_alignment=vk_session.host_import_alignment,.buffer_image_granularity=vk_session.buffer_image_granularity};
}
#include "gpu_vk_public_layout.inc"

/* Graphics submissions are one-shot and always wait a driver fence. Sets
 * retained during recording remain immutable until completion or teardown. */
static void vks_sets_release_locked(void) {
    struct gpu_vk_session_view view=vks_locked_view();
    while(vk_session.retained_count) {
        int64_t id=vk_session.retained_sets[--vk_session.retained_count];
        gpu_vk_descriptor_set_unref_locked(&view,id);
    }
    vk_session.bound_set=0;
}

static int vk_session_destroy_locked(void) {
    int r=gpu_present_lease_close(&vk_session.pt);
    bool host=vk_session.epoch && mesa_ready() && vk_session.epoch==mesa_epoch_get() && !vk_session.poisoned;
    if (vk_session.token && !gpu_vk_transfer_drop(vk_session.owner,vk_session.token,host)) host=false;
    vks_sets_release_locked();
    struct gpu_vk_session_view view=vks_locked_view();
    for(unsigned i=0;i<RMI_VK_PIPELINE_MAX_VARIANTS;++i) {
        struct vks_pipeline_variant *p=&vk_session.variants[i];
        if(host && p->pipeline && vks_dc_simple("vkDestroyPipeline",3,(uint64_t[]){view.device,p->pipeline,0},false)) host=false;
        if(host && p->layout && vks_dc_simple("vkDestroyPipelineLayout",3,(uint64_t[]){view.device,p->layout,0},false)) host=false;
        if(p->descriptor_layout)gpu_vk_descriptor_layout_unref_locked(&view,p->descriptor_layout);
    }
    if(vk_session.token && !vks_public_layout_drop_locked(&view,host))host=false;
    if(vk_session.token && !gpu_vk_descriptors_drop(vk_session.owner,vk_session.token,host))host=false;
    if (vk_session.token && !gpu_vk_resources_drop(vk_session.owner,vk_session.token,host)) host=false;
    if (vk_session.token && host && !vks_shader_drop_locked()) host=false;
    if (gpu_vk_buffers_drop && vk_session.token && !gpu_vk_buffers_drop(vk_session.owner,vk_session.token,host))
        host=false;
    if (vk_session.poisoned) host=false;
    if (host) {
        struct vkres *v=&vk_session.r;
        if (vk_session.readback.buffer && vks_sw_drop(v->dev)) host=false;
        if (host && vk_session.fence && vks_dc_simple("vkDestroyFence",3,(uint64_t[]){v->dev,vk_session.fence,0},false)) host=false;
        for (int i=0;i<VKS_OFFSCREEN && host;++i) {
            struct vks_owned_image *o=&vk_session.off[i];
            if (o->view && vks_dc_simple("vkDestroyImageView",3,(uint64_t[]){v->dev,o->view,0},false)) host=false;
            if (host && o->image && vks_dc_simple("vkDestroyImage",3,(uint64_t[]){v->dev,o->image,0},false)) host=false;
            if (host && o->memory && vks_dc_simple("vkFreeMemory",3,(uint64_t[]){v->dev,o->memory,0},false)) host=false;
        }
        /* Command pool can contain references to these images but commands
         * are not pending (successful submit always waited its fence). */
        if (host) {
            vkz_destroy(&vk_session.v,v->dev,&vk_session.images);
            vk_destroy(&vk_session.v,v);
            if (vk_session.v.err[0]) host=false;
        }
    }
    if (vk_session.epoch && !host) {
        mesa_retire_pinned_host();
        if (!r) r=GPU_ERR_DRM;
    }
    if (vk_session.v.cl>=0) gpu_client_close(vk_session.v.cl);
    if (vk_session.epoch) mesa_unpin_host();
    memset(&vk_session,0,sizeof(vk_session));vk_session.v.cl=-1;
    return r;
}
static int vk_session_fail(int rc) {
    vk_session.poisoned=true;
    (void)vk_session_destroy_locked();
    return rc?rc:GPU_ERR_DRM;
}
static void vk_session_watch(void *arg) {
    int64_t serial=(int64_t)(uintptr_t)arg;
    for (;;) {
        scheduler_sleep_ms(500);vk_session_lock();
        bool done=vk_session.token!=serial;
        if (!done && !vk_session_live()) {vk_session_fail(GPU_ERR_STATE);done=true;}
        vk_session_unlock();if (done) return;
    }
}

void gpu_vk_scanout_drop(int owner) {
    vk_session_lock();
    if (vk_session.token && (!owner || vk_session.owner==owner)) (void)vk_session_destroy_locked();
    vk_session_unlock();
}

int gpu_vk_session_enter(int owner,int64_t token,struct gpu_vk_session_view *out) {
    if (!out || owner<=0 || token<=0) return GPU_ERR_PARAM;
    vk_session_lock();
    if (owner!=vk_session.owner || token!=vk_session.token || !token) {vk_session_unlock();return GPU_ERR_STATE;}
    if (!vk_session_live()) {vk_session_fail(GPU_ERR_STATE);vk_session_unlock();return GPU_ERR_STATE;}
    *out=vks_locked_view();
    return GPU_OK;
}
void gpu_vk_session_poison(void) { vk_session.poisoned=true; } /* trusted, locked */
void gpu_vk_session_leave(void) {
    if (vk_session.poisoned && vk_session.token) (void)vk_session_destroy_locked();
    vk_session_unlock();
}
static int vks_enter(int owner,int64_t token) {
    struct gpu_vk_session_view ignore;
    return gpu_vk_session_enter(owner,token,&ignore);
}

int gpu_vk_surface_open(int owner,int dev,int mon,int64_t *session,int *w,int *h) {
    bool sw=dev==-1 && mon==-1;
    if (owner<=0 || (!sw && (dev<0 || mon<0)) || !session || !w || !h) return GPU_ERR_PARAM;
    vk_session_lock();
    if (vk_session.token) {vk_session_unlock();return GPU_ERR_BUSY;}
    memset(&vk_session,0,sizeof(vk_session));vk_session.v.cl=-1;vk_session.owner=owner;vk_session.v.timeout_ms=VKS_FD_TIMEOUT;
    int rc=gpu_present_lease_open(&vk_session.pt,dev,mon);
    if (rc) goto fail;
    if ((rc=mesa_start()) || !mesa_pin_host(&vk_session.epoch)) {rc=GPU_ERR_UNSUPPORTED;goto fail;}
    struct mesa_card_ctx mc={0};
    if (!sw && (!mesa_card_context(&mc) || mc.dev_idx!=dev)) {rc=GPU_ERR_UNSUPPORTED;goto fail;}
    vk_session.v.cl=gpu_client_open_exclusive_api(vk_session.pt.dev_idx,GPU_API_VULKAN);
    if (vk_session.v.cl<0) {rc=vk_session.v.cl;goto fail;}
    struct gpu_device *gpu=sw?NULL:gpu_get_device(dev);
    if (!sw && !gpu) {rc=GPU_ERR_NODEV;goto fail;}
    struct vkres *v=&vk_session.r;
    if ((rc=vks_dc_instance(&v->instance)) ||
        (rc=vks_pick_physical(v->instance,gpu,&v->pdev)) ||
        (rc=vks_pick_family(v->pdev,&vk_session.family)) ||
        (!sw && (rc=vks_check_export(v->pdev,vk_session.pt.fb_w,vk_session.pt.fb_h))) ||
        (rc=vks_create_device(v->pdev,vk_session.family,&v->dev)) ||
        (rc=vks_get_queue()) || (rc=vks_create_pool())) goto fail;
    VkPhysicalDeviceMemoryProperties mem;
    if ((rc=vks_get_memprops(&mem))) goto fail;
    uint8_t pack[GPU_BATCH_PAYLOAD];
    vk_session.images.copy=true; /* request TRANSFER_DST usage; a clear writes directly into the scanout BO */
    if (sw) {
        if ((rc=vks_sw_images(pack,sizeof(pack),&mem))) goto fail;
    } else if (vkz_images(&vk_session.v,pack,sizeof(pack),&mc,v->dev,&mem,&vk_session.pt,&vk_session.images)) {
        rc=GPU_ERR_UNSUPPORTED;goto fail;
    }
    vk_session.images.n=VKZ_BUFS;
    vk_session.current=VKZ_BUFS-1;
    vk_session.token=vk_token();
    if (!vk_session.token || !task_create_ex("vk-surface-watch",vk_session_watch,
        (void *)(uintptr_t)vk_session.token,PRIO_DEFAULT,-1,64*1024)) {rc=GPU_ERR_NOMEM;goto fail;}
    *session=vk_session.token;*w=(int)vk_session.pt.fb_w;*h=(int)vk_session.pt.fb_h;
    gpu_vk_session_leave();return GPU_OK;
fail:
    /* Partially initialized Vulkan state or an ambiguous host response is
     * discarded rather than interpreting any untrusted/partial handle. */
    vk_session.poisoned=vk_session.v.cl>=0;
    (void)vk_session_destroy_locked();vk_session_unlock();return rc;
}

static int vks_record_barrier(uint64_t image,uint32_t old,uint32_t srcfamily,uint32_t dstfamily,
    uint32_t srcaccess,uint32_t dstaccess,uint32_t srcstage,uint32_t dststage) {
    struct VkImageMemoryBarrier bar={.sType=VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,.srcAccessMask=srcaccess,
        .dstAccessMask=dstaccess,.oldLayout=old,.newLayout=VK_IMAGE_LAYOUT_GENERAL,
        .srcQueueFamilyIndex=srcfamily,.dstQueueFamilyIndex=dstfamily,.image=image,
        .subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1}};
    struct mesa_dc *d=mesa_dc_new();if (!d) return GPU_ERR_NOMEM;
    uint32_t o=mesa_dc_in(d,&bar,sizeof(bar));
    if (mesa_dc_call(d,"vkCmdPipelineBarrier",10,(uint64_t[]){vk_session.r.cmdbuf,srcstage,dststage,0,0,0,0,0,1,o},1u<<9,0)<0) {mesa_dc_free(d);return GPU_ERR_NOMEM;}
    return vks_dc_done(d,false,NULL,0);
}
static int vks_barrier_in(uint64_t image,bool foreign,bool init) {
    return vks_record_barrier(image,(foreign||init)?VK_IMAGE_LAYOUT_GENERAL:VK_IMAGE_LAYOUT_UNDEFINED,
        foreign?VKS_FOREIGN:VK_QUEUE_FAMILY_IGNORED,foreign?vk_session.family:VK_QUEUE_FAMILY_IGNORED,
        init&&!foreign?VK_ACCESS_MEMORY_WRITE_BIT:0,VK_ACCESS_MEMORY_READ_BIT|VK_ACCESS_MEMORY_WRITE_BIT,
        init&&!foreign?VK_PIPELINE_STAGE_ALL_COMMANDS_BIT:VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
}

static int vks_acquire_locked(int64_t *image,int *index) {
    int rc=GPU_ERR_STATE;
    if (vk_session.phase==VKS_FREE) {
        int i=-1;
        for (int j=1;j<=vk_session.images.n;++j) {
            int k=(vk_session.current+j)%vk_session.images.n;
            if (vk_session.pt.software || vk_session.pt.lease_front!=vk_session.pt.zc_fb[vk_session.images.slot[k]]) {i=k;break;}
        }
        if (i>=0) {
            int64_t next=vk_token();
            if (!next) rc=GPU_ERR_OVERFLOW;
            else if (vk_session.pt.software || !(rc=gpu_present_zc_acquire(&vk_session.pt,vk_session.images.slot[i]))) {
                rc=GPU_OK;vk_session.image_token=next;vk_session.current=i;vk_session.target_filled=false;
                vk_session.phase=VKS_ACQUIRED;*image=next;*index=i;
            } else vk_session_fail(rc);
        }
    }
    return rc;
}
int gpu_vk_surface_acquire(int owner,int64_t token,int64_t *image,int *index) {
    if(!image||!index)return GPU_ERR_PARAM;
    int rc=vks_enter(owner,token);if(rc)return rc;
    rc=vks_acquire_locked(image,index);gpu_vk_session_leave();return rc;
}

int gpu_vk_upload_target_locked(int owner,int64_t session,int64_t image_token,struct gpu_vk_upload_target *out) {
    if (!out || owner<=0 || session<=0 || image_token<=0) return GPU_ERR_PARAM;
    if (vk_session.pt.software) return GPU_ERR_UNSUPPORTED;
    if (owner!=vk_session.owner || session!=vk_session.token || image_token!=vk_session.image_token ||
        vk_session.phase!=VKS_ACQUIRED || !vk_session_live()) return GPU_ERR_STATE;
    int i=vk_session.current;
    *out=(struct gpu_vk_upload_target){.image=vk_session.images.image[i],
        .width=vk_session.pt.fb_w,.height=vk_session.pt.fb_h,
        .old_layout=vk_session.foreign[i]?VK_IMAGE_LAYOUT_GENERAL:VK_IMAGE_LAYOUT_UNDEFINED,
        .old_family=vk_session.foreign[i]?VKS_FOREIGN:VK_QUEUE_FAMILY_IGNORED,.queue_family=vk_session.family};
    return GPU_OK;
}
int gpu_vk_upload_target_complete_locked(int64_t image_token) {
    if (image_token<=0 || image_token!=vk_session.image_token || vk_session.phase!=VKS_ACQUIRED ||
        !vk_session_live()) return GPU_ERR_STATE;
    vk_session.target_filled=true;vk_session.foreign[vk_session.current]=true;
    vk_session.phase=VKS_GPU_READY;vk_session.cmd_token=0;return GPU_OK;
}

int gpu_vk_image_create(int owner,int64_t token,int64_t *image) {
    if (!image) return GPU_ERR_PARAM;
    int rc=vks_enter(owner,token);if (rc) return rc;
    if (vk_session.phase!=VKS_FREE) {gpu_vk_session_leave();return GPU_ERR_STATE;}
    rc=GPU_ERR_NOMEM;
    for (int i=0;i<VKS_OFFSCREEN;++i) {
        struct vks_owned_image *o=&vk_session.off[i];
        if (o->token) continue;
        int64_t t=vk_token();if (!t) {rc=GPU_ERR_OVERFLOW;break;}
        VkPhysicalDeviceMemoryProperties mp;
        if ((rc=vks_get_memprops(&mp))) {vk_session_fail(rc);break;}
        uint8_t pack[GPU_BATCH_PAYLOAD];
        if (vk_make_image(&vk_session.v,pack,sizeof(pack),vk_session.r.dev,&mp,vk_session.pt.fb_w,vk_session.pt.fb_h,
            VK_FORMAT_B8G8R8A8_UNORM,VK_IMAGE_USAGE_TRANSFER_SRC_BIT|VK_IMAGE_USAGE_TRANSFER_DST_BIT|VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT,
            VK_IMAGE_ASPECT_COLOR_BIT,&o->image,&o->memory,&o->view)) {rc=vk_session_fail(GPU_ERR_DRM);break;}
        o->token=t;*image=t;rc=GPU_OK;break;
    }
    gpu_vk_session_leave();return rc;
}

int gpu_vk_cmd_begin(int owner,int64_t token,int64_t *cmd) {
    if (!cmd) return GPU_ERR_PARAM;
    int rc=vks_enter(owner,token);if (rc) return rc;
    if (vk_session.phase!=VKS_ACQUIRED) {gpu_vk_session_leave();return GPU_ERR_STATE;}
    int64_t t=vk_token();if (!t) {gpu_vk_session_leave();return GPU_ERR_OVERFLOW;}
    if ((rc=vks_dc_simple("vkResetCommandBuffer",2,(uint64_t[]){vk_session.r.cmdbuf,0},true))) goto fail;
    struct VkCommandBufferBeginInfo begin={.sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,.flags=VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
    struct mesa_dc *d=mesa_dc_new();if (!d) {rc=GPU_ERR_NOMEM;goto fail;}
    uint32_t o=mesa_dc_in(d,&begin,sizeof(begin));
    if (mesa_dc_call(d,"vkBeginCommandBuffer",2,(uint64_t[]){vk_session.r.cmdbuf,o},2,0)<0) {mesa_dc_free(d);rc=GPU_ERR_NOMEM;goto fail;}
    if ((rc=vks_dc_done(d,true,NULL,0))) goto fail;
    int i=vk_session.current;
    if ((rc=vks_barrier_in(vk_session.images.image[i],!vk_session.pt.software && vk_session.foreign[i],vk_session.foreign[i]))) goto fail;
    vk_session.phase=VKS_RECORDING;vk_session.vertices=0;vk_session.index_count=0;vk_session.cmd_token=t;*cmd=t;
    gpu_vk_session_leave();return GPU_OK;
fail:
    vk_session_fail(rc);gpu_vk_session_leave();return rc;
}

/* Return only admitted images from this session: a swapchain acquisition
 * token is short-lived, offscreen tokens survive until surface close. */
static uint64_t vks_find_image(int64_t token,struct vks_owned_image **off) {
    *off=NULL;
    if (token<=0) return 0;
    if (token==vk_session.image_token || (vk_session.wsi_swapchain&&vk_session.image_token&&token==vk_session.wsi_images[vk_session.current])) return vk_session.images.image[vk_session.current];
    for (int i=0;i<VKS_OFFSCREEN;++i)
        if (vk_session.off[i].token==token) {*off=&vk_session.off[i];return (*off)->image;}
    return 0;
}
static bool vks_recording(int64_t cmd) { return cmd>0 && cmd==vk_session.cmd_token && vk_session.phase==VKS_RECORDING; }
static int vks_off_barrier(struct vks_owned_image *o,uint64_t image) {
    if (!o) return vks_barrier_in(image,false,true);
    int rc=vks_barrier_in(image,false,o->initialized);
    if (!rc) o->initialized=true;
    return rc;
}

int gpu_vk_cmd_clear(int owner,int64_t token,int64_t cmd,int64_t image,uint32_t rgba) {
    int rc=vks_enter(owner,token);if (rc) return rc;
    struct vks_owned_image *off=NULL;uint64_t im=vks_find_image(image,&off);
    if (!vks_recording(cmd) || !im) {gpu_vk_session_leave();return GPU_ERR_STATE;}
    if ((rc=vks_off_barrier(off,im))) goto fail;
    /* VkClearColorValue is a four-element 32-bit union. Here float RGBA in
     * normalized format, copied into the trusted command-call payload. */
    float color[4]={(float)(rgba>>24)/255.f,(float)((rgba>>16)&255)/255.f,
        (float)((rgba>>8)&255)/255.f,(float)(rgba&255)/255.f};
    struct VkImageSubresourceRange range={VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1};
    struct mesa_dc *d=mesa_dc_new();if (!d) {rc=GPU_ERR_NOMEM;goto fail;}
    uint32_t co=mesa_dc_in(d,color,sizeof(color)),ro=mesa_dc_in(d,&range,sizeof(range));
    if (mesa_dc_call(d,"vkCmdClearColorImage",6,(uint64_t[]){vk_session.r.cmdbuf,im,VK_IMAGE_LAYOUT_GENERAL,co,1,ro},40,0)<0) {mesa_dc_free(d);rc=GPU_ERR_NOMEM;goto fail;}
    if ((rc=vks_dc_done(d,false,NULL,0))) goto fail;
    if (off) off->filled=true;else vk_session.target_filled=true;
    gpu_vk_session_leave();return GPU_OK;
fail:
    vk_session_fail(rc);gpu_vk_session_leave();return rc;
}

int gpu_vk_cmd_copy(int owner,int64_t token,int64_t cmd,int64_t source,int64_t target) {
    int rc=vks_enter(owner,token);if (rc) return rc;
    struct vks_owned_image *so=NULL,*to=NULL;uint64_t src=vks_find_image(source,&so),dst=vks_find_image(target,&to);
    /* Scanout allocation is TRANSFER_DST only, so reject reading from it. */
    if (!vks_recording(cmd) || !src || !dst || src==dst || !so || !so->filled) {gpu_vk_session_leave();return GPU_ERR_STATE;}
    if ((rc=vks_off_barrier(so,src)) || (rc=vks_off_barrier(to,dst))) goto fail;
    VkImageCopy copy={.srcSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1},
        .dstSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1},.extent={vk_session.pt.fb_w,vk_session.pt.fb_h,1}};
    struct mesa_dc *d=mesa_dc_new();if (!d) {rc=GPU_ERR_NOMEM;goto fail;}
    uint32_t o=mesa_dc_in(d,&copy,sizeof(copy));
    if (mesa_dc_call(d,"vkCmdCopyImage",7,(uint64_t[]){vk_session.r.cmdbuf,src,VK_IMAGE_LAYOUT_GENERAL,dst,VK_IMAGE_LAYOUT_GENERAL,1,o},1u<<6,0)<0) {mesa_dc_free(d);rc=GPU_ERR_NOMEM;goto fail;}
    if ((rc=vks_dc_done(d,false,NULL,0))) goto fail;
    if (to) to->filled=true;else vk_session.target_filled=true;
    gpu_vk_session_leave();return GPU_OK;
fail:
    vk_session_fail(rc);gpu_vk_session_leave();return rc;
}

#include "gpu_vk_graphics.inc"

int gpu_vk_cmd_end(int owner,int64_t token,int64_t cmd) {
    int rc=vks_enter(owner,token);if (rc) return rc;
    if (!vks_recording(cmd) || !vk_session.target_filled) {gpu_vk_session_leave();return GPU_ERR_STATE;}
    if (vk_session.pt.software) {
        rc=vks_record_barrier(vk_session.images.image[vk_session.current],VK_IMAGE_LAYOUT_GENERAL,
            VK_QUEUE_FAMILY_IGNORED,VK_QUEUE_FAMILY_IGNORED,VK_ACCESS_MEMORY_WRITE_BIT,VK_ACCESS_TRANSFER_READ_BIT,
            VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT);
        if (!rc) rc=vks_sw_record_copy();
    } else rc=vks_record_barrier(vk_session.images.image[vk_session.current],VK_IMAGE_LAYOUT_GENERAL,
        vk_session.family,VKS_FOREIGN,VK_ACCESS_MEMORY_WRITE_BIT,0,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT);
    if (!rc) rc=vks_dc_simple("vkEndCommandBuffer",1,&vk_session.r.cmdbuf,true);
    if (rc) vk_session_fail(rc);else vk_session.phase=VKS_EXECUTABLE;
    gpu_vk_session_leave();return rc;
}

int gpu_vk_queue_submit(int owner,int64_t token,int64_t cmd) {
    int rc=vks_enter(owner,token);if (rc) return rc;
    if (vk_session.phase!=VKS_EXECUTABLE || cmd!=vk_session.cmd_token) {gpu_vk_session_leave();return GPU_ERR_STATE;}
    struct mesa_dc *d=mesa_dc_new();if (!d) {rc=GPU_ERR_NOMEM;goto fail;}
    uint32_t f=mesa_dc_in(d,&vk_session.fence,8);
    if (mesa_dc_call(d,"vkResetFences",3,(uint64_t[]){vk_session.r.dev,1,f},4,0)<0) {mesa_dc_free(d);rc=GPU_ERR_NOMEM;goto fail;}
    if ((rc=vks_dc_done(d,true,NULL,0))) goto fail;
    d=mesa_dc_new();if (!d) {rc=GPU_ERR_NOMEM;goto fail;}
    VkSubmitInfo si={.sType=VK_STRUCTURE_TYPE_SUBMIT_INFO,.commandBufferCount=1};
    uint32_t co=mesa_dc_in(d,&vk_session.r.cmdbuf,8),io=mesa_dc_in(d,&si,sizeof(si));
    mesa_dc_fix(d,io+offsetof(VkSubmitInfo,pCommandBuffers),co);
    if (mesa_dc_call(d,"vkQueueSubmit",4,(uint64_t[]){vk_session.r.queue,1,io,vk_session.fence},4,0)<0) {mesa_dc_free(d);rc=GPU_ERR_NOMEM;goto fail;}
    if ((rc=vks_dc_done(d,true,NULL,0))) goto fail;
    if (vk_session.pt.software) {
        if ((rc=vks_sw_wait_fence(vk_session.r.dev,vk_session.fence))) goto fail;
    } else {
        d=mesa_dc_new();if (!d) {rc=GPU_ERR_NOMEM;goto fail;}
        f=mesa_dc_in(d,&vk_session.fence,8);
        if (mesa_dc_call(d,"vkWaitForFences",5,(uint64_t[]){vk_session.r.dev,1,f,1,VKS_MAX_WAIT_NS},4,0)<0) {
            mesa_dc_free(d);rc=GPU_ERR_NOMEM;goto fail;
        }
        if ((rc=vks_dc_done(d,true,NULL,0))) goto fail;
    }
    vks_sets_release_locked();
    vk_session.phase=VKS_GPU_READY;vk_session.foreign[vk_session.current]=true;vk_session.cmd_token=0;
    gpu_vk_session_leave();return GPU_OK;
fail:
    vk_session_fail(rc);gpu_vk_session_leave();return rc;
}

static int vks_present_locked(int64_t image,int64_t *serial) {
    if(vk_session.phase!=VKS_GPU_READY||image!=vk_session.image_token||vk_session.serial==INT64_MAX)return GPU_ERR_STATE;
    int rc=vk_session.pt.software?vks_sw_show():gpu_present_zc_show(&vk_session.pt,vk_session.images.slot[vk_session.current]);
    if (rc) vk_session_fail(rc);
    else {vk_session.phase=VKS_FREE;vk_session.image_token=0;*serial=++vk_session.serial;}
    return rc;
}
int gpu_vk_surface_present(int owner,int64_t token,int64_t image,int64_t *serial) {
    if(!serial)return GPU_ERR_PARAM;
    int rc=vks_enter(owner,token);if(rc)return rc;
    rc=vks_present_locked(image,serial);gpu_vk_session_leave();return rc;
}
int gpu_vk_surface_wait(int owner,int64_t token,int64_t serial) {
    if (serial<=0) return GPU_ERR_PARAM;
    int rc=vks_enter(owner,token);if (rc) return rc;
    rc=serial<=vk_session.serial?GPU_OK:GPU_ERR_BUSY;
    gpu_vk_session_leave();return rc;
}
int gpu_vk_surface_close(int owner,int64_t token) {
    int rc=vks_enter(owner,token);if (rc) return rc;
    rc=vk_session_destroy_locked();vk_session_unlock();return rc;
}

#include "gpu_vk_wsi.inc"
