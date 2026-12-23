/* SPDX-License-Identifier: MIT */
/* Included by gpu_vk_resources.c; image/buffer/memory tables share the same
 * guarded session, allocation budgets, native result handling and token serial. */
#define VRES_IMAGES 64u
#define VRES_VIEWS 128u
struct vres_image {
    int owner;int64_t session,token,memory;uint64_t device,native,offset;
    struct gpu_vk_image_spec spec;
    struct gpu_vk_resource_requirements req;
    uint32_t refs,layout;
};
struct vres_view {
    int owner;int64_t session,token,image;uint64_t device,native;uint32_t refs;
    struct gpu_vk_image_view_spec spec;
};
static struct vres_image images[VRES_IMAGES];
static struct vres_view views[VRES_VIEWS];
static struct vres_image *find_image(const struct gpu_vk_session_view *v,int64_t t) {
    for(unsigned i=0;t>0&&i<VRES_IMAGES;i++){struct vres_image *x=&images[i];
        if(x->token==t&&x->owner==v->owner&&x->session==v->session&&x->device==v->device)return x;}
    return NULL;
}
static struct vres_view *find_view(const struct gpu_vk_session_view *v,int64_t t) {
    for(unsigned i=0;t>0&&i<VRES_VIEWS;i++){struct vres_view *x=&views[i];
        if(x->token==t&&x->owner==v->owner&&x->session==v->session&&x->device==v->device)return x;}
    return NULL;
}
static unsigned texel_bytes(uint32_t f) {
    switch(f){
    case VK_FORMAT_R8_UNORM:return 1;
    case VK_FORMAT_R16_SFLOAT:case VK_FORMAT_D16_UNORM:return 2;
    case VK_FORMAT_R8G8B8A8_UNORM:case VK_FORMAT_R8G8B8A8_SRGB:case VK_FORMAT_B8G8R8A8_SRGB:
    case VK_FORMAT_B8G8R8A8_UNORM:case VK_FORMAT_D32_SFLOAT:case VK_FORMAT_R32_SFLOAT:case VK_FORMAT_R32_UINT:return 4;
    case VK_FORMAT_R16G16B16A16_SFLOAT:case VK_FORMAT_R32G32_SFLOAT:return 8;
    case VK_FORMAT_R32G32B32A32_SFLOAT:return 16;
    default:return 0;
    }
}
static uint32_t aspect(uint32_t fmt) {
    return fmt==VK_FORMAT_D32_SFLOAT||fmt==VK_FORMAT_D16_UNORM?VK_IMAGE_ASPECT_DEPTH_BIT:VK_IMAGE_ASPECT_COLOR_BIT;
}
static int validate_image(const struct gpu_vk_image_spec *i){
    if(!i||!i->w||!i->h||i->w>16384||i->h>16384||!i->levels||!i->layers||i->layers>2048)return RMI_ERR_INVAL;
    unsigned bytes=texel_bytes(i->format);if(!bytes)return RMI_ERR_NOIMPL;
    uint32_t allowed=VK_IMAGE_USAGE_TRANSFER_SRC_BIT|VK_IMAGE_USAGE_TRANSFER_DST_BIT|VK_IMAGE_USAGE_SAMPLED_BIT|
        (aspect(i->format)==VK_IMAGE_ASPECT_DEPTH_BIT?VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT:VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT);
    if(!i->usage||(i->usage&~allowed))return RMI_ERR_NOIMPL;
    unsigned max=1;for(unsigned n=i->w>i->h?i->w:i->h;n>1;n>>=1)max++;
    if(i->levels>max)return RMI_ERR_INVAL;
    uint64_t total=0;uint32_t w=i->w,h=i->h;
    for(unsigned l=0;l<i->levels;l++){
        uint64_t size=(uint64_t)w*h*i->layers*bytes;
        if(size>GPU_VK_RESOURCE_MAX-total)return RMI_ERR_TOOBIG;
        total+=size;w=w>1?w/2:1;h=h>1?h/2:1;
    }
    return RMI_OK;
}
#include "gpu_vk_format_queries.inc"
int gpu_vk_resource_create_image(int owner,int64_t session,const struct gpu_vk_image_spec *i,int64_t *token){
    if(!token)return RMI_ERR_INVAL;int r=validate_image(i);if(r)return r;
    struct gpu_vk_session_view v;r=enter(owner,session,&v);if(r)return r;
    struct vres_image *slot=NULL;for(unsigned n=0;n<VRES_IMAGES;n++)if(!images[n].token){slot=&images[n];break;}
    if(!slot||serial==INT64_MAX)return leave(RMI_ERR_NOSPACE,false);
    bool uncertain=false;
    VkImageFormatProperties caps={0};
    struct mesa_dc *d=mesa_dc_new();if(!d)return leave(RMI_ERR_NOMEM,false);
    uint32_t o=mesa_dc_out(d,sizeof(caps));
    if(mesa_dc_call(d,"vkGetPhysicalDeviceImageFormatProperties",7,(uint64_t[]){v.physical,i->format,VK_IMAGE_TYPE_2D,VK_IMAGE_TILING_OPTIMAL,i->usage,0,o},1u<<6,0)<0){mesa_dc_free(d);return leave(RMI_ERR_NOMEM,false);}
    r=run(d,true,&caps,sizeof(caps),&uncertain);if(r)return leave(r,uncertain);
    if(i->w>caps.maxExtent.width || i->h>caps.maxExtent.height || i->levels>caps.maxMipLevels ||
        i->layers>caps.maxArrayLayers || !(caps.sampleCounts&VK_SAMPLE_COUNT_1_BIT))return leave(RMI_ERR_NOIMPL,false);
    VkImageCreateInfo ci={.sType=VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,.imageType=VK_IMAGE_TYPE_2D,.format=i->format,.extent={i->w,i->h,1},
        .mipLevels=i->levels,.arrayLayers=i->layers,.samples=VK_SAMPLE_COUNT_1_BIT,.tiling=VK_IMAGE_TILING_OPTIMAL,.usage=i->usage,
        .sharingMode=VK_SHARING_MODE_EXCLUSIVE,.initialLayout=VK_IMAGE_LAYOUT_UNDEFINED};
    uint64_t native=0;r=create("vkCreateImage",v.device,&ci,sizeof(ci),&native,&uncertain);
    struct gpu_vk_resource_requirements req={0};if(!r)r=requirements(&v,native,&req,true,&uncertain);
    if(r){if(native&&!uncertain&&simple("vkDestroyImage",3,(uint64_t[]){v.device,native,0},false,&uncertain))uncertain=true;return leave(r,uncertain);}
    *slot=(struct vres_image){.owner=owner,.session=session,.token=++serial,.device=v.device,.native=native,.spec=*i,.req=req};
    *token=slot->token;return leave(RMI_OK,false);
}
int gpu_vk_resource_image_requirements(int owner,int64_t session,int64_t image,struct gpu_vk_resource_requirements *out){
    if(!out)return RMI_ERR_INVAL;struct gpu_vk_session_view v;int r=enter(owner,session,&v);if(r)return r;
    struct vres_image *s=find_image(&v,image);if(!s)return leave(RMI_ERR_NOENT,false);
    *out=s->req;return leave(RMI_OK,false);
}
static bool memory_has_image(int64_t mem) {
    for(unsigned n=0;n<VRES_IMAGES;n++)if(images[n].token&&images[n].memory==mem)return true;
    return false;
}
/* Linear buffer and optimal-tiled image suballocations may share an
 * allocation only when their physical granularity pages do not overlap.
 * Use verified driver requirements, not nominal buffer or image sizes. */
static bool mixed_ranges_separate(uint64_t granularity,uint64_t a,uint64_t n,uint64_t b,uint64_t m){
    if(!granularity||!n||!m||n-1>UINT64_MAX-a||m-1>UINT64_MAX-b)return false;
    return (a+n-1)/granularity < b/granularity || (b+m-1)/granularity < a/granularity;
}
int gpu_vk_resource_bind_image(int owner,int64_t session,int64_t image,int64_t mem,uint64_t offset){
    struct gpu_vk_session_view v;int r=enter(owner,session,&v);if(r)return r;bool uncertain=false;
    struct vres_image *s=find_image(&v,image);struct vres_memory *m=find_memory(&v,mem);
    if(!s||!m)return leave(RMI_ERR_NOENT,false);if(m->shared)return leave(RMI_ERR_NOIMPL,false);if(s->memory||s->refs)return leave(RMI_ERR_BUSY,false);
    if((m->dedicated&&(m->dedicated!=image||offset))||(s->req.requires_dedicated&&m->dedicated!=image))return leave(RMI_ERR_INVAL,false);
    if(!(s->req.memory_type_bits&(1u<<m->type)) || offset%s->req.alignment || !range(m->size,offset,s->req.size))return leave(RMI_ERR_INVAL,false);
    for(unsigned n=0;n<VRES_SLOTS;n++){struct vres_buffer *b=&buffers[n];if(b->token&&b->memory==mem&&
        !mixed_ranges_separate(v.buffer_image_granularity,offset,s->req.size,b->offset,b->req.size))return leave(RMI_ERR_INVAL,false);}
    for(unsigned n=0;n<VRES_IMAGES;n++){struct vres_image *x=&images[n];if(x->token&&x->memory==mem&&
        offset<x->offset+x->req.size&&x->offset<offset+s->req.size)return leave(RMI_ERR_INVAL,false);}
    r=simple("vkBindImageMemory",4,(uint64_t[]){v.device,s->native,m->native,offset},true,&uncertain);
    if(!r){s->offset=offset;s->memory=mem;}return leave(r,uncertain);
}
int gpu_vk_resource_destroy_image(int owner,int64_t session,int64_t image) {
    struct gpu_vk_session_view v;int r=enter(owner,session,&v);if(r)return r;
    struct vres_image *s=find_image(&v,image);if(!s)return leave(RMI_ERR_NOENT,false);
    if(s->refs)return leave(RMI_ERR_BUSY,false);bool uncertain=false;
    r=simple("vkDestroyImage",3,(uint64_t[]){v.device,s->native,0},false,&uncertain);
    if(!r)memset(s,0,sizeof(*s));return leave(r,uncertain);
}
int gpu_vk_resource_view_create(int owner,int64_t session,int64_t image,const struct gpu_vk_image_view_spec *i,int64_t *token){
    if(!i||!token)return RMI_ERR_INVAL;struct gpu_vk_session_view v;int r=enter(owner,session,&v);if(r)return r;
    struct vres_image *s=find_image(&v,image);if(!s)return leave(RMI_ERR_NOENT,false);
    if(!s->memory)return leave(RMI_ERR_INVAL,false);
    uint32_t viewusage=VK_IMAGE_USAGE_SAMPLED_BIT|VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT|VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
    if(!(s->spec.usage&viewusage) || i->format!=s->spec.format||i->aspect!=aspect(s->spec.format)||
       (i->type!=VK_IMAGE_VIEW_TYPE_2D && i->type!=VK_IMAGE_VIEW_TYPE_2D_ARRAY))return leave(RMI_ERR_NOIMPL,false);
    if(i->level>=s->spec.levels||i->layer>=s->spec.layers)return leave(RMI_ERR_INVAL,false);
    uint32_t levels=i->levels==UINT32_MAX?s->spec.levels-i->level:i->levels,layers=i->layers==UINT32_MAX?s->spec.layers-i->layer:i->layers;
    if(!levels||!layers||levels>s->spec.levels-i->level||layers>s->spec.layers-i->layer||(i->type==VK_IMAGE_VIEW_TYPE_2D&&layers!=1))return leave(RMI_ERR_INVAL,false);
    struct vres_view *slot=NULL;for(unsigned n=0;n<VRES_VIEWS;n++)if(!views[n].token){slot=&views[n];break;}
    if(!slot||serial==INT64_MAX||s->refs==UINT32_MAX)return leave(RMI_ERR_NOSPACE,false);
    VkImageViewCreateInfo ci={.sType=VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,.image=s->native,.viewType=i->type,.format=i->format,
        .subresourceRange={i->aspect,i->level,levels,i->layer,layers}};
    bool uncertain=false;uint64_t native=0;r=create("vkCreateImageView",v.device,&ci,sizeof(ci),&native,&uncertain);
    if(!r){*slot=(struct vres_view){.owner=owner,.session=session,.token=++serial,.image=image,.device=v.device,.native=native,.spec=*i};
        slot->spec.levels=levels;slot->spec.layers=layers;s->refs++;*token=slot->token;}
    return leave(r,uncertain);
}
int gpu_vk_resource_view_destroy(int owner,int64_t session,int64_t view){
    struct gpu_vk_session_view v;int r=enter(owner,session,&v);if(r)return r;
    struct vres_view *x=find_view(&v,view);if(!x)return leave(RMI_ERR_NOENT,false);
    if(x->refs)return leave(RMI_ERR_BUSY,false);struct vres_image *s=find_image(&v,x->image);
    if(!s||!s->refs)return leave(RMI_ERR_IO,true);bool uncertain=false;
    r=simple("vkDestroyImageView",3,(uint64_t[]){v.device,x->native,0},false,&uncertain);
    if(!r){s->refs--;memset(x,0,sizeof(*x));}return leave(r,uncertain);
}
#include "gpu_vk_samplers.inc"
/* A combined descriptor retains both independent objects. The view pins
 * its underlying image throughout its own lifetime. A descriptor's promised
 * shader layout is checked against command-buffer state before future use,
 * not against an unrelated moment at descriptor-update time. */
int gpu_vk_resource_sample_ref_locked(const struct gpu_vk_session_view *v,int64_t view,int64_t sampler,
    uint32_t image_layout,uint64_t *native_view,uint64_t *native_sampler){
    if(!v||!native_view||!native_sampler||
       (image_layout!=VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL&&image_layout!=VK_IMAGE_LAYOUT_GENERAL))return RMI_ERR_INVAL;
    struct vres_view *x=find_view(v,view);struct vres_sampler *s=find_sampler(v,sampler);
    if(!x||!s)return RMI_ERR_NOENT;
    struct vres_image *im=find_image(v,x->image);
    if(!im||!im->memory||!(im->spec.usage&VK_IMAGE_USAGE_SAMPLED_BIT)||x->refs==UINT32_MAX||s->refs==UINT32_MAX)return RMI_ERR_INVAL;
    x->refs++;s->refs++;*native_view=x->native;*native_sampler=s->native;return RMI_OK;
}
int gpu_vk_resource_sample_shape_locked(const struct gpu_vk_session_view *v,int64_t view,int64_t sampler,
    uint32_t shape,int64_t *image,uint32_t *fmt,uint32_t *features){
    struct vres_view *x=find_view(v,view);struct vres_sampler *s=find_sampler(v,sampler);
    if(!x||!s||!image||!fmt||!features)return RMI_ERR_NOENT;
    struct vres_image *im=find_image(v,x->image);if(!im||!im->memory||!(im->spec.usage&VK_IMAGE_USAGE_SAMPLED_BIT))return RMI_ERR_INVAL;
    uint32_t scalar=x->spec.format==VK_FORMAT_R32_UINT?3u:1u;
    uint32_t actual=scalar|(x->spec.type==VK_IMAGE_VIEW_TYPE_2D_ARRAY?16u:0u)|(s->spec.compare?32u:0u);
    if(actual!=shape||(s->spec.compare&&x->spec.aspect!=VK_IMAGE_ASPECT_DEPTH_BIT))return RMI_ERR_INVAL;
    if(s->spec.u==VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER||s->spec.v==VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER||s->spec.w==VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER)
        if((s->spec.border&1)!=(scalar!=1))return RMI_ERR_INVAL;
    *image=x->image;*fmt=x->spec.format;*features=VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;
    if(!s->spec.compare && (s->spec.mag==VK_FILTER_LINEAR||s->spec.min==VK_FILTER_LINEAR||s->spec.mip==VK_SAMPLER_MIPMAP_MODE_LINEAR))
        *features|=VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
    /* Depth comparison is checked via the native 64-bit feature query at draw. */
    return RMI_OK;
}
void gpu_vk_resource_sample_unref_locked(const struct gpu_vk_session_view *v,int64_t view,int64_t sampler){
    struct vres_view *x=find_view(v,view);struct vres_sampler *s=find_sampler(v,sampler);
    if(x&&x->refs)x->refs--;if(s&&s->refs)s->refs--;
}
static bool drop_images(int owner,int64_t session,bool host,bool *uncertain){
    host=drop_samplers(owner,session,host,uncertain);
    for(unsigned n=0;n<VRES_VIEWS;n++){struct vres_view *x=&views[n];if(!x->token||x->owner!=owner||x->session!=session)continue;
        if(host&&(x->refs||simple("vkDestroyImageView",3,(uint64_t[]){x->device,x->native,0},false,uncertain)))host=false;
        for(unsigned j=0;j<VRES_IMAGES;j++)if(images[j].token==x->image&&images[j].refs)images[j].refs--;
        memset(x,0,sizeof(*x));}
    for(unsigned n=0;n<VRES_IMAGES;n++){struct vres_image *s=&images[n];if(!s->token||s->owner!=owner||s->session!=session)continue;
        if(host&&(s->refs||simple("vkDestroyImage",3,(uint64_t[]){s->device,s->native,0},false,uncertain)))host=false;
        memset(s,0,sizeof(*s));}
    return host;
}

/* Trusted recorder helpers. The caller holds the session lock until every
 * acquired reference has been transferred to a command buffer or released. */
int gpu_vk_resources_resolve_view_locked(const struct gpu_vk_session_view *v,int64_t t,uint64_t *native,
    uint32_t *format,uint32_t *width,uint32_t *height,uint32_t *layers) {
    if(!v||!native||!format||!width||!height||!layers)return GPU_ERR_PARAM;
    struct vres_view *x=find_view(v,t);if(!x)return gpu_vk_wsi_view_state_locked(v,t,native,format,width,height,layers);
    struct vres_image *s=find_image(v,x->image);if(!s||!s->memory)return GPU_ERR_STATE;
    *native=x->native;*format=x->spec.format;*width=s->spec.w>>x->spec.level;*height=s->spec.h>>x->spec.level;
    if(!*width)*width=1;if(!*height)*height=1;*layers=x->spec.layers;return GPU_OK;
}
int gpu_vk_resource_view_ref_locked(const struct gpu_vk_session_view *v,int64_t t,int64_t *image){
    if(!v||!image)return RMI_ERR_INVAL;struct vres_view *x=find_view(v,t);
    if(!x)return err(gpu_vk_wsi_view_ref_locked(v,t,image));
    struct vres_image *s=find_image(v,x->image);
    if(!s||!s->memory||x->spec.levels!=1||x->refs==UINT32_MAX)return RMI_ERR_INVAL;
    uint32_t need=aspect(s->spec.format)==VK_IMAGE_ASPECT_COLOR_BIT?VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT:VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
    if(!(s->spec.usage&need))return RMI_ERR_INVAL;
    *image=x->image;x->refs++;return RMI_OK;
}
void gpu_vk_resource_view_unref_locked(const struct gpu_vk_session_view *v,int64_t t){
    struct vres_view *x=find_view(v,t);if(x){if(x->refs)x->refs--;}else gpu_vk_wsi_ref_drop_locked(v,t,true);
}
int gpu_vk_resource_image_info_locked(const struct gpu_vk_session_view *v,int64_t t,struct gpu_vk_image_state *out,bool pin){
    if(!v||!out)return RMI_ERR_INVAL;struct vres_image *s=find_image(v,t);if(!s)return err(gpu_vk_wsi_image_state_locked(v,t,out,pin));
    if(!s->memory || (pin&&s->refs==UINT32_MAX))return RMI_ERR_INVAL;
    *out=(struct gpu_vk_image_state){.spec=s->spec,.native=s->native,.layout=s->layout,.aspect=aspect(s->spec.format),.bytes=texel_bytes(s->spec.format)};
    if(pin)s->refs++;return RMI_OK;
}
void gpu_vk_resource_image_unref_locked(const struct gpu_vk_session_view *v,int64_t t){
    struct vres_image *s=find_image(v,t);if(s){if(s->refs)s->refs--;}else gpu_vk_wsi_ref_drop_locked(v,t,false);
}
void gpu_vk_resource_image_commit_locked(const struct gpu_vk_session_view *v,int64_t t,uint32_t layout){
    struct vres_image *s=find_image(v,t);if(s)s->layout=layout;
}
