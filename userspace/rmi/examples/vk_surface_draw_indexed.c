/* SPDX-License-Identifier: MIT */
/* A normal LuOS RMI executable with client geometry, transform and draw
 * commands; all Vulkan handles stay inside the managed renderer. */
#include <rmi.h>
#include <rmi/vk_surface_draw.h>
#include <rmi/process.h>
#include <rmi/vk_surface_shader.h>
#include "../tests/vk_spirv/material.h"

#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>

static rmi_value_t num(int64_t v){return (rmi_value_t){.type=RMI_INT,.u.i=v};}
static rmi_value_t bytes(const void *p,uint32_t n){return (rmi_value_t){.type=RMI_BYTES,.u.b={.data=(uint8_t*)p,.len=n}};}
static int index_of(const char *s){
    int v=0;if(!*s)return -1;
    for(;*s;++s){if(*s<'0'||*s>'9'||v>100)return -1;v=10*v+*s-'0';}return v;
}
static int call(rmi_space_t gpu,const char *name,int n,rmi_value_t *args,int want,int64_t *out){
    rmi_value_t r[5]={0};int got=0,rc=rmi_call(gpu,name,args,n,r,5,&got);
    if(rc||got!=want){printf("%s failed (%d, %d results)\n",name,rc,got);rmi_arena_reset();return 1;}
    for(int i=0;i<got;++i){if(r[i].type!=RMI_INT){rmi_arena_reset();return 1;}if(out)out[i]=r[i].u.i;}
    rmi_arena_reset();return 0;
}
int main(int argc,char **argv){
    if(argc==3&&!strcmp(argv[1],"--deny-foreign-session")){
        int64_t session=0;
        for(const char *p=argv[2];*p;++p){if(*p<'0'||*p>'9'||session>(INT64_MAX-(*p-'0'))/10)return 2;session=session*10+(*p-'0');}
        rmi_space_t gpu=rmi_import(RMI_NAMED,"gpu");
        if(!gpu||session<=0)return 2;
        rmi_value_t a=num(session),r={0};int n=0;
        int rc=rmi_call(gpu,"vk_surface_close",&a,1,&r,1,&n);
        printf("foreign owner close: %d\n",rc);
        return rc==RMI_ERR_NOENT||rc==RMI_ERR_ACCESS?0:1;
    }
    int spv=argc==2&&!strcmp(argv[1],"--software-spirv");
    int sw=spv || (argc==2&&!strcmp(argv[1],"--software"));
    if(!sw&&(argc!=4||strcmp(argv[1],"--fullscreen")||index_of(argv[2])<0||index_of(argv[3])<0)){
        printf("usage: vk_surface_draw_indexed --software | --fullscreen DEVICE MONITOR\n");return 2;}
    rmi_space_t gpu=rmi_import(RMI_NAMED,"gpu");
    int64_t result[5],pipe=0,session,cmd,image[2],serial;
    if(call(gpu,"vk_surface_open",4,(rmi_value_t[]){num(1),num(sw?-1:index_of(argv[2])),num(sw?-1:index_of(argv[3])),num(1)},5,result))return 1;
    session=result[0];
    char token[32];snprintf(token,sizeof(token),"%lld",(long long)session);
    char *args[]={"--deny-foreign-session",token,NULL};
    int status=1,pid=rmi_process_spawn(argv[0],args);
    int rc=pid<0||rmi_process_wait(pid,&status)!=pid||status!=0;
    if(!rc && spv) {
        uint32_t invalid[sizeof(material_frag)/4];memcpy(invalid,material_frag,sizeof(invalid));
        invalid[0]=0;
        if(!rmi_vk_surface_create_shader_pipeline(gpu,session,material_vert,sizeof(material_vert),invalid,sizeof(invalid),2,2,&pipe)) rc=1;
        memcpy(invalid,material_frag,sizeof(invalid));
        /* OpStore's value must have the pointee type. This respects the
         * bounded opcode policy but fails the Khronos semantic validator. */
        for(size_t p=5;p<sizeof(invalid)/4;p+=invalid[p]>>16)
            if((invalid[p]&65535u)==62) {invalid[p+2]=invalid[p+1];break;}
        if(!rc && !rmi_vk_surface_create_shader_pipeline(gpu,session,material_vert,sizeof(material_vert),invalid,sizeof(invalid),2,2,&pipe)) rc=1;
        if(!rc) rc=rmi_vk_surface_create_shader_pipeline(gpu,session,material_vert,sizeof(material_vert),material_frag,sizeof(material_frag),2,2,&pipe);
    } else if(!rc) rc=rmi_vk_pipeline_texture(gpu,session,2,2,&pipe);
    const uint8_t rgba[]={255,0,255,255, 0,255,0,255, 0,255,255,255, 255,255,0,255};
    /* Two triangles, XYZ with RG used as texture coordinates. */
    const float vertices[]={
       -0.75f,-0.65f,0.65f,1,0,0, 0.75f,-0.65f,0.65f,0,1,0, 0,0.75f,0.65f,0,0,1,
       -0.35f,-0.25f,0.25f,1,1,0, 0.65f,-0.25f,0.25f,0,1,1, 0.15f,0.65f,0.25f,1,0,1
    };
    int frames=0;
    for(;!rc&&frames<2;++frames){
        float shift=(float)((frames%60)-30)/100.f;
        float mat[]={1,0,0,0,0,1,0,0,0,0,1,0,shift,0,0,1};
        const uint16_t indices16[]={1,2,3,4,5,6};
        const uint32_t indices32[]={1,2,3,4,5,6};
        rc=call(gpu,"vk_surface_acquire",1,(rmi_value_t[]){num(session)},2,image) ||
           call(gpu,"vk_surface_cmd_begin",1,(rmi_value_t[]){num(session)},1,&cmd) ||
           call(gpu,"vk_surface_cmd_upload_vertices",3,(rmi_value_t[]){num(session),num(cmd),bytes(vertices,sizeof(vertices))},1,NULL) ||
           rmi_vk_upload_texture(gpu,session,cmd,rgba,2,2) ||
           rmi_vk_upload_indices(gpu,session,cmd,frames?RMI_VK_INDEX_UINT32:RMI_VK_INDEX_UINT16,frames?(const void*)indices32:(const void*)indices16,6) ||
           call(gpu,"vk_surface_cmd_begin_render_pass",4,(rmi_value_t[]){num(session),num(cmd),num(pipe),num(0x102040ff)},1,NULL) ||
           !rmi_vk_draw_indexed(gpu,session,cmd,pipe,6,1,0,-2,0,mat) || /* index underflow rejected */
           !rmi_vk_draw_indexed(gpu,session,cmd,pipe,6,1,1,-1,0,mat) || /* out of range */
           !rmi_vk_draw_indexed(gpu,session,cmd+1,pipe,6,1,0,-1,0,mat) || /* invalid command token */
           rmi_vk_draw_indexed(gpu,session,cmd,pipe,6,2,0,-1,1,mat) ||
           call(gpu,"vk_surface_cmd_end_render_pass",2,(rmi_value_t[]){num(session),num(cmd)},1,NULL) ||
           call(gpu,"vk_surface_cmd_end",2,(rmi_value_t[]){num(session),num(cmd)},1,NULL) ||
           call(gpu,"vk_surface_queue_submit",2,(rmi_value_t[]){num(session),num(cmd)},1,NULL) ||
           call(gpu,"vk_surface_present",2,(rmi_value_t[]){num(session),num(image[0])},1,&serial) ||
           call(gpu,"vk_surface_wait",2,(rmi_value_t[]){num(session),num(serial)},1,NULL);
    }
    if(!rc)sleep(2);
    int closed=call(gpu,"vk_surface_close",1,(rmi_value_t[]){num(session)},1,NULL);
    printf("Vulkan draw: %d/2 indexed flips; error %d, close %d\n",frames,rc,closed);
    if(spv && !rc && !closed && frames==2) puts("SPIRV_VALIDATED_MATERIAL PASS");
    return rc||closed||frames!=2;
}
