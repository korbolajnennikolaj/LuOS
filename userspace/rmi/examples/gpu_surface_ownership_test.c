/* SPDX-License-Identifier: MIT */
#include <rmi.h>
#include <rmi/gl_standard.h>
#include <rmi/process.h>
#include <stdio.h>
#include <string.h>

#define CHECK(x) do { if (!(x)) { printf("GPU_OWNERSHIP FAIL line %d\n", __LINE__); return 1; } } while (0)
static rmi_value_t num(int64_t v){return (rmi_value_t){.type=RMI_INT,.u.i=v};}
static rmi_value_t str(const char *v){return (rmi_value_t){.type=RMI_STR,.u.s=v};}
static rmi_value_t bytes(void *p,uint32_t n){return (rmi_value_t){.type=RMI_BYTES,.u.b={.data=p,.len=n}};}
static int rpc(rmi_space_t gpu,const char *name,int n,rmi_value_t *args,int64_t *value){
    rmi_value_t out[5]={0};int got=0;
    int r=rmi_call(gpu,name,args,n,out,5,&got);
    if (!r && value) {if(got<1 || out[0].type!=RMI_INT) r=RMI_ERR_PROTO;else *value=out[0].u.i;}
    rmi_arena_reset();return r;
}
static int make(rmi_space_t gpu,const char *name,int64_t *token){
    return rpc(gpu,name,4,(rmi_value_t[]){num(1),num(-1),num(-1),num(1)},token);
}
static int one(rmi_space_t gpu,const char *name,int64_t token){return rpc(gpu,name,1,(rmi_value_t[]){num(token)},NULL);}
static int child(rmi_space_t gpu,const char *mode,const char *token){
    int64_t h=0;for(;*token;++token){CHECK(*token>='0'&&*token<='9'&&h<=900000000000000000LL);h=h*10+(*token-'0');}
    if(!strcmp(mode,"gl")) {
        CHECK(one(gpu,"gl_surface_acquire",h)==RMI_ERR_NOENT);
        CHECK(one(gpu,"gl_surface_present",h)==RMI_ERR_NOENT);
        CHECK(one(gpu,"gl_surface_close",h)==RMI_ERR_NOENT);
        CHECK(make(gpu,"gl_surface_open",NULL)==RMI_ERR_BUSY);
        CHECK(make(gpu,"vk_surface_open",NULL)!=RMI_OK);
    } else {
        CHECK(one(gpu,"vk_surface_acquire",h)==RMI_ERR_NOENT);
        CHECK(one(gpu,"vk_surface_close",h)==RMI_ERR_NOENT);
        CHECK(make(gpu,"vk_surface_open",NULL)==RMI_ERR_BUSY);
        CHECK(make(gpu,"gl_surface_open",NULL)!=RMI_OK);
    }
    CHECK(rpc(gpu,"call_vk_graph",4,(rmi_value_t[]){num(0),str("vkGetPhysicalDeviceProperties2"),bytes(NULL,0),bytes(NULL,0)},NULL)==RMI_ERR_ACCESS);
    return 0;
}
static int check_child(const char *path,const char *mode,int64_t h){
    char buf[32];snprintf(buf,sizeof(buf),"%lld",(long long)h);
    char *args[]={"child",(char*)mode,buf,NULL};
    int status=1,pid=rmi_process_spawn(path,args);
    return pid>0 && rmi_process_wait(pid,&status)==pid && status==0;
}
int main(int argc,char **argv){
    rmi_space_t gpu=rmi_import(RMI_NAMED,"gpu");
    if(argc==4&&!strcmp(argv[1],"child")) return child(gpu,argv[2],argv[3]);
    int64_t gl=0,vk=0;
    CHECK(make(gpu,"gl_surface_open",&gl)==0 && gl>0);
    CHECK(make(gpu,"gl_surface_open",NULL)==RMI_ERR_BUSY);
    CHECK(check_child(argv[0],"gl",gl));
    CHECK(one(gpu,"gl_surface_acquire",gl)==0);
    CHECK(one(gpu,"gl_surface_close",gl)==0);
    CHECK(one(gpu,"gl_surface_acquire",gl)==RMI_ERR_NOENT);
    CHECK(make(gpu,"vk_surface_open",&vk)==0 && vk>0);
    CHECK(make(gpu,"vk_surface_open",NULL)==RMI_ERR_BUSY);
    CHECK(check_child(argv[0],"vk",vk));
    CHECK(one(gpu,"vk_surface_acquire",vk)==0);
    CHECK(one(gpu,"vk_surface_close",vk)==0);
    CHECK(one(gpu,"vk_surface_acquire",vk)==RMI_ERR_NOENT);
    rmi_gl_context_t ctx;
    CHECK(rmi_gl_context_open(&ctx,gpu,-1,-1,0)==0);
    CHECK(rmi_gl_make_current(&ctx)==0);
    glClearColor(0,1,0,1);glClear(GL_COLOR_BUFFER_BIT);
    GLubyte out[4]={0};glReadPixels(0,0,1,1,GL_RGBA,GL_UNSIGNED_BYTE,out);
    CHECK(out[0]==0&&out[1]==255&&out[2]==0&&out[3]==255);
    CHECK(rmi_gl_context_close(&ctx)==0);
    puts("GPU_OWNERSHIP PASS");return 0;
}
