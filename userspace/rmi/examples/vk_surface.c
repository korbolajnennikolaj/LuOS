/* SPDX-License-Identifier: MIT */
/* Freestanding LuOS RMI executable; no Linux ABI/Vulkan loader in app. */
#include <rmi.h>
#include <stdio.h>
#include <stdint.h>
#include <string.h>

static rmi_value_t num(int64_t v) { return (rmi_value_t){.type=RMI_INT,.u.i=v}; }
static int index_of(const char *s) {
    int v=0;if(!*s)return -1;
    for(;*s;++s) {if(*s<'0'||*s>'9'||v>100)return -1;v=10*v+*s-'0';}
    return v;
}
static int invoke(rmi_space_t gpu,const char *name,int n,const int64_t *a,int want,int64_t *ret) {
    rmi_value_t args[5],values[5]={0};
    for(int i=0;i<n;++i)args[i]=num(a[i]);
    int got=0,rc=rmi_call(gpu,name,args,n,values,5,&got);
    if(rc||got!=want) {printf("%s failed (RMI %d, results %d)\n",name,rc,got);return 1;}
    for(int i=0;i<got;++i) {
        if(values[i].type!=RMI_INT) return 1;
        if(ret)ret[i]=values[i].u.i;
    }
    return 0;
}
int main(int argc,char **argv) {
    if(argc!=4||strcmp(argv[1],"--fullscreen")||index_of(argv[2])<0||index_of(argv[3])<0) {
        printf("usage: vk_surface --fullscreen DEVICE MONITOR\n");return 2;
    }
    rmi_space_t gpu=rmi_import(RMI_NAMED,"gpu");
    int64_t result[5],session,off,image[2],cmd,serial;
    if(invoke(gpu,"vk_surface_open",4,(int64_t[]){1,index_of(argv[2]),index_of(argv[3]),1},5,result)) return 1;
    session=result[0];
    printf("Vulkan DMA-BUF surface %dx%d, %d images; test clear and GPU copy\n",
        (int)result[1],(int)result[2],(int)result[4]);
    int frames=0,rc=invoke(gpu,"vk_surface_image_create",1,&session,1,&off);
    for(;!rc&&frames<120;++frames) {
        uint32_t color=((uint32_t)(frames%4)*64<<24)|0x2080ffu;
        rc=invoke(gpu,"vk_surface_acquire",1,&session,2,image) ||
           invoke(gpu,"vk_surface_cmd_begin",1,&session,1,&cmd);
        if(rc)break;
        int64_t target=(frames&1)?off:image[0];
        rc=invoke(gpu,"vk_surface_cmd_clear_color_image",4,(int64_t[]){session,cmd,target,color},1,NULL);
        if(!rc&&(frames&1))rc=invoke(gpu,"vk_surface_cmd_copy_image",4,(int64_t[]){session,cmd,off,image[0]},1,NULL);
        if(rc)break;
        rc=invoke(gpu,"vk_surface_cmd_end",2,(int64_t[]){session,cmd},1,NULL)||
           invoke(gpu,"vk_surface_queue_submit",2,(int64_t[]){session,cmd},1,NULL)||
           invoke(gpu,"vk_surface_present",2,(int64_t[]){session,image[0]},1,&serial)||
           invoke(gpu,"vk_surface_wait",2,(int64_t[]){session,serial},1,NULL);
    }
    int closed=invoke(gpu,"vk_surface_close",1,&session,1,NULL);
    printf("Vulkan completed flips %d/120; result %d, close %d\n",frames,rc,closed);
    return rc||closed||frames!=120;
}
