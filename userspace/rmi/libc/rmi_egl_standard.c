/* SPDX-License-Identifier: MIT */
#include <rmi/egl_standard.h>
#include <rmi/gl_standard.h>
#include "rmi_thread_state.h"

#define DISPLAY ((EGLDisplay)(uintptr_t)1)
#define CONFIG ((EGLConfig)(uintptr_t)2)
#define ATTR_LIMIT 64

/* The real RMI surface is exclusive. A process can own one context and
 * one window at a time; tokens are never reused, even after terminate.
 * Native EGL handles/pointers never leave this library. */
static struct {
    unsigned lock;
    int initialized, compatibility, context_delete, surface_delete;
    uintptr_t sequence, context, surface, backing_surface;
    int32_t dev, mon;
    rmi_gl_context_t gl;
} e;
static struct rmi_thread_state *tls(void) { return rmi_thread_state_current(); }
static EGLBoolean fail(EGLint code) { tls()->egl_error=(uint32_t)code; return EGL_FALSE; }
static EGLBoolean unlock_fail(EGLint code) { rmi_runtime_unlock(&e.lock);return fail(code); }
static EGLBoolean unlock_ok(void) { rmi_runtime_unlock(&e.lock);return EGL_TRUE; }
static int display_ok(EGLDisplay dpy) {
    if(dpy!=DISPLAY) return EGL_BAD_DISPLAY;
    if(!e.initialized) return EGL_NOT_INITIALIZED;
    return EGL_SUCCESS;
}
static EGLint transport_error(int r) {
    switch(r) {
    case RMI_ERR_NOMEM:return EGL_BAD_ALLOC;
    case RMI_ERR_BUSY:case RMI_ERR_ACCESS:case RMI_ERR_PERM:return EGL_BAD_ACCESS;
    case RMI_ERR_NOIMPL:case RMI_ERR_INVAL:return EGL_BAD_MATCH;
    default:return EGL_CONTEXT_LOST;
    }
}
EGLDisplay eglGetDisplay(EGLNativeDisplayType display_id) {
    if(display_id!=EGL_DEFAULT_DISPLAY) {fail(EGL_BAD_PARAMETER);return EGL_NO_DISPLAY;}
    return DISPLAY;
}
EGLBoolean eglInitialize(EGLDisplay dpy,EGLint *major,EGLint *minor) {
    if(dpy!=DISPLAY)return fail(EGL_BAD_DISPLAY);
    rmi_runtime_lock(&e.lock);e.initialized=1;
    /* Deliberately do not claim a Khronos EGL 1.x version. */
    if(major)*major=0;
    if(minor)*minor=1;
    return unlock_ok();
}
EGLint eglGetError(void) {
    struct rmi_thread_state *t=tls();EGLint code=t->egl_error?(EGLint)t->egl_error:EGL_SUCCESS;
    t->egl_error=0;return code;
}
EGLBoolean eglBindAPI(EGLenum api) {
    if(api!=EGL_OPENGL_API)return fail(EGL_BAD_PARAMETER);
    tls()->egl_api=api;return EGL_TRUE;
}
EGLenum eglQueryAPI(void) { return tls()->egl_api?tls()->egl_api:EGL_OPENGL_ES_API; }

static int config_value(EGLint a,EGLint *v) {
    switch(a) {
    case EGL_BUFFER_SIZE:*v=32;break;
    case EGL_RED_SIZE:case EGL_BLUE_SIZE:case EGL_GREEN_SIZE:case EGL_ALPHA_SIZE:*v=8;break;
    case EGL_DEPTH_SIZE:*v=24;break;
    case EGL_STENCIL_SIZE:case EGL_LEVEL:case EGL_NATIVE_RENDERABLE:case EGL_NATIVE_VISUAL_ID:case EGL_NATIVE_VISUAL_TYPE:
    case EGL_SAMPLES:case EGL_SAMPLE_BUFFERS:case EGL_MAX_PBUFFER_HEIGHT:case EGL_MAX_PBUFFER_WIDTH:
    case EGL_MAX_PBUFFER_PIXELS:case EGL_BIND_TO_TEXTURE_RGB:case EGL_BIND_TO_TEXTURE_RGBA:
    case EGL_LUMINANCE_SIZE:case EGL_ALPHA_MASK_SIZE:case EGL_CONFORMANT:*v=0;break;
    case EGL_CONFIG_CAVEAT:*v=EGL_NONE;break;
    case EGL_CONFIG_ID:*v=1;break;
    case EGL_SURFACE_TYPE:*v=EGL_WINDOW_BIT;break;
    case EGL_RENDERABLE_TYPE:*v=EGL_OPENGL_BIT;break;
    case EGL_COLOR_BUFFER_TYPE:*v=EGL_RGB_BUFFER;break;
    case EGL_MIN_SWAP_INTERVAL:case EGL_MAX_SWAP_INTERVAL:*v=1;break;
    default:return 0;
    }
    return 1;
}
EGLBoolean eglGetConfigAttrib(EGLDisplay dpy,EGLConfig config,EGLint attribute,EGLint *value) {
    rmi_runtime_lock(&e.lock);int err=display_ok(dpy);
    if(err!=EGL_SUCCESS)return unlock_fail(err);
    if(config!=CONFIG)return unlock_fail(EGL_BAD_CONFIG);
    if(!value)return unlock_fail(EGL_BAD_PARAMETER);
    if(!config_value(attribute,value))return unlock_fail(EGL_BAD_ATTRIBUTE);
    return unlock_ok();
}
static EGLBoolean configs(EGLDisplay dpy,const EGLint *a,EGLConfig *list,EGLint size,EGLint *count,int choose) {
    rmi_runtime_lock(&e.lock);int err=display_ok(dpy);
    if(err!=EGL_SUCCESS)return unlock_fail(err);
    if(!count || size<0)return unlock_fail(EGL_BAD_PARAMETER);
    int match=1;
    if(choose) {
        /* Standard ChooseConfig defaults include GLES1 renderability,
         * which this native OpenGL-only subset does not support. */
        int renderable_set=0, ended=!a;
        for(unsigned i=0;a && i<ATTR_LIMIT;i++,a+=2) {
            EGLint k=a[0];if(k==EGL_NONE){ended=1;break;}
            EGLint v=a[1],native;
            if(!config_value(k,&native))return unlock_fail(EGL_BAD_ATTRIBUTE);
            if(k==EGL_RENDERABLE_TYPE)renderable_set=1;
            if(v==EGL_DONT_CARE)continue;
            switch(k) {
            case EGL_SURFACE_TYPE:case EGL_RENDERABLE_TYPE:case EGL_CONFORMANT:match &= (native&v)==v;break;
            case EGL_BUFFER_SIZE:case EGL_RED_SIZE:case EGL_GREEN_SIZE:case EGL_BLUE_SIZE:case EGL_ALPHA_SIZE:
            case EGL_DEPTH_SIZE:case EGL_STENCIL_SIZE:case EGL_SAMPLES:case EGL_SAMPLE_BUFFERS:
            case EGL_LUMINANCE_SIZE:case EGL_ALPHA_MASK_SIZE:match &= v>=0 && native>=v;break;
            default:match &= native==v;break;
            }
        }
        if(!ended)return unlock_fail(EGL_BAD_ATTRIBUTE);
        if(!renderable_set)match=0;
    }
    *count=match && (!list || size>0);
    if(list && *count)list[0]=CONFIG;
    return unlock_ok();
}
EGLBoolean eglGetConfigs(EGLDisplay dpy,EGLConfig *configs_out,EGLint config_size,EGLint *num_config) {
    return configs(dpy,0,configs_out,config_size,num_config,0);
}
EGLBoolean eglChooseConfig(EGLDisplay dpy,const EGLint *attrib_list,EGLConfig *configs_out,EGLint config_size,EGLint *num_config) {
    return configs(dpy,attrib_list,configs_out,config_size,num_config,1);
}
static uintptr_t token(void) {
    if(!e.sequence)e.sequence=2;
    if(e.sequence==UINTPTR_MAX)return 0;
    return ++e.sequence;
}
EGLContext eglCreateContext(EGLDisplay dpy,EGLConfig config,EGLContext share_context,const EGLint *a) {
    rmi_runtime_lock(&e.lock);int err=display_ok(dpy);
    if(err!=EGL_SUCCESS){unlock_fail(err);return EGL_NO_CONTEXT;}
    if(config!=CONFIG){unlock_fail(EGL_BAD_CONFIG);return EGL_NO_CONTEXT;}
    if(eglQueryAPI()!=EGL_OPENGL_API){unlock_fail(EGL_BAD_MATCH);return EGL_NO_CONTEXT;}
    if(share_context!=EGL_NO_CONTEXT){unlock_fail(EGL_BAD_MATCH);return EGL_NO_CONTEXT;}
    if(e.context){unlock_fail(EGL_BAD_ALLOC);return EGL_NO_CONTEXT;}
    int major=3,minor=3,profile=EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT, ended=!a;
    for(unsigned i=0;a && i<ATTR_LIMIT;i++,a+=2) {
        if(a[0]==EGL_NONE){ended=1;break;}
        switch(a[0]) {
        case EGL_CONTEXT_MAJOR_VERSION:major=a[1];break;
        case EGL_CONTEXT_MINOR_VERSION:minor=a[1];break;
        case EGL_CONTEXT_OPENGL_PROFILE_MASK:profile=a[1];break;
        default:unlock_fail(EGL_BAD_ATTRIBUTE);return EGL_NO_CONTEXT;
        }
    }
    if(!ended){unlock_fail(EGL_BAD_ATTRIBUTE);return EGL_NO_CONTEXT;}
    if(major!=3 || minor!=3 || (profile!=1 && profile!=2)){unlock_fail(EGL_BAD_MATCH);return EGL_NO_CONTEXT;}
    uintptr_t t=token();
    if(!t){unlock_fail(EGL_BAD_ALLOC);return EGL_NO_CONTEXT;}
    e.context=t;e.compatibility=(profile==2);e.context_delete=0;
    unlock_ok();return (EGLContext)t;
}
EGLSurface eglCreateWindowSurface(EGLDisplay dpy,EGLConfig config,EGLNativeWindowType win,const EGLint *a) {
    rmi_runtime_lock(&e.lock);int err=display_ok(dpy);
    if(err!=EGL_SUCCESS){unlock_fail(err);return EGL_NO_SURFACE;}
    if(config!=CONFIG){unlock_fail(EGL_BAD_CONFIG);return EGL_NO_SURFACE;}
    if(!win || !((win->device==-1 && win->monitor==-1)||(win->device>=0 && win->monitor>=0))){
        unlock_fail(EGL_BAD_NATIVE_WINDOW);return EGL_NO_SURFACE;
    }
    if(a && a[0]!=EGL_NONE){unlock_fail(EGL_BAD_ATTRIBUTE);return EGL_NO_SURFACE;}
    if(e.surface || e.backing_surface){unlock_fail(EGL_BAD_ALLOC);return EGL_NO_SURFACE;}
    uintptr_t t=token();
    if(!t){unlock_fail(EGL_BAD_ALLOC);return EGL_NO_SURFACE;}
    e.surface=t;e.dev=win->device;e.mon=win->monitor;e.surface_delete=0;
    unlock_ok();return (EGLSurface)t;
}
static int close_backing(void) {
    if(e.gl.surface.handle) {
        int r=rmi_gl_context_close(&e.gl);
        if(r)return r;
    }
    memset(&e.gl,0,sizeof(e.gl));e.backing_surface=0;return 0;
}
static int finish_deleted(void) {
    if(e.context_delete) {
        int r=close_backing();if(r)return r;
        e.context=0;e.context_delete=0;
    }
    if(e.surface_delete){e.surface=0;e.surface_delete=0;}
    return 0;
}
EGLBoolean eglDestroyContext(EGLDisplay dpy,EGLContext ctx) {
    rmi_runtime_lock(&e.lock);int err=display_ok(dpy);
    if(err!=EGL_SUCCESS)return unlock_fail(err);
    if(!ctx || e.context!=(uintptr_t)ctx || e.context_delete)return unlock_fail(EGL_BAD_CONTEXT);
    e.context_delete=1;
    if(!__atomic_load_n(&e.gl.owner,__ATOMIC_ACQUIRE)) {
        int r=finish_deleted();if(r)return unlock_fail(transport_error(r));
    }
    return unlock_ok();
}
EGLBoolean eglDestroySurface(EGLDisplay dpy,EGLSurface surface) {
    rmi_runtime_lock(&e.lock);int err=display_ok(dpy);
    if(err!=EGL_SUCCESS)return unlock_fail(err);
    if(!surface || e.surface!=(uintptr_t)surface || e.surface_delete)return unlock_fail(EGL_BAD_SURFACE);
    e.surface_delete=1;
    if(!__atomic_load_n(&e.gl.owner,__ATOMIC_ACQUIRE)) {
        int r=finish_deleted();if(r)return unlock_fail(transport_error(r));
    }
    return unlock_ok();
}
static int unbind(void) {
    struct rmi_thread_state *t=tls();
    if(!t->egl_context)return 0;
    if(rmi_gl_current()!=&e.gl)return RMI_ERR_ACCESS;
    int r=rmi_gl_make_current(NULL);if(r)return r;
    t->egl_context=t->egl_surface=0;
    return finish_deleted();
}
EGLBoolean eglMakeCurrent(EGLDisplay dpy,EGLSurface draw,EGLSurface read,EGLContext ctx) {
    rmi_runtime_lock(&e.lock);int err=display_ok(dpy);
    if(err!=EGL_SUCCESS)return unlock_fail(err);
    if(!ctx && !draw && !read) {
        int r=unbind();return r?unlock_fail(transport_error(r)):unlock_ok();
    }
    if(!ctx || (uintptr_t)ctx!=e.context || e.context_delete)return unlock_fail(EGL_BAD_CONTEXT);
    if(!draw || (uintptr_t)draw!=e.surface || e.surface_delete)return unlock_fail(EGL_BAD_SURFACE);
    if(draw!=read)return unlock_fail(EGL_BAD_MATCH);
    if(rmi_gl_current() && rmi_gl_current()!=&e.gl)return unlock_fail(EGL_BAD_ACCESS);
    if(e.backing_surface && e.backing_surface!=(uintptr_t)draw)return unlock_fail(EGL_BAD_MATCH);
    if(!e.gl.surface.handle) {
        rmi_space_t gpu=rmi_import(RMI_NAMED,"gpu");
        if(!gpu)return unlock_fail(EGL_NOT_INITIALIZED);
        int r=rmi_gl_context_open(&e.gl,gpu,e.dev,e.mon,e.compatibility);
        if(r)return unlock_fail(transport_error(r));
        e.backing_surface=(uintptr_t)draw;
    }
    int r=rmi_gl_make_current(&e.gl);if(r)return unlock_fail(transport_error(r));
    tls()->egl_context=(uintptr_t)ctx;tls()->egl_surface=(uintptr_t)draw;
    return unlock_ok();
}
EGLDisplay eglGetCurrentDisplay(void) { return tls()->egl_context && rmi_gl_current()==&e.gl?DISPLAY:EGL_NO_DISPLAY; }
EGLContext eglGetCurrentContext(void) {return eglGetCurrentDisplay()?(EGLContext)tls()->egl_context:EGL_NO_CONTEXT;}
EGLSurface eglGetCurrentSurface(EGLint readdraw) {
    if(readdraw!=EGL_READ && readdraw!=EGL_DRAW){fail(EGL_BAD_PARAMETER);return EGL_NO_SURFACE;}
    return eglGetCurrentDisplay()?(EGLSurface)tls()->egl_surface:EGL_NO_SURFACE;
}
EGLBoolean eglSwapBuffers(EGLDisplay dpy,EGLSurface surface) {
    rmi_runtime_lock(&e.lock);int err=display_ok(dpy);
    if(err!=EGL_SUCCESS)return unlock_fail(err);
    if(!surface || (uintptr_t)surface!=e.surface)return unlock_fail(EGL_BAD_SURFACE);
    if(eglGetCurrentSurface(EGL_DRAW)!=surface)return unlock_fail(EGL_BAD_CURRENT_SURFACE);
    int r=rmi_gl_swap_buffers(&e.gl);
    return r?unlock_fail(transport_error(r)):unlock_ok();
}
EGLBoolean eglSwapInterval(EGLDisplay dpy,EGLint interval) {
    rmi_runtime_lock(&e.lock);int err=display_ok(dpy);
    if(err!=EGL_SUCCESS)return unlock_fail(err);
    if(!eglGetCurrentDisplay())return unlock_fail(EGL_BAD_CURRENT_SURFACE);
    /* Fixed synchronous present. No promise of configurable refresh pacing. */
    if(interval!=1)return unlock_fail(EGL_BAD_PARAMETER);
    return unlock_ok();
}
EGLBoolean eglQuerySurface(EGLDisplay dpy,EGLSurface surface,EGLint attribute,EGLint *value) {
    rmi_runtime_lock(&e.lock);int err=display_ok(dpy);
    if(err!=EGL_SUCCESS)return unlock_fail(err);
    if(!surface || (uintptr_t)surface!=e.surface || e.surface_delete)return unlock_fail(EGL_BAD_SURFACE);
    if(!value)return unlock_fail(EGL_BAD_PARAMETER);
    switch(attribute) {
    case EGL_WIDTH:case EGL_HEIGHT:
        if(!e.gl.surface.handle)return unlock_fail(EGL_BAD_ACCESS);
        *value=attribute==EGL_WIDTH?(EGLint)e.gl.surface.width:(EGLint)e.gl.surface.height;break;
    case EGL_CONFIG_ID:*value=1;break;
    case EGL_RENDER_BUFFER:*value=EGL_BACK_BUFFER;break;
    case EGL_SWAP_BEHAVIOR:*value=EGL_BUFFER_DESTROYED;break;
    default:return unlock_fail(EGL_BAD_ATTRIBUTE);
    }
    return unlock_ok();
}
EGLBoolean eglQueryContext(EGLDisplay dpy,EGLContext ctx,EGLint attribute,EGLint *value) {
    rmi_runtime_lock(&e.lock);int err=display_ok(dpy);
    if(err!=EGL_SUCCESS)return unlock_fail(err);
    if(!ctx || e.context!=(uintptr_t)ctx || e.context_delete)return unlock_fail(EGL_BAD_CONTEXT);
    if(!value)return unlock_fail(EGL_BAD_PARAMETER);
    switch(attribute) {
    case EGL_CONFIG_ID:*value=1;break;
    case EGL_CONTEXT_CLIENT_TYPE:*value=EGL_OPENGL_API;break;
    case EGL_CONTEXT_MAJOR_VERSION:case EGL_CONTEXT_MINOR_VERSION:*value=3;break;
    case EGL_CONTEXT_OPENGL_PROFILE_MASK:*value=e.compatibility?2:1;break;
    case EGL_RENDER_BUFFER:*value=EGL_BACK_BUFFER;break;
    default:return unlock_fail(EGL_BAD_ATTRIBUTE);
    }
    return unlock_ok();
}
const char *eglQueryString(EGLDisplay dpy,EGLint name) {
    rmi_runtime_lock(&e.lock);int err=display_ok(dpy);
    if(err!=EGL_SUCCESS){unlock_fail(err);return NULL;}
    unlock_ok();
    switch(name) {
    case EGL_VENDOR:return "LuOS native RMI";
    case EGL_VERSION:return "0.1 LuOS EGL subset";
    case EGL_EXTENSIONS:return "";
    case EGL_CLIENT_APIS:return "OpenGL";
    default:fail(EGL_BAD_PARAMETER);return NULL;
    }
}
EGLBoolean eglTerminate(EGLDisplay dpy) {
    rmi_runtime_lock(&e.lock);
    if(dpy!=DISPLAY)return unlock_fail(EGL_BAD_DISPLAY);
    if(__atomic_load_n(&e.gl.owner,__ATOMIC_ACQUIRE))return unlock_fail(EGL_BAD_ACCESS);
    int r=close_backing();if(r)return unlock_fail(transport_error(r));
    e.initialized=e.context_delete=e.surface_delete=0;e.context=e.surface=0;
    return unlock_ok();
}
EGLBoolean eglReleaseThread(void) {
    rmi_runtime_lock(&e.lock);int r=unbind();
    if(r)return unlock_fail(transport_error(r));
    tls()->egl_api=tls()->egl_error=0;
    return unlock_ok();
}
void rmi_egl_thread_release(void) {(void)eglReleaseThread();}
EGLBoolean eglWaitClient(void) {
    if(eglGetCurrentContext()) {
        rmi_gl_args_t a;rmi_gl_args_init(&a,0,0);
        int r=rmi_gl_wire_call("glFinish",&a,0,0,0);
        if(r)return fail(transport_error(r));
    }
    return EGL_TRUE;
}
EGLBoolean eglWaitGL(void) {return eglWaitClient();}
__eglMustCastToProperFunctionPointerType eglGetProcAddress(const char *name) {
    if(!name)return NULL;
#define PROC(n) if(!strcmp(name,#n))return (__eglMustCastToProperFunctionPointerType)n
    PROC(eglGetDisplay);PROC(eglInitialize);PROC(eglTerminate);PROC(eglGetConfigs);PROC(eglChooseConfig);
    PROC(eglGetConfigAttrib);PROC(eglBindAPI);PROC(eglQueryAPI);PROC(eglCreateContext);PROC(eglCreateWindowSurface);
    PROC(eglDestroyContext);PROC(eglDestroySurface);PROC(eglMakeCurrent);PROC(eglGetCurrentContext);
    PROC(eglGetCurrentDisplay);PROC(eglGetCurrentSurface);PROC(eglSwapBuffers);PROC(eglSwapInterval);
    PROC(eglQuerySurface);PROC(eglQueryContext);PROC(eglQueryString);PROC(eglGetError);PROC(eglReleaseThread);
    PROC(eglGetProcAddress);PROC(eglWaitClient);PROC(eglWaitGL);
#undef PROC
    return eglGetCurrentDisplay()?rmi_gl_get_proc_address(name):NULL;
}
