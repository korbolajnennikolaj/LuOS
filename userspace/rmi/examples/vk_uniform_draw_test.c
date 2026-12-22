/* SPDX-License-Identifier: MIT */
#include <rmi/vk_draw_descriptors.h>
#include <rmi/vk_shader_standard.h>
#include <rmi/vk_graphics_standard.h>
#include "../tests/vk_spirv/material.h"
#include "../tests/vk_spirv/uniform.h"
#include <stdio.h>
#include <unistd.h>
#define CHECK(x) do {if(!(x)){printf("VK UNIFORM FAIL line=%d status=%d cmd=%d\n",__LINE__,p.status,c.status);goto fail;}}while(0)
static int numbers(rmi_space_t gpu,const char *name,rmi_value_t *a,int nargs,int64_t *v,int want){
    rmi_value_t r[5]={0};int n=0,status=rmi_call(gpu,name,a,nargs,r,5,&n);
    if(!status){if(n!=want)status=RMI_ERR_PROTO;else for(int i=0;i<n;++i){if(r[i].type!=RMI_INT){status=RMI_ERR_PROTO;break;}if(v)v[i]=r[i].u.i;}}
    if(status)printf("%s returned %d\n",name,status);
    return status;
}
#define N(v) rmi_vk_draw_int(v)
#define B(v) rmi_vk_draw_bytes(v,sizeof(v))
int main(void){
    rmi_vk_device_resources_t p={0};rmi_vk_standard_command_t c={0};
    rmi_space_t gpu=rmi_import(RMI_NAMED,"gpu");int64_t session=0,open[5],im[2],cmd=0,serial=0;
    VkDevice d=VK_NULL_HANDLE;VkCommandBuffer command=VK_NULL_HANDLE;
    CHECK(gpu&&!numbers(gpu,"vk_surface_open",(rmi_value_t[]){N(1),N(-1),N(-1),N(1)},4,open,5));
    session=open[0];CHECK(!rmi_vk_device_resources_bind(&p,session,&d));
    VkBuffer buffer=VK_NULL_HANDLE;VkDeviceMemory memory=VK_NULL_HANDLE;
    VkBufferCreateInfo bi={.sType=VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,.size=16,
        .usage=VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,.sharingMode=VK_SHARING_MODE_EXCLUSIVE};
    CHECK(rmi_vk_device_CreateBuffer(d,&bi,NULL,&buffer)==VK_SUCCESS);
    VkMemoryRequirements req={0};rmi_vk_device_GetBufferMemoryRequirements(d,buffer,&req);
    CHECK(!p.status&&req.memoryTypeBits&&req.size>=16);
    unsigned type=0;while(!(req.memoryTypeBits&(1u<<type)))++type;
    VkMemoryAllocateInfo mi={.sType=VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,.allocationSize=req.size,.memoryTypeIndex=type};
    CHECK(rmi_vk_device_AllocateMemory(d,&mi,NULL,&memory)==VK_SUCCESS);
    CHECK(rmi_vk_device_BindBufferMemory(d,buffer,memory,0)==VK_SUCCESS);
    const float tint[]={0.2f,0.7f,0.4f,1.f};
    CHECK(!rmi_vk_device_resources_write(d,memory,0,tint,sizeof(tint)));
    VkDescriptorSetLayoutBinding binding={.binding=1,.descriptorType=VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,.descriptorCount=1,.stageFlags=VK_SHADER_STAGE_FRAGMENT_BIT};
    VkDescriptorSetLayoutCreateInfo li={.sType=VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,.bindingCount=1,.pBindings=&binding};
    VkDescriptorSetLayout l=VK_NULL_HANDLE;CHECK(rmi_vk_device_CreateDescriptorSetLayout(d,&li,NULL,&l)==VK_SUCCESS);
    VkDescriptorPoolSize ps={.type=VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,.descriptorCount=1};
    VkDescriptorPoolCreateInfo pi={.sType=VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,.flags=VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT,
       .maxSets=1,.poolSizeCount=1,.pPoolSizes=&ps};
    VkDescriptorPool pool=VK_NULL_HANDLE;CHECK(rmi_vk_device_CreateDescriptorPool(d,&pi,NULL,&pool)==VK_SUCCESS);
    VkDescriptorSetAllocateInfo ai={.sType=VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,.descriptorPool=pool,.descriptorSetCount=1,.pSetLayouts=&l};
    VkDescriptorSet set=VK_NULL_HANDLE;CHECK(rmi_vk_device_AllocateDescriptorSets(d,&ai,&set)==VK_SUCCESS);
    VkDescriptorBufferInfo binfo={.buffer=buffer,.range=16};
    VkWriteDescriptorSet w={.sType=VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,.dstSet=set,.dstBinding=1,
        .descriptorCount=1,.descriptorType=VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,.pBufferInfo=&binfo};
    rmi_vk_device_UpdateDescriptorSets(d,1,&w,0,NULL);CHECK(!p.status);
    VkShaderModule vs=VK_NULL_HANDLE,fs=VK_NULL_HANDLE;
    VkShaderModuleCreateInfo si={.sType=VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,.codeSize=sizeof(material_vert),.pCode=material_vert};
    CHECK(rmi_vk_standard_CreateShaderModule(d,&si,NULL,&vs)==VK_SUCCESS);
    si.codeSize=sizeof(uniform_frag);si.pCode=uniform_frag;
    CHECK(rmi_vk_standard_CreateShaderModule(d,&si,NULL,&fs)==VK_SUCCESS);
    rmi_vk_pipeline_state_t state={.version=RMI_VK_PIPELINE_STATE_VERSION,.topology=VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
        .depth_test=1,.depth_write=1,.compare_op=VK_COMPARE_OP_LESS,.cull_mode=VK_CULL_MODE_NONE,.front_face=VK_FRONT_FACE_COUNTER_CLOCKWISE,
        .src_color=VK_BLEND_FACTOR_ONE,.dst_color=VK_BLEND_FACTOR_ZERO,.color_op=VK_BLEND_OP_ADD,
        .src_alpha=VK_BLEND_FACTOR_ONE,.dst_alpha=VK_BLEND_FACTOR_ZERO,.alpha_op=VK_BLEND_OP_ADD,.write_mask=15};
    VkPipeline prior=VK_NULL_HANDLE;
    CHECK(rmi_vk_create_uniform_pipeline(d,vs,fs,&state,l,&prior)==VK_SUCCESS&&prior);
    rmi_vk_standard_DestroyPipeline(d,prior,NULL);CHECK(!p.status);
    PFN_vkCreatePipelineLayout create_layout=(PFN_vkCreatePipelineLayout)rmi_vk_graphics_get_proc("vkCreatePipelineLayout");
    PFN_vkDestroyPipelineLayout destroy_layout=(PFN_vkDestroyPipelineLayout)rmi_vk_graphics_get_proc("vkDestroyPipelineLayout");
    PFN_vkCreateGraphicsPipelines create_pipeline=(PFN_vkCreateGraphicsPipelines)rmi_vk_graphics_get_proc("vkCreateGraphicsPipelines");
    CHECK(create_layout&&destroy_layout&&create_pipeline);
    VkPushConstantRange pc={.stageFlags=VK_SHADER_STAGE_VERTEX_BIT,.offset=0,.size=64};
    VkPipelineLayoutCreateInfo pli={.sType=VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,.setLayoutCount=1,.pSetLayouts=&l,.pushConstantRangeCount=1,.pPushConstantRanges=&pc};
    VkPipelineLayout public_layout=VK_NULL_HANDLE,incompatible=VK_NULL_HANDLE;
    CHECK(create_layout(d,&pli,NULL,&public_layout)==VK_SUCCESS&&public_layout);
    pli.setLayoutCount=0;pli.pSetLayouts=NULL;
    CHECK(create_layout(d,&pli,NULL,&incompatible)==VK_SUCCESS&&incompatible);
    VkRenderPass pass=VK_NULL_HANDLE;VkExtent2D extent={0};
    CHECK(rmi_vk_managed_render_pass(d,&pass,&extent)==VK_SUCCESS&&pass&&extent.width&&extent.height);
    VkPipelineShaderStageCreateInfo stages[]={
        {.sType=VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,.stage=VK_SHADER_STAGE_VERTEX_BIT,.module=vs,.pName="main"},
        {.sType=VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,.stage=VK_SHADER_STAGE_FRAGMENT_BIT,.module=fs,.pName="main"}};
    VkVertexInputBindingDescription vbind={.binding=0,.stride=24,.inputRate=VK_VERTEX_INPUT_RATE_VERTEX};
    VkVertexInputAttributeDescription attrs[]={{.location=0,.binding=0,.format=VK_FORMAT_R32G32B32_SFLOAT,.offset=0},
        {.location=1,.binding=0,.format=VK_FORMAT_R32G32B32_SFLOAT,.offset=12}};
    VkPipelineVertexInputStateCreateInfo vi={.sType=VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
        .vertexBindingDescriptionCount=1,.pVertexBindingDescriptions=&vbind,.vertexAttributeDescriptionCount=2,.pVertexAttributeDescriptions=attrs};
    VkPipelineInputAssemblyStateCreateInfo ia={.sType=VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,.topology=VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST};
    VkViewport viewport={.width=(float)extent.width,.height=(float)extent.height,.minDepth=0,.maxDepth=1};
    VkRect2D scissor={.extent=extent};
    VkPipelineViewportStateCreateInfo vp={.sType=VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,.viewportCount=1,
        .pViewports=&viewport,.scissorCount=1,.pScissors=&scissor};
    VkPipelineRasterizationStateCreateInfo rs={.sType=VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,.polygonMode=VK_POLYGON_MODE_FILL,
        .cullMode=VK_CULL_MODE_NONE,.frontFace=VK_FRONT_FACE_COUNTER_CLOCKWISE,.lineWidth=1};
    VkPipelineMultisampleStateCreateInfo ms={.sType=VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,.rasterizationSamples=VK_SAMPLE_COUNT_1_BIT};
    VkPipelineDepthStencilStateCreateInfo ds={.sType=VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO,.depthTestEnable=VK_TRUE,
        .depthWriteEnable=VK_TRUE,.depthCompareOp=VK_COMPARE_OP_LESS};
    VkPipelineColorBlendAttachmentState blend={.srcColorBlendFactor=VK_BLEND_FACTOR_ONE,.dstColorBlendFactor=VK_BLEND_FACTOR_ZERO,.colorBlendOp=VK_BLEND_OP_ADD,
        .srcAlphaBlendFactor=VK_BLEND_FACTOR_ONE,.dstAlphaBlendFactor=VK_BLEND_FACTOR_ZERO,.alphaBlendOp=VK_BLEND_OP_ADD,.colorWriteMask=15};
    VkPipelineColorBlendStateCreateInfo cb={.sType=VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,.attachmentCount=1,.pAttachments=&blend};
    VkGraphicsPipelineCreateInfo gi={.sType=VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,.stageCount=2,.pStages=stages,
        .pVertexInputState=&vi,.pInputAssemblyState=&ia,.pViewportState=&vp,.pRasterizationState=&rs,.pMultisampleState=&ms,
        .pDepthStencilState=&ds,.pColorBlendState=&cb,.layout=incompatible,.renderPass=pass,.basePipelineIndex=-1};
    VkPipeline pipeline=VK_NULL_HANDLE;
    CHECK(create_pipeline(d,VK_NULL_HANDLE,1,&gi,NULL,&pipeline)!=VK_SUCCESS&&!pipeline);
    destroy_layout(d,incompatible,NULL);CHECK(!p.status);
    CHECK(create_pipeline(d,VK_NULL_HANDLE,1,&gi,NULL,&pipeline)!=VK_SUCCESS&&!pipeline);
    gi.layout=public_layout;
    CHECK(create_pipeline(d,VK_NULL_HANDLE,1,&gi,NULL,&pipeline)==VK_SUCCESS&&pipeline);
    const float vertices[]={-0.8f,-0.75f,0.4f,1,0,0,0.8f,-0.75f,0.4f,0,1,0,0,0.8f,0.4f,0,0,1};
    const float matrix[]={1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1};
    CHECK(!numbers(gpu,"vk_surface_acquire",(rmi_value_t[]){N(session)},1,im,2));
    CHECK(!numbers(gpu,"vk_surface_cmd_begin",(rmi_value_t[]){N(session)},1,&cmd,1));
    CHECK(!numbers(gpu,"vk_surface_cmd_upload_vertices",(rmi_value_t[]){N(session),N(cmd),B(vertices)},3,NULL,1));
    CHECK(!numbers(gpu,"vk_surface_cmd_begin_render_pass",(rmi_value_t[]){N(session),N(cmd),N((intptr_t)pipeline),N(0x102040ff)},4,NULL,1));
    CHECK(!rmi_vk_standard_command_bind(&c,gpu,session,cmd,(int64_t)(uintptr_t)pipeline,matrix,&command));
    PFN_vkCmdDraw draw=rmi_vk_standard_CmdDraw;
    PFN_vkCmdBindDescriptorSets bind=(PFN_vkCmdBindDescriptorSets)rmi_vk_draw_descriptors_get_proc("vkCmdBindDescriptorSets");
    CHECK(bind);
    draw(command,3,1,0,0);CHECK(rmi_vk_standard_command_status(&c)!=RMI_OK);
    bind(command,VK_PIPELINE_BIND_POINT_GRAPHICS,incompatible,0,1,&set,0,NULL);
    CHECK(rmi_vk_standard_command_status(&c)!=RMI_OK);
    bind(command,VK_PIPELINE_BIND_POINT_GRAPHICS,public_layout,0,1,&set,0,NULL);
    CHECK(!rmi_vk_standard_command_status(&c));
    rmi_vk_device_UpdateDescriptorSets(d,1,&w,0,NULL);CHECK(p.status==RMI_ERR_BUSY);
    CHECK(rmi_vk_device_FreeDescriptorSets(d,pool,1,&set)!=VK_SUCCESS&&p.status==RMI_ERR_BUSY);
    draw(command,3,1,0,0);CHECK(!rmi_vk_standard_command_status(&c));
    rmi_vk_standard_command_unbind(&c);
    CHECK(!numbers(gpu,"vk_surface_cmd_end_render_pass",(rmi_value_t[]){N(session),N(cmd)},2,NULL,1));
    CHECK(!numbers(gpu,"vk_surface_cmd_end",(rmi_value_t[]){N(session),N(cmd)},2,NULL,1));
    CHECK(!numbers(gpu,"vk_surface_queue_submit",(rmi_value_t[]){N(session),N(cmd)},2,NULL,1));
    CHECK(!numbers(gpu,"vk_surface_present",(rmi_value_t[]){N(session),N(im[0])},2,&serial,1));
    CHECK(!numbers(gpu,"vk_surface_wait",(rmi_value_t[]){N(session),N(serial)},2,NULL,1));
    sleep(3);
    /* Close drops retained recording, pipeline and descriptor references
     * in dependency order, including all managed resources. */
    CHECK(!rmi_vk_draw_call(gpu,"vk_surface_close",(rmi_value_t[]){N(session)},1));session=0;
    CHECK(!rmi_vk_device_resources_unbind(&p));
    puts("VK UNIFORM DRAW PASS");return 0;
fail:
    if(session)rmi_vk_draw_call(gpu,"vk_surface_close",(rmi_value_t[]){N(session)},1);
    return 1;
}
