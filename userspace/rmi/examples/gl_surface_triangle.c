// SPDX-License-Identifier: MIT
/* Real programmable GL calls on a native RMI process; no bundled shader or
 * triangle encoder in the kernel. Run only on an explicitly selected output. */
#include <rmi/gl_surface.h>
#include <stdio.h>
#include <stdlib.h>

static rmi_gl_surface_t s;
static uint8_t wire[2048];
static rmi_gl_args_t args;
static int failed;
static void reset(void){rmi_gl_args_init(&args,wire,sizeof(wire));}
static uint64_t call(const char *name,uint32_t expected){
    uint64_t ret=0;uint32_t n=0;
    if(failed)return 0;
    int r=rmi_gl_surface_call(&s,name,&args,&ret,sizeof(ret),&n);
    if(r||n!=expected){printf("%s: %d, %u bytes (expected %u)\n",name,r,n,expected);failed=1;}
    return ret;
}
static uint64_t ints(const char *name,uint32_t ret,const uint64_t *v,unsigned n){
    reset();for(unsigned i=0;i<n;i++)rmi_gl_arg_int(&args,v[i]);return call(name,ret);
}
#define GL0(name,ret) ints(name,ret,NULL,0)
#define GLI(name,ret,...) ints(name,ret,(uint64_t[]){__VA_ARGS__},sizeof((uint64_t[]){__VA_ARGS__})/8)
static uint32_t gen(const char *name){reset();rmi_gl_arg_int(&args,1);rmi_gl_arg_out(&args,4);return (uint32_t)call(name,4);}
static uint32_t shader(uint32_t type,const char *source){
    uint32_t sh=(uint32_t)GLI("glCreateShader",8,type);
    uint8_t packed[512]={0};uint32_t offset=8,n=(uint32_t)strlen(source)+1;
    if(n>sizeof(packed)-8){failed=1;return 0;}
    memcpy(packed,&offset,4);memcpy(packed+8,source,n);
    reset();rmi_gl_arg_int(&args,sh);rmi_gl_arg_int(&args,1);
    rmi_gl_arg_bytes(&args,packed,n+8);rmi_gl_arg_null(&args);call("glShaderSource",0);
    GLI("glCompileShader",0,sh);
    reset();rmi_gl_arg_int(&args,sh);rmi_gl_arg_int(&args,0x8b81);rmi_gl_arg_out(&args,4);
    if(!call("glGetShaderiv",4)){puts("shader compile failed");failed=1;}
    return sh;
}
static int index_of(const char *s){
    int v=0;if(!*s)return -1;
    for(;*s;s++){if(*s<'0'||*s>'9'||v>100)return -1;v=v*10+(*s-'0');}return v;
}
int main(int argc,char **argv){
    if(argc!=4||strcmp(argv[1],"--fullscreen")||index_of(argv[2])<0||index_of(argv[3])<0){
        puts("usage: gl_surface_triangle --fullscreen DEVICE MONITOR");return 2;
    }
    int r=rmi_gl_surface_open(&s,rmi_import(RMI_NAMED,"gpu"),index_of(argv[2]),index_of(argv[3]));
    if(r){printf("open: %d\n",r);if(s.handle)rmi_gl_surface_close(&s);return 1;}
    r=rmi_gl_surface_acquire(&s);
    if(r){printf("acquire: %d\n",r);rmi_gl_surface_close(&s);return 1;}
    uint32_t vs=shader(0x8b31,"#version 330 core\nlayout(location=0) in vec2 p;void main(){gl_Position=vec4(p,0,1);}");
    uint32_t fs=shader(0x8b30,"#version 330 core\nout vec4 color;void main(){color=vec4(0.9,0.2,0.35,1);}");
    uint32_t prog=(uint32_t)GL0("glCreateProgram",8);
    GLI("glAttachShader",0,prog,vs);GLI("glAttachShader",0,prog,fs);GLI("glLinkProgram",0,prog);
    reset();rmi_gl_arg_int(&args,prog);rmi_gl_arg_int(&args,0x8b82);rmi_gl_arg_out(&args,4);
    if(!call("glGetProgramiv",4)){puts("program link failed");failed=1;}
    uint32_t vao=gen("glGenVertexArrays"),vbo=gen("glGenBuffers");
    GLI("glBindVertexArray",0,vao);GLI("glBindBuffer",0,0x8892,vbo);
    const float vertices[]={-0.8f,-0.65f,0.8f,-0.65f,0.0f,0.7f};
    reset();rmi_gl_arg_int(&args,0x8892);rmi_gl_arg_int(&args,sizeof(vertices));
    rmi_gl_arg_bytes(&args,vertices,sizeof(vertices));rmi_gl_arg_int(&args,0x88e4);call("glBufferData",0);
    GLI("glVertexAttribPointer",0,0,2,0x1406,0,8,0);GLI("glEnableVertexAttribArray",0,0);
    GLI("glUseProgram",0,prog);GLI("glViewport",0,0,0,s.width,s.height);
    /* Application-owned color target; its framebuffer name is distinct from
     * the private scanout ring, which is exposed only as logical GL 0. */
    uint32_t tex=gen("glGenTextures"),fbo=gen("glGenFramebuffers");
    GLI("glBindTexture",0,0x0de1,tex);GLI("glTexParameteri",0,0x0de1,0x2801,0x2601);
    GLI("glTexParameteri",0,0x0de1,0x2800,0x2601);
    reset();rmi_gl_arg_int(&args,0x0de1);rmi_gl_arg_int(&args,0);rmi_gl_arg_int(&args,0x8058);
    rmi_gl_arg_int(&args,s.width);rmi_gl_arg_int(&args,s.height);rmi_gl_arg_int(&args,0);
    rmi_gl_arg_int(&args,0x1908);rmi_gl_arg_int(&args,0x1401);rmi_gl_arg_null(&args);call("glTexImage2D",0);
    GLI("glBindFramebuffer",0,0x8d40,fbo);
    GLI("glFramebufferTexture2D",0,0x8d40,0x8ce0,0x0de1,tex,0);
    if(GLI("glCheckFramebufferStatus",8,0x8d40)!=0x8cd5){puts("offscreen FBO incomplete");failed=1;}
    int frames=0;
    for(;frames<180&&!failed;frames++){
        if(frames&&(r=rmi_gl_surface_acquire(&s)))break;
        GLI("glBindFramebuffer",0,0x8d40,fbo);
        reset();rmi_gl_arg_float(&args,0.04f);rmi_gl_arg_float(&args,0.06f);
        rmi_gl_arg_float(&args,0.15f);rmi_gl_arg_float(&args,1.f);call("glClearColor",0);
        GLI("glClear",0,0x4000);GLI("glDrawArrays",0,4,0,3);
        GLI("glBindFramebuffer",0,0x8ca8,fbo);GLI("glBindFramebuffer",0,0x8ca9,0);
        GLI("glBlitFramebuffer",0,0,0,s.width,s.height,0,0,s.width,s.height,0x4000,0x2600);
        if(failed||(r=rmi_gl_surface_present(&s)))break;
    }
    printf("path=%u completed flips=%d/180, status=%d\n",s.path,frames,r);
    int closed=rmi_gl_surface_close(&s);
    return frames==180&&!failed&&!r&&!closed?0:1;
}
