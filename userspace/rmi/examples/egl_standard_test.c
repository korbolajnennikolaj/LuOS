/* SPDX-License-Identifier: MIT */
#include <rmi/egl_standard.h>
#include <rmi/gl_standard.h>
#include <stdio.h>
#include <string.h>
#include <pthread.h>
struct bind_test { EGLDisplay dpy; EGLSurface surface; EGLContext context; int pass; };
static void *second_thread(void *arg) {
    struct bind_test *b=arg;
    b->pass=eglGetCurrentDisplay()==EGL_NO_DISPLAY && eglGetError()==EGL_SUCCESS &&
       !eglMakeCurrent(b->dpy,b->surface,b->surface,b->context) && eglGetError()==EGL_BAD_ACCESS;
    return 0;
}

#define CHECK(x) do {if(!(x)){printf("EGL STANDARD FAIL line %d err %x\n",__LINE__,eglGetError());return 1;}}while(0)
int main(void) {
    EGLDisplay d=eglGetDisplay(EGL_DEFAULT_DISPLAY);
    EGLint major,minor,n,width,height;
    EGLConfig c=0;
    struct rmi_egl_window win={-1,-1};
    CHECK(d!=EGL_NO_DISPLAY && eglInitialize(d,&major,&minor));
    CHECK(major==0 && minor==1);
    CHECK(eglGetConfigAttrib(d,(EGLConfig)999,EGL_RED_SIZE,&n)==EGL_FALSE && eglGetError()==EGL_BAD_CONFIG);
    CHECK(eglChooseConfig(d,(EGLint[]){EGL_RENDERABLE_TYPE,EGL_OPENGL_ES2_BIT,EGL_NONE},&c,1,&n) && n==0);
    CHECK(eglChooseConfig(d,(EGLint[]){EGL_RENDERABLE_TYPE,EGL_OPENGL_BIT,EGL_SURFACE_TYPE,EGL_WINDOW_BIT,EGL_NONE},&c,1,&n) && n==1);
    CHECK(eglBindAPI(EGL_OPENGL_API));
    EGLContext ctx=eglCreateContext(d,c,EGL_NO_CONTEXT,(EGLint[]){EGL_CONTEXT_MAJOR_VERSION,3,EGL_CONTEXT_MINOR_VERSION,3,EGL_NONE});
    CHECK(ctx!=EGL_NO_CONTEXT);
    EGLSurface s=eglCreateWindowSurface(d,c,&win,0);
    CHECK(s!=EGL_NO_SURFACE);
    CHECK(!eglMakeCurrent(d,s,EGL_NO_SURFACE,ctx)&&eglGetError()==EGL_BAD_MATCH);
    CHECK(eglMakeCurrent(d,s,s,ctx));
    CHECK(eglGetCurrentDisplay()==d && eglGetCurrentContext()==ctx && eglGetCurrentSurface(EGL_DRAW)==s);
    struct bind_test b={d,s,ctx,0};pthread_t t;
    CHECK(!pthread_create(&t,0,second_thread,&b) && !pthread_join(t,0) && b.pass);
    CHECK(eglGetError()==EGL_SUCCESS && eglGetCurrentContext()==ctx);
    CHECK(eglCreateContext(d,c,EGL_NO_CONTEXT,0)==EGL_NO_CONTEXT && eglGetError()==EGL_BAD_ALLOC);
    CHECK(eglQuerySurface(d,s,EGL_WIDTH,&width)&&eglQuerySurface(d,s,EGL_HEIGHT,&height));
    CHECK(width>0 && height>0);
    void (*clear_color)(GLfloat,GLfloat,GLfloat,GLfloat)=(void(*)(GLfloat,GLfloat,GLfloat,GLfloat))eglGetProcAddress("glClearColor");
    CHECK(clear_color && eglGetProcAddress("glNonexistentLuOSTest")==0 && eglGetProcAddress("eglCreateSync")==0);
    clear_color(0.75f,0.25f,0.125f,1.f);glClear(GL_COLOR_BUFFER_BIT);
    GLubyte pixel[4]={0};glReadPixels(width/2,height/2,1,1,GL_RGBA,GL_UNSIGNED_BYTE,pixel);
    CHECK(glGetError()==GL_NO_ERROR && pixel[0]>=190 && pixel[0]<=192 && pixel[1]>=63 && pixel[1]<=65 && pixel[2]>=31 && pixel[2]<=33);
    CHECK(eglSwapBuffers(d,s));
    CHECK(eglDestroyContext(d,ctx) && eglDestroySurface(d,s));
    CHECK(eglGetCurrentContext()==ctx && eglGetCurrentSurface(EGL_READ)==s);
    CHECK(eglMakeCurrent(d,EGL_NO_SURFACE,EGL_NO_SURFACE,EGL_NO_CONTEXT));
    CHECK(!eglMakeCurrent(d,s,s,ctx) && eglGetError()==EGL_BAD_CONTEXT);
    CHECK(eglGetCurrentContext()==EGL_NO_CONTEXT && eglTerminate(d));
    printf("EGL STANDARD PASS %dx%d rgba=%u,%u,%u,%u\n",width,height,pixel[0],pixel[1],pixel[2],pixel[3]);
    return 0;
}
