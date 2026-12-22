/* SPDX-License-Identifier: MIT */
#include <rmi/vk_shader_standard.h>
#include <rmi/vk_pipeline_standard.h>
#include "../tests/vk_spirv/material.h"
#include <stdio.h>
#include <unistd.h>

static int values(rmi_space_t gpu,const char *name,int n,rmi_value_t *args,int want,int64_t *out) {
    rmi_value_t r[5]={0};int got=0,rc=rmi_call(gpu,name,args,n,r,5,&got);
    if(rc||got!=want)return rc?rc:RMI_ERR_PROTO;
    for(int i=0;i<got;i++){if(r[i].type!=RMI_INT)return RMI_ERR_PROTO;if(out)out[i]=r[i].u.i;}
    return 0;
}
#define I rmi_vk_draw_int
#define B rmi_vk_draw_bytes
#define CHECK(x) do{if(!(x)){printf("VK_PIPELINE_VARIANTS FAIL line %d\n",__LINE__);goto fail;}}while(0)
int main(void) {
    rmi_space_t gpu=rmi_import(RMI_NAMED,"gpu");int64_t result[5],session=0,image[2],cmd=0,serial=0;
    CHECK(!values(gpu,"vk_surface_open",4,(rmi_value_t[]){I(1),I(-1),I(-1),I(1)},5,result));
    session=result[0];
    rmi_vk_device_resources_t proxy;VkDevice device;CHECK(!rmi_vk_device_resources_bind(&proxy,session,&device));
    PFN_vkCreateShaderModule make=(PFN_vkCreateShaderModule)rmi_vk_shader_get_proc("vkCreateShaderModule");
    PFN_vkDestroyShaderModule drop=(PFN_vkDestroyShaderModule)rmi_vk_shader_get_proc("vkDestroyShaderModule");
    PFN_vkDestroyPipeline destroy=(PFN_vkDestroyPipeline)rmi_vk_pipeline_get_proc("vkDestroyPipeline");
    CHECK(make&&drop&&destroy);
    VkShaderModule vs=VK_NULL_HANDLE,fs=VK_NULL_HANDLE;
    VkShaderModuleCreateInfo si={.sType=VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,.codeSize=sizeof(material_vert),.pCode=material_vert};
    CHECK(make(device,&si,NULL,&vs)==VK_SUCCESS);
    si.codeSize=sizeof(material_frag);si.pCode=material_frag;
    CHECK(make(device,&si,NULL,&fs)==VK_SUCCESS);
    VkPipelineInputAssemblyStateCreateInfo ia={.sType=VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,.topology=VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST};
    VkPipelineRasterizationStateCreateInfo rs={.sType=VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,.polygonMode=VK_POLYGON_MODE_FILL,
        .cullMode=VK_CULL_MODE_NONE,.frontFace=VK_FRONT_FACE_COUNTER_CLOCKWISE,.lineWidth=1};
    VkPipelineDepthStencilStateCreateInfo ds={.sType=VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO,.depthCompareOp=VK_COMPARE_OP_ALWAYS};
    VkPipelineColorBlendAttachmentState a={.colorWriteMask=VK_COLOR_COMPONENT_R_BIT|VK_COLOR_COMPONENT_G_BIT|VK_COLOR_COMPONENT_B_BIT|VK_COLOR_COMPONENT_A_BIT};
    VkPipelineColorBlendStateCreateInfo cb={.sType=VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,.attachmentCount=1,.pAttachments=&a};
    VkPipeline p=VK_NULL_HANDLE,q=VK_NULL_HANDLE,invalid=VK_NULL_HANDLE;VkExtent2D texture={1,1};
    CHECK(rmi_vk_create_managed_graphics_pipeline(device,vs,fs,texture,&ia,&rs,&ds,&cb,&p)==VK_SUCCESS);
    a.colorWriteMask=VK_COLOR_COMPONENT_R_BIT|VK_COLOR_COMPONENT_A_BIT;
    CHECK(rmi_vk_create_managed_graphics_pipeline(device,vs,fs,texture,&ia,&rs,&ds,&cb,&q)==VK_SUCCESS&&p!=q);
    ia.topology=VK_PRIMITIVE_TOPOLOGY_PATCH_LIST;
    CHECK(rmi_vk_create_managed_graphics_pipeline(device,vs,fs,texture,&ia,&rs,&ds,&cb,&invalid)!=VK_SUCCESS);
    ia.topology=VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    drop(device,vs,NULL);CHECK(!rmi_vk_device_resources_status(&proxy));
    drop(device,fs,NULL);CHECK(!rmi_vk_device_resources_status(&proxy));
    CHECK(rmi_vk_create_managed_graphics_pipeline(device,vs,fs,texture,&ia,&rs,&ds,&cb,&invalid)!=VK_SUCCESS);
    const int64_t ptoken=(int64_t)(uintptr_t)p,qtoken=(int64_t)(uintptr_t)q;
    /* Left/right triangles write different channels of the same sampled
     * material. Clear color is black. The fragment outputs (B,R,G,1):
     * texture (0,255,255,255) becomes magenta; the right pipeline writes
     * only R/A, thus red. Both independent pipelines share one render pass. */
    const float v[]={-.95f,-.8f,.3f,0,0,0, -.05f,-.8f,.3f,0,0,0, -.5f,.8f,.3f,0,0,0,
                     .05f,-.8f,.3f,0,0,0, .95f,-.8f,.3f,0,0,0, .5f,.8f,.3f,0,0,0};
    const uint16_t ids[]={0,1,2,3,4,5};
    const uint8_t rgba[]={0,255,255,255};
    const float mat[]={1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1};
    CHECK(!values(gpu,"vk_surface_acquire",1,(rmi_value_t[]){I(session)},2,image));
    CHECK(!values(gpu,"vk_surface_cmd_begin",1,(rmi_value_t[]){I(session)},1,&cmd));
    CHECK(rmi_vk_bind_managed_pipeline(gpu,session,cmd,p)!=0); /* render not begun */
    CHECK(!values(gpu,"vk_surface_cmd_upload_vertices",3,(rmi_value_t[]){I(session),I(cmd),B(v,sizeof(v))},1,NULL));
    CHECK(!rmi_vk_upload_texture(gpu,session,cmd,rgba,1,1));
    CHECK(!rmi_vk_upload_indices(gpu,session,cmd,RMI_VK_INDEX_UINT16,ids,6));
    CHECK(!values(gpu,"vk_surface_cmd_begin_render_pass",4,(rmi_value_t[]){I(session),I(cmd),I(ptoken),I(0x000000ff)},1,NULL));
    CHECK(rmi_vk_draw_indexed(gpu,session,cmd,qtoken,3,1,0,0,0,mat)!=0); /* wrong bound token */
    CHECK(!rmi_vk_draw_indexed(gpu,session,cmd,ptoken,3,2,0,0,0,mat));
    destroy(device,q,NULL);CHECK(rmi_vk_device_resources_status(&proxy)!=0); /* still recording */
    CHECK(!rmi_vk_bind_managed_pipeline(gpu,session,cmd,q));
    CHECK(!rmi_vk_draw_indexed(gpu,session,cmd,qtoken,3,2,3,0,1,mat));
    CHECK(!values(gpu,"vk_surface_cmd_end_render_pass",2,(rmi_value_t[]){I(session),I(cmd)},1,NULL));
    CHECK(!values(gpu,"vk_surface_cmd_end",2,(rmi_value_t[]){I(session),I(cmd)},1,NULL));
    CHECK(!values(gpu,"vk_surface_queue_submit",2,(rmi_value_t[]){I(session),I(cmd)},1,NULL));
    CHECK(!values(gpu,"vk_surface_present",2,(rmi_value_t[]){I(session),I(image[0])},1,&serial));
    CHECK(!values(gpu,"vk_surface_wait",2,(rmi_value_t[]){I(session),I(serial)},1,NULL));
    sleep(4);
    destroy(device,p,NULL);CHECK(!rmi_vk_device_resources_status(&proxy));
    destroy(device,q,NULL);CHECK(!rmi_vk_device_resources_status(&proxy));
    destroy(device,q,NULL);CHECK(rmi_vk_device_resources_status(&proxy)!=0); /* stale token */
    CHECK(!rmi_vk_device_resources_unbind(&proxy));
    CHECK(!values(gpu,"vk_surface_close",1,(rmi_value_t[]){I(session)},1,NULL));
    puts("VK_PIPELINE_VARIANTS PASS");return 0;
fail:
    if(session)values(gpu,"vk_surface_close",1,(rmi_value_t[]){I(session)},1,NULL);
    return 1;
}
