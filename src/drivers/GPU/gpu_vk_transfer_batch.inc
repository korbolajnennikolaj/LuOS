/* SPDX-License-Identifier: MIT */
/* Wire payload consists exclusively of VkBufferImageCopy scalar records.
 * No nested pointers. Each underlying resource is retained once and every
 * subregion is independently checked against the native object bounds. */
#define VK_IMAGE_BATCH 32u
/* Region and byte quotas are shared by image and ordinary buffer copies. */
_Static_assert(sizeof(VkBufferImageCopy)==56,"LP64 Vulkan copy region");
static int record_regions(const struct gpu_vk_session_view *v,struct transfer_command *c,int64_t buffer,int64_t image,uint32_t layout,bool upload,
    const VkBufferImageCopy *regions,unsigned count,bool *unsafe){
    if(!count||count>VK_IMAGE_BATCH||c->regions>VK_REGION_QUOTA-count)return RMI_ERR_TOOBIG;
    struct gpu_vk_image_state s;int rc=0;struct cmd_image *x=cmd_image_get(v,c,image,&s,&rc);if(!x)return rc;
    unsigned use=upload?VK_BUFFER_USAGE_TRANSFER_SRC_BIT:VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    if(x->after!=layout||!(s.spec.usage&(upload?VK_IMAGE_USAGE_TRANSFER_DST_BIT:VK_IMAGE_USAGE_TRANSFER_SRC_BIT))||
       (layout!=VK_IMAGE_LAYOUT_GENERAL&&layout!=(upload?VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL:VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL)))return RMI_ERR_INVAL;
    if(!upload&&(rc=index_write_check(v,c,buffer)))return rc;
    bool retained=index_known(c->pinned,c->refs,buffer),added=false,full=false;
    if(!retained&&c->refs==REFS)return RMI_ERR_TOOBIG;
    uint64_t native=0,total=0,span[VK_IMAGE_BATCH];
    for(unsigned i=0;i<count;i++){
        const VkBufferImageCopy *p=regions+i;const VkImageSubresourceLayers *l=&p->imageSubresource;
        uint32_t m=l->mipLevel,n=l->layerCount,w=p->imageExtent.width,h=p->imageExtent.height;
        if(l->aspectMask!=s.aspect||m>=s.spec.levels||l->baseArrayLayer>=s.spec.layers||!n||n>s.spec.layers-l->baseArrayLayer||
           p->imageOffset.x<0||p->imageOffset.y<0||p->imageOffset.z||p->imageExtent.depth!=1||!w||!h){rc=RMI_ERR_INVAL;goto fail;}
        uint32_t mw=s.spec.w>>m,mh=s.spec.h>>m;if(!mw)mw=1;if(!mh)mh=1;
        uint32_t ox=p->imageOffset.x,oy=p->imageOffset.y;
        uint64_t row=p->bufferRowLength?p->bufferRowLength:w,rows=p->bufferImageHeight?p->bufferImageHeight:h;
        if(ox>=mw||oy>=mh||w>mw-ox||h>mh-oy||row<w||rows<h||row>1048576||rows>1048576||
           (p->bufferOffset&3)||!s.bytes||p->bufferOffset%s.bytes){rc=RMI_ERR_INVAL;goto fail;}
        span[i]=(((n-1)*rows+h-1)*row+w)*s.bytes;
        uint64_t actual=(uint64_t)n*w*h*s.bytes;
        if(actual>VK_REGION_BYTES-c->region_bytes-total){rc=RMI_ERR_TOOBIG;goto fail;}
        total+=actual;
        /* Every destination range in a single Vk copy must be disjoint. */
        for(unsigned j=0;j<i;j++){const VkBufferImageCopy *q=regions+j;
            if(!upload){if(p->bufferOffset<=q->bufferOffset?q->bufferOffset-p->bufferOffset<span[i]:p->bufferOffset-q->bufferOffset<span[j]){rc=RMI_ERR_INVAL;goto fail;}}
            else if(m==q->imageSubresource.mipLevel&&l->baseArrayLayer<q->imageSubresource.baseArrayLayer+q->imageSubresource.layerCount&&
                q->imageSubresource.baseArrayLayer<l->baseArrayLayer+n&&ox<(uint32_t)q->imageOffset.x+q->imageExtent.width&&
                (uint32_t)q->imageOffset.x<ox+w&&oy<(uint32_t)q->imageOffset.y+q->imageExtent.height&&(uint32_t)q->imageOffset.y<oy+h){rc=RMI_ERR_INVAL;goto fail;}
        }
        rc=gpu_vk_resource_buffer_ref_locked(v,buffer,use,p->bufferOffset,span[i],&native);if(rc)goto fail;
        if(retained||added)gpu_vk_resource_buffer_unref_locked(v,buffer);else{c->pinned[c->refs++]=buffer;added=true;}
        if(upload&&s.acquisition&&!m&&!l->baseArrayLayer&&n==1&&!ox&&!oy&&w==s.spec.w&&h==s.spec.h)full=true;
    }
    struct mesa_dc *dc=mesa_dc_new();if(!dc){rc=RMI_ERR_NOMEM;goto fail;}
    uint32_t data=mesa_dc_in(dc,regions,count*sizeof(*regions));
    int call=upload?mesa_dc_call(dc,"vkCmdCopyBufferToImage",6,(uint64_t[]){c->native,native,s.native,layout,count,data},32,0):
                    mesa_dc_call(dc,"vkCmdCopyImageToBuffer",6,(uint64_t[]){c->native,s.native,layout,native,count,data},32,0);
    if(call<0){mesa_dc_free(dc);rc=RMI_ERR_NOMEM;goto fail;}
    rc=native_run(dc,false,NULL,0,unsafe);
    if(!rc){c->regions+=count;c->region_bytes+=total;if(full)x->full_defined=true;if(!upload)index_write_commit(c,buffer);}
fail:
    if(rc&&added&&!*unsafe)gpu_vk_resource_buffer_unref_locked(v,c->pinned[--c->refs]);
    return rc;
}
static int image_batch(void *ctx,const rmi_value_t *a,int n,rmi_value_t *ret,int cap){
    (void)ctx;struct process *p=rmi_caller();if(!p||p->abi!=PROC_ABI_RMI||p->exiting||p->done)return RMI_ERR_ACCESS;
    if(!a||n!=7||!ret||cap<1||a[6].type!=RMI_BYTES||!a[6].u.b.data||!a[6].u.b.len||
        a[6].u.b.len>VK_IMAGE_BATCH*sizeof(VkBufferImageCopy)||a[6].u.b.len%sizeof(VkBufferImageCopy))return RMI_ERR_INVAL;
    for(unsigned j=0;j<6;j++)if(a[j].type!=RMI_INT||a[j].u.i<0)return RMI_ERR_INVAL;
    if(!a[0].u.i||!a[1].u.i||!a[2].u.i||!a[3].u.i||a[4].u.i>UINT32_MAX||a[5].u.i>1)return RMI_ERR_INVAL;
    struct gpu_vk_session_view v;int rc=gpu_vk_session_enter(p->pid,a[0].u.i,&v);if(rc)return rmi_error(rc);
    struct transfer_pool *pool=NULL;struct transfer_command *c=find_cmd(&v,a[1].u.i,&pool);bool u=false;
    if(!c||c->phase!=T_RECORDING||c->rendering)rc=RMI_ERR_INVAL;
    else {VkBufferImageCopy reg[VK_IMAGE_BATCH];memcpy(reg,a[6].u.b.data,a[6].u.b.len);
         rc=record_regions(&v,c,a[2].u.i,a[3].u.i,a[4].u.i,a[5].u.i!=0,reg,a[6].u.b.len/sizeof(*reg),&u);}
    if(u)gpu_vk_session_poison();
    gpu_vk_session_leave();if(rc)return rc;rmi_value_clear(ret);ret->type=RMI_INT;ret->u.i=0;return 1;
}
static int record_dependency(void *ctx,const rmi_value_t *a,int n,rmi_value_t *ret,int cap){
    (void)ctx;struct process *p=rmi_caller();if(!p||p->abi!=PROC_ABI_RMI||p->exiting||p->done)return RMI_ERR_ACCESS;
    if(!a||n!=9||!ret||cap<1)return RMI_ERR_INVAL;
    for(unsigned i=0;i<9;i++)if(a[i].type!=RMI_INT||a[i].u.i<(i==4?-1:0))return RMI_ERR_INVAL;
    if(!a[0].u.i||!a[1].u.i||!a[5].u.i||!a[6].u.i||a[5].u.i>0x1ffff||a[6].u.i>0x1ffff||a[7].u.i>0x1ffff||a[8].u.i>0x1ffff)return RMI_ERR_INVAL;
    int64_t buffer=a[2].u.i;uint64_t off=a[3].u.i,len=(uint64_t)a[4].u.i;
    if(buffer?!len:(off||len))return RMI_ERR_INVAL;
    struct gpu_vk_session_view v;int rc=gpu_vk_session_enter(p->pid,a[0].u.i,&v);if(rc)return rmi_error(rc);
    struct transfer_pool *pool=NULL;struct transfer_command *c=find_cmd(&v,a[1].u.i,&pool);bool u=false,added=false;
    if(!c||c->phase!=T_RECORDING||c->rendering){rc=RMI_ERR_INVAL;goto out;}
    if(c->extra_barriers>=4096){rc=RMI_ERR_TOOBIG;goto out;}uint64_t native=0;
    if(buffer){bool retained=index_known(c->pinned,c->refs,buffer);if(!retained&&c->refs==REFS){rc=RMI_ERR_TOOBIG;goto out;}
        rc=gpu_vk_resource_buffer_ref_locked(&v,buffer,0,off,len,&native);if(rc)goto out;
        if(retained)gpu_vk_resource_buffer_unref_locked(&v,buffer);else{c->pinned[c->refs++]=buffer;added=true;}}
    struct mesa_dc *dc=mesa_dc_new();if(!dc){rc=RMI_ERR_NOMEM;goto out;}
    /* A real conservative full dependency covers the requested ordinary
     * graphics/transfer memory dependency. No queue or framebuffer ownership
     * is forged. Queue-family transfers use a different checked path. */
    uint32_t all=VK_ACCESS_MEMORY_READ_BIT|VK_ACCESS_MEMORY_WRITE_BIT;
    VkMemoryBarrier mb={.sType=VK_STRUCTURE_TYPE_MEMORY_BARRIER,.srcAccessMask=all,.dstAccessMask=all};
    VkBufferMemoryBarrier bb={.sType=VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER,.srcAccessMask=all,.dstAccessMask=all,
        .srcQueueFamilyIndex=UINT32_MAX,.dstQueueFamilyIndex=UINT32_MAX,.buffer=native,.offset=off,.size=len};
    uint32_t ix=buffer?mesa_dc_in(dc,&bb,sizeof(bb)):mesa_dc_in(dc,&mb,sizeof(mb));
    if(mesa_dc_call(dc,"vkCmdPipelineBarrier",10,(uint64_t[]){c->native,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT|VK_PIPELINE_STAGE_HOST_BIT,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT|VK_PIPELINE_STAGE_HOST_BIT,0,!buffer,buffer?0:ix,!!buffer,buffer?ix:0,0,0},buffer?128:32,0)<0){mesa_dc_free(dc);rc=RMI_ERR_NOMEM;goto out;}
    rc=native_run(dc,false,NULL,0,&u);if(!rc)c->extra_barriers++;
out:
    if(rc&&added&&!u)gpu_vk_resource_buffer_unref_locked(&v,c->pinned[--c->refs]);
    if(u)gpu_vk_session_poison();
    gpu_vk_session_leave();if(rc)return rc;
    rmi_value_clear(ret);ret->type=RMI_INT;ret->u.i=0;return 1;
}
/* The value and subresources are copied at call entry. No native pointers
 * or handles cross the boundary, and quotas charge every affected texel. */
static int clear_image(void *ctx,const rmi_value_t *a,int n,rmi_value_t *ret,int cap){
    (void)ctx;struct process *p=rmi_caller();
    if(!p||p->abi!=PROC_ABI_RMI||p->exiting||p->done)return RMI_ERR_ACCESS;
    if(!a||n!=7||!ret||cap<1)return RMI_ERR_INVAL;
    for(int i=0;i<5;i++)if(a[i].type!=RMI_INT||a[i].u.i<0)return RMI_ERR_INVAL;
    if(a[3].u.i!=VK_IMAGE_LAYOUT_GENERAL&&a[3].u.i!=VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL)return RMI_ERR_INVAL;
    if(a[4].u.i>1)return RMI_ERR_INVAL;
    bool depth=a[4].u.i;uint32_t value[4]={0};unsigned valbytes=depth?sizeof(VkClearDepthStencilValue):sizeof(value);
    if(a[5].type!=RMI_BYTES||!a[5].u.b.data||a[5].u.b.len!=valbytes||a[6].type!=RMI_BYTES||!a[6].u.b.data||
       !a[6].u.b.len||a[6].u.b.len>16*sizeof(VkImageSubresourceRange)||a[6].u.b.len%sizeof(VkImageSubresourceRange))return RMI_ERR_INVAL;
    unsigned count=a[6].u.b.len/sizeof(VkImageSubresourceRange);VkImageSubresourceRange r[16];
    memcpy(value,a[5].u.b.data,valbytes);memcpy(r,a[6].u.b.data,a[6].u.b.len);
    struct gpu_vk_session_view v;int rc=gpu_vk_session_enter(p->pid,a[0].u.i,&v);if(rc)return rmi_error(rc);
    struct transfer_pool *pool=NULL;struct transfer_command *c=find_cmd(&v,a[1].u.i,&pool);bool unsafe=false,full=false;
    if(!c||c->phase!=T_RECORDING||c->rendering){rc=RMI_ERR_INVAL;goto done;}
    if(c->regions>VK_REGION_QUOTA-count){rc=RMI_ERR_TOOBIG;goto done;}
    struct gpu_vk_image_state s;struct cmd_image *x=cmd_image_get(&v,c,a[2].u.i,&s,&rc);if(!x)goto done;
    if(x->after!=(uint32_t)a[3].u.i||!(s.spec.usage&VK_IMAGE_USAGE_TRANSFER_DST_BIT)||
       s.aspect!=(depth?VK_IMAGE_ASPECT_DEPTH_BIT:VK_IMAGE_ASPECT_COLOR_BIT)){rc=RMI_ERR_INVAL;goto done;}
    if(depth){if(((value[0]&0x7fffffffu)!=0&&(value[0]&0x80000000u))||(value[0]&0x7fffffffu)>0x3f800000u){rc=RMI_ERR_INVAL;goto done;}}
    else if(s.spec.format!=VK_FORMAT_R32_UINT){for(int j=0;j<4;j++)if((value[j]&0x7f800000u)==0x7f800000u){rc=RMI_ERR_INVAL;goto done;}}
    uint64_t total=0;
    for(unsigned i=0;i<count;i++){
        VkImageSubresourceRange *z=r+i;unsigned m=z->baseMipLevel,l=z->baseArrayLayer;
        if(z->aspectMask!=s.aspect||m>=s.spec.levels||l>=s.spec.layers){rc=RMI_ERR_INVAL;goto done;}
        if(z->levelCount==UINT32_MAX)z->levelCount=s.spec.levels-m;
        if(z->layerCount==UINT32_MAX)z->layerCount=s.spec.layers-l;
        if(!z->levelCount||z->levelCount>s.spec.levels-m||!z->layerCount||z->layerCount>s.spec.layers-l){rc=RMI_ERR_INVAL;goto done;}
        for(unsigned j=0;j<i;j++)if(m<r[j].baseMipLevel+r[j].levelCount&&r[j].baseMipLevel<m+z->levelCount&&
                l<r[j].baseArrayLayer+r[j].layerCount&&r[j].baseArrayLayer<l+z->layerCount){rc=RMI_ERR_INVAL;goto done;}
        for(unsigned k=m;k<m+z->levelCount;k++){uint32_t w=s.spec.w>>k,h=s.spec.h>>k;
            uint64_t bytes=(uint64_t)(w?w:1)*(h?h:1)*z->layerCount*s.bytes;
            if(bytes>VK_REGION_BYTES-total-c->region_bytes){rc=RMI_ERR_TOOBIG;goto done;}total+=bytes;}
        if(s.acquisition&&!m&&!l&&z->levelCount==s.spec.levels&&z->layerCount==s.spec.layers)full=true;
    }
    struct mesa_dc *dc=mesa_dc_new();if(!dc){rc=RMI_ERR_NOMEM;goto done;}
    uint32_t val=mesa_dc_in(dc,value,valbytes),ranges=mesa_dc_in(dc,r,count*sizeof(*r));
    if(mesa_dc_call(dc,depth?"vkCmdClearDepthStencilImage":"vkCmdClearColorImage",6,
        (uint64_t[]){c->native,s.native,a[3].u.i,val,count,ranges},(1u<<3)|(1u<<5),0)<0){mesa_dc_free(dc);rc=RMI_ERR_NOMEM;goto done;}
    rc=native_run(dc,false,NULL,0,&unsafe);
    if(!rc){c->regions+=count;c->region_bytes+=total;if(full)x->full_defined=true;}
done:
    if(unsafe)gpu_vk_session_poison();
    gpu_vk_session_leave();if(rc)return rc;
    rmi_value_clear(ret);ret->type=RMI_INT;ret->u.i=0;return 1;
}
/* The managed profile supports one-sample optimal 2D images. Require
 * matching real formats rather than admitting arbitrary reinterpretation. */
static bool image_copy_range(const struct gpu_vk_image_state *s,const VkImageSubresourceLayers *l,
        const VkOffset3D *o,const VkExtent3D *extent){
    if(!l->layerCount||l->aspectMask!=s->aspect||l->baseArrayLayer>=s->spec.layers||
       l->layerCount>s->spec.layers-l->baseArrayLayer||l->mipLevel>=s->spec.levels||
       o->x<0||o->y<0||o->z||!extent->width||!extent->height||extent->depth!=1)return false;
    uint32_t w=s->spec.w>>l->mipLevel,h=s->spec.h>>l->mipLevel;if(!w)w=1;if(!h)h=1;
    return (uint32_t)o->x<w&&(uint32_t)o->y<h&&extent->width<=w-(uint32_t)o->x&&extent->height<=h-(uint32_t)o->y;
}
static int copy_image(void *ctx,const rmi_value_t *a,int n,rmi_value_t *ret,int cap){
    (void)ctx;struct process *p=rmi_caller();
    if(!p||p->abi!=PROC_ABI_RMI||p->exiting||p->done)return RMI_ERR_ACCESS;
    if(!a||n!=7||!ret||cap<1)return RMI_ERR_INVAL;
    for(int i=0;i<6;i++)if(a[i].type!=RMI_INT||a[i].u.i<0)return RMI_ERR_INVAL;
    if(!a[2].u.i||!a[4].u.i||a[2].u.i==a[4].u.i||
        (a[3].u.i!=VK_IMAGE_LAYOUT_GENERAL&&a[3].u.i!=VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL)||
        (a[5].u.i!=VK_IMAGE_LAYOUT_GENERAL&&a[5].u.i!=VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL)||
        a[6].type!=RMI_BYTES||!a[6].u.b.data||!a[6].u.b.len||a[6].u.b.len>16*sizeof(VkImageCopy)||
        a[6].u.b.len%sizeof(VkImageCopy))return RMI_ERR_INVAL;
    unsigned count=a[6].u.b.len/sizeof(VkImageCopy);VkImageCopy regions[16];
    memcpy(regions,a[6].u.b.data,a[6].u.b.len);
    struct gpu_vk_session_view v;int rc=gpu_vk_session_enter(p->pid,a[0].u.i,&v);if(rc)return rmi_error(rc);
    bool uncertain=false,full=false;struct transfer_pool *pool=NULL;
    struct transfer_command *c=find_cmd(&v,a[1].u.i,&pool);
    if(!c||c->phase!=T_RECORDING||c->rendering){rc=RMI_ERR_INVAL;goto out;}
    if(c->regions>VK_REGION_QUOTA-count){rc=RMI_ERR_TOOBIG;goto out;}
    struct gpu_vk_image_state src,dst;struct cmd_image *source=cmd_image_get(&v,c,a[2].u.i,&src,&rc);
    if(!source)goto out;
    struct cmd_image *dest=cmd_image_get(&v,c,a[4].u.i,&dst,&rc);if(!dest)goto out;
    if(src.native==dst.native||src.spec.format!=dst.spec.format||!(src.spec.usage&VK_IMAGE_USAGE_TRANSFER_SRC_BIT)||
        !(dst.spec.usage&VK_IMAGE_USAGE_TRANSFER_DST_BIT)||source->after!=(uint32_t)a[3].u.i||
        dest->after!=(uint32_t)a[5].u.i||(src.acquisition&&!source->full_defined)){rc=RMI_ERR_INVAL;goto out;}
    uint64_t total=0;for(unsigned i=0;i<count;i++){
        VkImageCopy *r=regions+i;VkImageSubresourceLayers *d=&r->dstSubresource;
        if(!image_copy_range(&src,&r->srcSubresource,&r->srcOffset,&r->extent)||
           !image_copy_range(&dst,d,&r->dstOffset,&r->extent)||r->srcSubresource.layerCount!=d->layerCount){rc=RMI_ERR_INVAL;goto out;}
        for(unsigned j=0;j<i;j++){const VkImageCopy *q=regions+j;const VkImageSubresourceLayers *z=&q->dstSubresource;
            if(d->mipLevel==z->mipLevel&&d->baseArrayLayer<z->baseArrayLayer+z->layerCount&&
               z->baseArrayLayer<d->baseArrayLayer+d->layerCount&&(uint32_t)q->dstOffset.x<(uint32_t)r->dstOffset.x+r->extent.width&&
               (uint32_t)r->dstOffset.x<(uint32_t)q->dstOffset.x+q->extent.width&&(uint32_t)q->dstOffset.y<(uint32_t)r->dstOffset.y+r->extent.height&&
               (uint32_t)r->dstOffset.y<(uint32_t)q->dstOffset.y+q->extent.height){rc=RMI_ERR_INVAL;goto out;}}
        uint64_t bytes=(uint64_t)d->layerCount*r->extent.width*r->extent.height*dst.bytes;
        if(bytes>VK_REGION_BYTES-total-c->region_bytes){rc=RMI_ERR_TOOBIG;goto out;}total+=bytes;
        if(dst.acquisition&&!d->mipLevel&&!d->baseArrayLayer&&d->layerCount==1&&!r->dstOffset.x&&!r->dstOffset.y&&
            r->extent.width==dst.spec.w&&r->extent.height==dst.spec.h)full=true;
    }
    struct mesa_dc *dc=mesa_dc_new();if(!dc){rc=RMI_ERR_NOMEM;goto out;}
    uint32_t blob=mesa_dc_in(dc,regions,count*sizeof(*regions));
    if(mesa_dc_call(dc,"vkCmdCopyImage",7,(uint64_t[]){c->native,src.native,a[3].u.i,dst.native,a[5].u.i,count,blob},64,0)<0){
        mesa_dc_free(dc);rc=RMI_ERR_NOMEM;goto out;}
    rc=native_run(dc,false,NULL,0,&uncertain);
    if(!rc){c->regions+=count;c->region_bytes+=total;if(full)dest->full_defined=true;}
out:
    if(uncertain)gpu_vk_session_poison();gpu_vk_session_leave();if(rc)return rc;
    rmi_value_clear(ret);ret->type=RMI_INT;ret->u.i=0;return 1;
}
