/* SPDX-License-Identifier: MIT */
#include <rmi/vk_shader_standard.h>
#include <rmi/vk_graphics_standard.h>
#include "../tests/vk_spirv/material.h"
#include "../tests/vk_spirv/color.h"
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
#define CHECK(x) do{if(!(x)){printf("VK_GRAPHICS_STANDARD FAIL line %d\n",__LINE__);goto fail;}}while(0)
int main(void) {
    rmi_space_t gpu=rmi_import(RMI_NAMED,"gpu");int64_t result[5],session=0,image[2],cmd=0,serial=0;
    CHECK(!values(gpu,"vk_surface_open",4,(rmi_value_t[]){I(1),I(-1),I(-1),I(1)},5,result));
    session=result[0];
    rmi_vk_device_resources_t proxy;VkDevice device;CHECK(!rmi_vk_device_resources_bind(&proxy,session,&device));
    PFN_vkCreateShaderModule make=(PFN_vkCreateShaderModule)rmi_vk_shader_get_proc("vkCreateShaderModule");
    PFN_vkDestroyShaderModule drop=(PFN_vkDestroyShaderModule)rmi_vk_shader_get_proc("vkDestroyShaderModule");
    PFN_vkCreatePipelineLayout make_layout=(PFN_vkCreatePipelineLayout)rmi_vk_graphics_get_proc("vkCreatePipelineLayout");
    PFN_vkDestroyPipelineLayout drop_layout=(PFN_vkDestroyPipelineLayout)rmi_vk_graphics_get_proc("vkDestroyPipelineLayout");
    PFN_vkCreateGraphicsPipelines make_graphics=(PFN_vkCreateGraphicsPipelines)rmi_vk_graphics_get_proc("vkCreateGraphicsPipelines");
    PFN_vkDestroyPipeline destroy=(PFN_vkDestroyPipeline)rmi_vk_pipeline_get_proc("vkDestroyPipeline");
    CHECK(make&&drop&&make_layout&&drop_layout&&make_graphics&&destroy);
    VkShaderModule vs=VK_NULL_HANDLE,fs=VK_NULL_HANDLE;
    VkShaderModuleCreateInfo si={.sType=VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,.codeSize=sizeof(material_vert),.pCode=material_vert};
    CHECK(make(device,&si,NULL,&vs)==VK_SUCCESS);
    si.codeSize=sizeof(color_frag);si.pCode=color_frag;CHECK(make(device,&si,NULL,&fs)==VK_SUCCESS);
    VkPushConstantRange range={VK_SHADER_STAGE_VERTEX_BIT,0,64};
    VkPipelineLayoutCreateInfo li={.sType=VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,.pushConstantRangeCount=1,.pPushConstantRanges=&range};
    VkPipelineLayout layout=VK_NULL_HANDLE,invalid_layout=VK_NULL_HANDLE;
    CHECK(make_layout(device,&li,NULL,&layout)==VK_SUCCESS&&layout);
    range.size=60;CHECK(make_layout(device,&li,NULL,&invalid_layout)!=VK_SUCCESS&&!invalid_layout);range.size=64;
    VkRenderPass pass=VK_NULL_HANDLE;VkExtent2D extent={0,0};
    CHECK(rmi_vk_managed_render_pass(device,&pass,&extent)==VK_SUCCESS&&pass&&extent.width&&extent.height);
    VkPipelineShaderStageCreateInfo stages[]={
        {.sType=VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,.stage=VK_SHADER_STAGE_VERTEX_BIT,.module=vs,.pName="main"},
        {.sType=VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,.stage=VK_SHADER_STAGE_FRAGMENT_BIT,.module=fs,.pName="main"}};
    VkVertexInputBindingDescription binding={0,24,VK_VERTEX_INPUT_RATE_VERTEX};
    VkVertexInputAttributeDescription attrs[]={{0,0,VK_FORMAT_R32G32B32_SFLOAT,0},{1,0,VK_FORMAT_R32G32B32_SFLOAT,12}};
    VkPipelineVertexInputStateCreateInfo vi={.sType=VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,.vertexBindingDescriptionCount=1,
        .pVertexBindingDescriptions=&binding,.vertexAttributeDescriptionCount=2,.pVertexAttributeDescriptions=attrs};
    VkPipelineInputAssemblyStateCreateInfo ia={.sType=VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,.topology=VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST};
    VkViewport viewport={0,0,(float)extent.width,(float)extent.height,0,1};VkRect2D scissor={{0,0},extent};
    VkPipelineViewportStateCreateInfo vp={.sType=VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,.viewportCount=1,.pViewports=&viewport,
        .scissorCount=1,.pScissors=&scissor};
    VkPipelineRasterizationStateCreateInfo rs={.sType=VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,.polygonMode=VK_POLYGON_MODE_FILL,
        .frontFace=VK_FRONT_FACE_COUNTER_CLOCKWISE,.lineWidth=1};
    VkPipelineMultisampleStateCreateInfo ms={.sType=VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,.rasterizationSamples=VK_SAMPLE_COUNT_1_BIT};
    VkPipelineDepthStencilStateCreateInfo ds={.sType=VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO,.depthCompareOp=VK_COMPARE_OP_ALWAYS};
    VkPipelineColorBlendAttachmentState a={.colorWriteMask=15};
    VkPipelineColorBlendStateCreateInfo cb={.sType=VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,.attachmentCount=1,.pAttachments=&a};
    VkGraphicsPipelineCreateInfo ci={.sType=VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,.stageCount=2,.pStages=stages,.pVertexInputState=&vi,
        .pInputAssemblyState=&ia,.pViewportState=&vp,.pRasterizationState=&rs,.pMultisampleState=&ms,.pDepthStencilState=&ds,
        .pColorBlendState=&cb,.layout=layout,.renderPass=pass,.basePipelineIndex=-1};
    VkPipeline pipeline=VK_NULL_HANDLE,invalid=VK_NULL_HANDLE;
    CHECK(make_graphics(device,VK_NULL_HANDLE,1,&ci,NULL,&pipeline)==VK_SUCCESS&&pipeline);
    viewport.width-=1;CHECK(make_graphics(device,VK_NULL_HANDLE,1,&ci,NULL,&invalid)!=VK_SUCCESS&&!invalid);viewport.width+=1;
    stages[0].pName="not_main";CHECK(make_graphics(device,VK_NULL_HANDLE,1,&ci,NULL,&invalid)!=VK_SUCCESS);stages[0].pName="main";
    drop_layout(device,layout,NULL);CHECK(!rmi_vk_device_resources_status(&proxy));
    CHECK(make_graphics(device,VK_NULL_HANDLE,1,&ci,NULL,&invalid)!=VK_SUCCESS); /* stale layout token, live shaders */
    drop(device,vs,NULL);CHECK(!rmi_vk_device_resources_status(&proxy));drop(device,fs,NULL);CHECK(!rmi_vk_device_resources_status(&proxy));
    const float vertices[]={-.8f,-.8f,.3f,0,1,1, .8f,-.8f,.3f,0,1,1, 0,.8f,.3f,0,1,1};
    const uint16_t indices[]={0,1,2};
    const float mat[]={1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1};
    int64_t p=(int64_t)(uintptr_t)pipeline;
    CHECK(!values(gpu,"vk_surface_acquire",1,(rmi_value_t[]){I(session)},2,image));
    CHECK(!values(gpu,"vk_surface_cmd_begin",1,(rmi_value_t[]){I(session)},1,&cmd));
    CHECK(!values(gpu,"vk_surface_cmd_upload_vertices",3,(rmi_value_t[]){I(session),I(cmd),B(vertices,sizeof(vertices))},1,NULL));
    CHECK(!rmi_vk_upload_indices(gpu,session,cmd,RMI_VK_INDEX_UINT16,indices,3));
    CHECK(!values(gpu,"vk_surface_cmd_begin_render_pass",4,(rmi_value_t[]){I(session),I(cmd),I(p),I(0x000000ff)},1,NULL));
    CHECK(!rmi_vk_draw_indexed(gpu,session,cmd,p,3,1,0,0,0,mat));
    CHECK(!values(gpu,"vk_surface_cmd_end_render_pass",2,(rmi_value_t[]){I(session),I(cmd)},1,NULL));
    CHECK(!values(gpu,"vk_surface_cmd_end",2,(rmi_value_t[]){I(session),I(cmd)},1,NULL));
    CHECK(!values(gpu,"vk_surface_queue_submit",2,(rmi_value_t[]){I(session),I(cmd)},1,NULL));
    CHECK(!values(gpu,"vk_surface_present",2,(rmi_value_t[]){I(session),I(image[0])},1,&serial));
    CHECK(!values(gpu,"vk_surface_wait",2,(rmi_value_t[]){I(session),I(serial)},1,NULL));
    sleep(4);
    destroy(device,pipeline,NULL);CHECK(!rmi_vk_device_resources_status(&proxy));
    CHECK(!rmi_vk_device_resources_unbind(&proxy));
    CHECK(!values(gpu,"vk_surface_close",1,(rmi_value_t[]){I(session)},1,NULL));
    puts("VK_GRAPHICS_STANDARD PASS");return 0;
fail:
    if(session)values(gpu,"vk_surface_close",1,(rmi_value_t[]){I(session)},1,NULL);
    return 1;
}
