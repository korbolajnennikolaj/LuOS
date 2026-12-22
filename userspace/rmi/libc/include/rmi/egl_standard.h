/* SPDX-License-Identifier: MIT */
#ifndef LUOS_EGL_STANDARD_H
#define LUOS_EGL_STANDARD_H
/* Native LuOS EGL-shaped subset. This is not a complete Khronos EGL
 * implementation. All native windows are explicit fullscreen RMI targets. */
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
typedef uint32_t EGLBoolean, EGLenum;
typedef int32_t EGLint;
typedef intptr_t EGLAttrib;
typedef uint64_t EGLTime;
typedef void *EGLDisplay, *EGLConfig, *EGLContext, *EGLSurface, *EGLClientBuffer, *EGLSync, *EGLImage;
typedef void *EGLNativeDisplayType, *EGLNativePixmapType;
typedef struct rmi_egl_window { int32_t device, monitor; } *EGLNativeWindowType;
typedef void (*__eglMustCastToProperFunctionPointerType)(void);

#define EGL_FALSE 0
#define EGL_TRUE 1
#define EGL_DONT_CARE (-1)
#define EGL_DEFAULT_DISPLAY ((EGLNativeDisplayType)0)
#define EGL_NO_DISPLAY ((EGLDisplay)0)
#define EGL_NO_CONTEXT ((EGLContext)0)
#define EGL_NO_SURFACE ((EGLSurface)0)
#define EGL_NO_IMAGE ((EGLImage)0)
#define EGL_NO_SYNC ((EGLSync)0)
#define EGL_SUCCESS 0x3000
#define EGL_NOT_INITIALIZED 0x3001
#define EGL_BAD_ACCESS 0x3002
#define EGL_BAD_ALLOC 0x3003
#define EGL_BAD_ATTRIBUTE 0x3004
#define EGL_BAD_CONFIG 0x3005
#define EGL_BAD_CONTEXT 0x3006
#define EGL_BAD_CURRENT_SURFACE 0x3007
#define EGL_BAD_DISPLAY 0x3008
#define EGL_BAD_MATCH 0x3009
#define EGL_BAD_NATIVE_PIXMAP 0x300a
#define EGL_BAD_NATIVE_WINDOW 0x300b
#define EGL_BAD_PARAMETER 0x300c
#define EGL_BAD_SURFACE 0x300d
#define EGL_CONTEXT_LOST 0x300e
#define EGL_BUFFER_SIZE 0x3020
#define EGL_ALPHA_SIZE 0x3021
#define EGL_BLUE_SIZE 0x3022
#define EGL_GREEN_SIZE 0x3023
#define EGL_RED_SIZE 0x3024
#define EGL_DEPTH_SIZE 0x3025
#define EGL_STENCIL_SIZE 0x3026
#define EGL_CONFIG_CAVEAT 0x3027
#define EGL_CONFIG_ID 0x3028
#define EGL_LEVEL 0x3029
#define EGL_MAX_PBUFFER_HEIGHT 0x302a
#define EGL_MAX_PBUFFER_PIXELS 0x302b
#define EGL_MAX_PBUFFER_WIDTH 0x302c
#define EGL_NATIVE_RENDERABLE 0x302d
#define EGL_NATIVE_VISUAL_ID 0x302e
#define EGL_NATIVE_VISUAL_TYPE 0x302f
#define EGL_SAMPLES 0x3031
#define EGL_SAMPLE_BUFFERS 0x3032
#define EGL_SURFACE_TYPE 0x3033
#define EGL_NONE 0x3038
#define EGL_BIND_TO_TEXTURE_RGB 0x3039
#define EGL_BIND_TO_TEXTURE_RGBA 0x303a
#define EGL_MIN_SWAP_INTERVAL 0x303b
#define EGL_MAX_SWAP_INTERVAL 0x303c
#define EGL_LUMINANCE_SIZE 0x303d
#define EGL_ALPHA_MASK_SIZE 0x303e
#define EGL_COLOR_BUFFER_TYPE 0x303f
#define EGL_RENDERABLE_TYPE 0x3040
#define EGL_CONFORMANT 0x3042
#define EGL_RGB_BUFFER 0x308e
#define EGL_VENDOR 0x3053
#define EGL_VERSION 0x3054
#define EGL_EXTENSIONS 0x3055
#define EGL_CLIENT_APIS 0x308d
#define EGL_HEIGHT 0x3056
#define EGL_WIDTH 0x3057
#define EGL_LARGEST_PBUFFER 0x3058
#define EGL_DRAW 0x3059
#define EGL_READ 0x305a
#define EGL_RENDER_BUFFER 0x3086
#define EGL_BACK_BUFFER 0x3084
#define EGL_SINGLE_BUFFER 0x3085
#define EGL_SWAP_BEHAVIOR 0x3093
#define EGL_BUFFER_DESTROYED 0x3095
#define EGL_CONTEXT_CLIENT_TYPE 0x3097
#define EGL_CONTEXT_CLIENT_VERSION 0x3098
#define EGL_CONTEXT_MAJOR_VERSION 0x3098
#define EGL_CONTEXT_MINOR_VERSION 0x30fb
#define EGL_CONTEXT_OPENGL_PROFILE_MASK 0x30fd
#define EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT 0x0001
#define EGL_CONTEXT_OPENGL_COMPATIBILITY_PROFILE_BIT 0x0002
#define EGL_OPENGL_ES_API 0x30a0
#define EGL_OPENVG_API 0x30a1
#define EGL_OPENGL_API 0x30a2
#define EGL_WINDOW_BIT 0x0004
#define EGL_PBUFFER_BIT 0x0001
#define EGL_PIXMAP_BIT 0x0002
#define EGL_OPENGL_ES_BIT 0x0001
#define EGL_OPENGL_ES2_BIT 0x0004
#define EGL_OPENGL_BIT 0x0008
#define EGL_CORE_NATIVE_ENGINE 0x305b

EGLDisplay eglGetDisplay(EGLNativeDisplayType display_id);
EGLBoolean eglInitialize(EGLDisplay dpy,EGLint *major,EGLint *minor);
EGLBoolean eglTerminate(EGLDisplay dpy);
EGLBoolean eglBindAPI(EGLenum api);
EGLenum eglQueryAPI(void);
EGLBoolean eglGetConfigs(EGLDisplay dpy,EGLConfig *configs,EGLint config_size,EGLint *num_config);
EGLBoolean eglChooseConfig(EGLDisplay dpy,const EGLint *attrib_list,EGLConfig *configs,EGLint config_size,EGLint *num_config);
EGLBoolean eglGetConfigAttrib(EGLDisplay dpy,EGLConfig config,EGLint attribute,EGLint *value);
EGLContext eglCreateContext(EGLDisplay dpy,EGLConfig config,EGLContext share_context,const EGLint *attrib_list);
EGLSurface eglCreateWindowSurface(EGLDisplay dpy,EGLConfig config,EGLNativeWindowType win,const EGLint *attrib_list);
EGLBoolean eglDestroyContext(EGLDisplay dpy,EGLContext ctx);
EGLBoolean eglDestroySurface(EGLDisplay dpy,EGLSurface surface);
EGLBoolean eglMakeCurrent(EGLDisplay dpy,EGLSurface draw,EGLSurface read,EGLContext ctx);
EGLDisplay eglGetCurrentDisplay(void);
EGLContext eglGetCurrentContext(void);
EGLSurface eglGetCurrentSurface(EGLint readdraw);
EGLBoolean eglSwapBuffers(EGLDisplay dpy,EGLSurface surface);
EGLBoolean eglSwapInterval(EGLDisplay dpy,EGLint interval);
EGLBoolean eglQuerySurface(EGLDisplay dpy,EGLSurface surface,EGLint attribute,EGLint *value);
EGLBoolean eglQueryContext(EGLDisplay dpy,EGLContext ctx,EGLint attribute,EGLint *value);
const char *eglQueryString(EGLDisplay dpy,EGLint name);
EGLint eglGetError(void);
EGLBoolean eglReleaseThread(void);
EGLBoolean eglWaitClient(void);
EGLBoolean eglWaitGL(void);
__eglMustCastToProperFunctionPointerType eglGetProcAddress(const char *procname);
#ifdef __cplusplus
}
#endif
#endif
