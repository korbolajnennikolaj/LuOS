// SPDX-License-Identifier: MIT
#include <rmi/gl_standard.h>
#include <stdio.h>
#include <stdlib.h>

#define CHECK(x) do {if(!(x)){printf("GL_STANDARD FAIL line %d err=%x rmi=%d\n",__LINE__,glGetError(),rmi_gl_transport_error());goto fail;}}while(0)
static GLubyte large[65536], returned[65536];
static GLuint shader(GLenum type,const char *src) {
    GLuint id=glCreateShader(type);
    const GLchar *sources[]={"#version 330\n",src};
    glShaderSource(id,2,sources,NULL);
    glCompileShader(id);
    GLint ok=0;glGetShaderiv(id,GL_COMPILE_STATUS,&ok);
    if(!ok){char log[512];glGetShaderInfoLog(id,sizeof(log),NULL,log);printf("shader log: %s\n",log);return 0;}
    return id;
}
int main(int argc,char **argv) {
    (void)argv;
    rmi_gl_context_t ctx;
    int compat=argc>1;
    int r=rmi_gl_context_open(&ctx,rmi_import(RMI_NAMED,"gpu"),-1,-1,compat);
    if(r){printf("GL_STANDARD open=%d\n",r);return 1;}
    CHECK(rmi_gl_make_current(&ctx)==0);
    const GLubyte *renderer=glGetString(GL_RENDERER);
    CHECK(renderer && *renderer);
    printf("GL_STANDARD renderer=%s\n",renderer);
    CHECK(rmi_gl_get_proc_address("glDrawElementsInstanced")!=NULL);
    CHECK(rmi_gl_get_proc_address("glImportMemoryFdEXT")==NULL);
    CHECK((rmi_gl_get_proc_address("glBegin")!=NULL)==compat);
    glViewport(0,0,(GLsizei)ctx.surface.width,(GLsizei)ctx.surface.height);
    glClearColor(0,0,0,1);glClear(GL_COLOR_BUFFER_BIT);
    GLuint vs=shader(GL_VERTEX_SHADER,"layout(location=0) in vec2 p;out vec2 uv;void main(){uv=p*.5+.5;gl_Position=vec4(p,0,1);}");
    GLuint fs=shader(GL_FRAGMENT_SHADER,"in vec2 uv;out vec4 c;uniform sampler2D tex;layout(std140) uniform Tint{vec4 tint;};void main(){c=texture(tex,uv)*tint;}");
    CHECK(vs && fs);
    GLuint prog=glCreateProgram();glAttachShader(prog,vs);glAttachShader(prog,fs);glLinkProgram(prog);
    GLint linked=0;glGetProgramiv(prog,GL_LINK_STATUS,&linked);CHECK(linked);
    glUseProgram(prog);
    GLuint vao=0,buffers[3]={0},tex=0;
    glGenVertexArrays(1,&vao);glBindVertexArray(vao);glGenBuffers(3,buffers);CHECK(buffers[0]&&buffers[1]&&buffers[2]);
    const GLfloat verts[]={-1,-1,3,-1,-1,3}; const GLushort idx[]={0,1,2};
    glBindBuffer(GL_ARRAY_BUFFER,buffers[0]);glBufferData(GL_ARRAY_BUFFER,sizeof(verts),verts,GL_STATIC_DRAW);
    glVertexAttribPointer(0,2,GL_FLOAT,GL_FALSE,0,NULL);glEnableVertexAttribArray(0);
    for(unsigned i=0;i<sizeof(large);i++) large[i]=(GLubyte)(i^0x55);
    glBindBuffer(GL_COPY_WRITE_BUFFER,buffers[1]);
    glBufferData(GL_COPY_WRITE_BUFFER,sizeof(large),large,GL_STATIC_DRAW);
    glGetBufferSubData(GL_COPY_WRITE_BUFFER,0,sizeof(returned),returned);
    CHECK(glGetError()==GL_NO_ERROR && !memcmp(large,returned,sizeof(large)));
    const GLfloat tint[]={1,1,1,1};
    glBufferSubData(GL_COPY_WRITE_BUFFER,0,sizeof(tint),tint);
    glBindBuffer(GL_UNIFORM_BUFFER,buffers[2]);glBufferData(GL_UNIFORM_BUFFER,sizeof(tint),NULL,GL_STATIC_DRAW);
    glCopyBufferSubData(GL_COPY_WRITE_BUFFER,GL_UNIFORM_BUFFER,0,0,sizeof(tint));
    GLuint block=glGetUniformBlockIndex(prog,"Tint");CHECK(block!=GL_INVALID_INDEX);
    GLint blocksize=0;glGetActiveUniformBlockiv(prog,block,GL_UNIFORM_BLOCK_DATA_SIZE,&blocksize);
    CHECK(blocksize==sizeof(tint));
    glUniformBlockBinding(prog,block,0);
    glBindBufferRange(GL_UNIFORM_BUFFER,0,buffers[2],0,sizeof(tint));CHECK(glGetError()==GL_NO_ERROR);
    glCopyBufferSubData(GL_COPY_WRITE_BUFFER,GL_UNIFORM_BUFFER,0,0,sizeof(tint)+1);
    CHECK(glGetError()!=GL_NO_ERROR);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER,buffers[1]);glBufferData(GL_ELEMENT_ARRAY_BUFFER,sizeof(idx),idx,GL_STATIC_DRAW);
    glGenTextures(1,&tex);glActiveTexture(GL_TEXTURE0);glBindTexture(GL_TEXTURE_2D,tex);
    const GLubyte pixel[]={32,160,224,255};
    for(unsigned i=0;i<sizeof(large);i+=4) memcpy(large+i,pixel,4);
    glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA8,128,128,0,GL_RGBA,GL_UNSIGNED_BYTE,large);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_NEAREST);glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_NEAREST);
    glUniform1i(glGetUniformLocation(prog,"tex"),0);
    glDrawElementsInstanced(GL_TRIANGLES,3,GL_UNSIGNED_SHORT,NULL,1);CHECK(glGetError()==GL_NO_ERROR);
    GLubyte result[4]={0};glReadPixels(ctx.surface.width/2,ctx.surface.height/2,1,1,GL_RGBA,GL_UNSIGNED_BYTE,result);
    printf("GL_STANDARD pixel=%u,%u,%u,%u\n",result[0],result[1],result[2],result[3]);
    CHECK(result[0]==32 && result[1]==160 && result[2]==224 && result[3]==255);
    glReadPixels(0,0,64,64,GL_RGBA,GL_UNSIGNED_BYTE,returned);
    CHECK(glGetError()==GL_NO_ERROR && !memcmp(returned,large,64*64*4));
    /* Driver GL errors are observable and do not destroy the session. */
    glBindTexture(GL_TEXTURE_2D,tex);glTexParameteri(GL_TEXTURE_2D,0,0);CHECK(glGetError()!=GL_NO_ERROR);
    glClearColor(0,0,0,1);CHECK(glGetError()==GL_NO_ERROR);
    if(compat) {
        glUseProgram(0);glBindVertexArray(0);
        glColor3f(1,0,0);glBegin(GL_TRIANGLES);
        glVertex2f(-1,-1);glVertex2f(3,-1);glVertex2f(-1,3);glEnd();
        CHECK(glGetError()==GL_NO_ERROR);
        glReadPixels(ctx.surface.width/2,ctx.surface.height/2,1,1,GL_RGBA,GL_UNSIGNED_BYTE,result);
        CHECK(result[0]==255 && result[1]==0 && result[2]==0);
    }
    CHECK(rmi_gl_swap_buffers(&ctx)==0);CHECK(rmi_gl_context_close(&ctx)==0);
    puts("GL_STANDARD PASS");return 0;
fail:
    rmi_gl_context_close(&ctx);return 1;
}
