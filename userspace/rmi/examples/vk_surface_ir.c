/* SPDX-License-Identifier: MIT */
/* A normal LuOS RMI executable with client geometry, transform and draw
 * commands; all Vulkan handles stay inside the managed renderer. */
#include <rmi.h>
#include <stdio.h>
#include <stdint.h>
#include <string.h>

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
    if(argc!=4||strcmp(argv[1],"--fullscreen")||index_of(argv[2])<0||index_of(argv[3])<0){
        printf("usage: vk_surface_ir --fullscreen DEVICE MONITOR\n");return 2;}
    rmi_space_t gpu=rmi_import(RMI_NAMED,"gpu");
    int64_t result[5],pipe,session,cmd,image[2],serial;
    if(call(gpu,"vk_surface_open",4,(rmi_value_t[]){num(1),num(index_of(argv[2])),num(index_of(argv[3])),num(1)},5,result))return 1;
    session=result[0];
    /* VFR1: r = 1 - input blue; g = input red; b = input green; a = 1.
     * The kernel generates trusted fragment SPIR-V from this expression. */
    const uint8_t ir[]={'V','F','R','1',2,4,0,1,3,0,0,0,
        1,0,0,0,0,0,128,63, /* CONST 1.0 -> register 3 */
        3,3,2,0,0,0,0,0};   /* SUB reg3-reg2 -> register 4 */
    int rc=call(gpu,"vk_surface_pipeline_create_ir",2,(rmi_value_t[]){num(session),bytes(ir,sizeof(ir))},1,&pipe);
    /* Two user-defined triangles (position XYZ, color RGB).
     * Vertex z in [0,1] and differing depths demonstrate real rasterization. */
    const float vertices[]={
       -0.75f,-0.65f,0.65f,1,0,0, 0.75f,-0.65f,0.65f,0,1,0, 0,0.75f,0.65f,0,0,1,
       -0.35f,-0.25f,0.25f,1,1,0, 0.65f,-0.25f,0.25f,0,1,1, 0.15f,0.65f,0.25f,1,0,1
    };
    int frames=0;
    for(;!rc&&frames<120;++frames){
        float shift=(float)((frames%60)-30)/100.f;
        float mat[]={1,0,0,0,0,1,0,0,0,0,1,0,shift,0,0,1};
        rc=call(gpu,"vk_surface_acquire",1,(rmi_value_t[]){num(session)},2,image) ||
           call(gpu,"vk_surface_cmd_begin",1,(rmi_value_t[]){num(session)},1,&cmd) ||
           call(gpu,"vk_surface_cmd_upload_vertices",3,(rmi_value_t[]){num(session),num(cmd),bytes(vertices,sizeof(vertices))},1,NULL) ||
           call(gpu,"vk_surface_cmd_begin_render_pass",4,(rmi_value_t[]){num(session),num(cmd),num(pipe),num(0x102040ff)},1,NULL) ||
           call(gpu,"vk_surface_cmd_draw",6,(rmi_value_t[]){num(session),num(cmd),num(pipe),num(0),num(6),bytes(mat,sizeof(mat))},1,NULL) ||
           call(gpu,"vk_surface_cmd_end_render_pass",2,(rmi_value_t[]){num(session),num(cmd)},1,NULL) ||
           call(gpu,"vk_surface_cmd_end",2,(rmi_value_t[]){num(session),num(cmd)},1,NULL) ||
           call(gpu,"vk_surface_queue_submit",2,(rmi_value_t[]){num(session),num(cmd)},1,NULL) ||
           call(gpu,"vk_surface_present",2,(rmi_value_t[]){num(session),num(image[0])},1,&serial) ||
           call(gpu,"vk_surface_wait",2,(rmi_value_t[]){num(session),num(serial)},1,NULL);
    }
    int closed=call(gpu,"vk_surface_close",1,(rmi_value_t[]){num(session)},1,NULL);
    printf("Vulkan expression draw: %d/120 flips; error %d, close %d\n",frames,rc,closed);
    return rc||closed||frames!=120;
}
