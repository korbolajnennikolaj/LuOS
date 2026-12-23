/* SPDX-License-Identifier: MIT */
/* Expose only driver-advertised features usable through this image
 * provider. Never forward caller pointers or physical device identifiers. */
int gpu_vk_resource_format_query(int owner, int64_t session, uint32_t fmt, uint32_t usage,
                                 bool limits, int64_t out[7]) {
    if (!out)
        return RMI_ERR_INVAL;
    struct gpu_vk_session_view v;
    int rc = enter(owner, session, &v);
    if (rc)
        return rc;
    memset(out, 0, 7 * sizeof(*out));
    if (!texel_bytes(fmt))
        return leave(limits ? RMI_ERR_NOIMPL : RMI_OK, false);
    if (limits) {
        struct gpu_vk_image_spec base = {.format=fmt,.w=1,.h=1,.levels=1,.layers=1,.usage=usage};
        rc=validate_image(&base);
        if(rc) return leave(rc,false);
    }
    struct mesa_dc *dc=mesa_dc_new();
    if(!dc)return leave(RMI_ERR_NOMEM,false);
    bool uncertain=false;
    if(!limits) {
        /* VkFormatProperties consists of three VkFormatFeatureFlags. */
        uint32_t props[3]={0};
        uint32_t o=mesa_dc_out(dc,sizeof(props));
        if(mesa_dc_call(dc,"vkGetPhysicalDeviceFormatProperties",3,(uint64_t[]){v.physical,fmt,o},1u<<2,0)<0){
            mesa_dc_free(dc);return leave(RMI_ERR_NOMEM,false);
        }
        rc=run(dc,false,props,sizeof(props),&uncertain);
        uint32_t common=VK_FORMAT_FEATURE_TRANSFER_SRC_BIT|VK_FORMAT_FEATURE_TRANSFER_DST_BIT|
            VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT|VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
        uint32_t attachment=aspect(fmt)==VK_IMAGE_ASPECT_DEPTH_BIT?VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT:
            (VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT | VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BLEND_BIT);
        if(!rc)out[1]=props[1]&(common|attachment);
    } else {
        VkImageFormatProperties caps={0};
        uint32_t o=mesa_dc_out(dc,sizeof(caps));
        if(mesa_dc_call(dc,"vkGetPhysicalDeviceImageFormatProperties",7,
            (uint64_t[]){v.physical,fmt,VK_IMAGE_TYPE_2D,VK_IMAGE_TILING_OPTIMAL,usage,0,o},1u<<6,0)<0) {
            mesa_dc_free(dc);return leave(RMI_ERR_NOMEM,false);
        }
        rc=run(dc,true,&caps,sizeof(caps),&uncertain);
        if(!rc) {
            if(!(caps.sampleCounts&VK_SAMPLE_COUNT_1_BIT))return leave(RMI_ERR_NOIMPL,false);
            out[0]=caps.maxExtent.width<16384?caps.maxExtent.width:16384;
            out[1]=caps.maxExtent.height<16384?caps.maxExtent.height:16384;
            out[2]=1;out[3]=caps.maxMipLevels<15?caps.maxMipLevels:15;
            out[4]=caps.maxArrayLayers<2048?caps.maxArrayLayers:2048;
            out[5]=VK_SAMPLE_COUNT_1_BIT;
            out[6]=caps.maxResourceSize<GPU_VK_RESOURCE_MAX?caps.maxResourceSize:GPU_VK_RESOURCE_MAX;
        }
    }
    return leave(rc,uncertain);
}
