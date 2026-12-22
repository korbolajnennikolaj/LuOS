# Native EGL-shaped window/context interface

Include `<rmi/egl_standard.h>` and link the native LuOS `librmi.a`. These
26 functions use the Khronos EGL C signatures and EGL attribute/error
values. They are a deliberately bounded interface to the protected RMI
OpenGL surface, not a Linux EGL loader or complete EGL 1.x implementation.
The version is **0.1 LuOS EGL subset**, the extension string is empty,
and `EGL_CONFORMANT` is zero.

Example:

```c
#include <rmi/egl_standard.h>
#include <rmi/gl_standard.h>
EGLDisplay dpy=eglGetDisplay(EGL_DEFAULT_DISPLAY);
eglInitialize(dpy,0,0);
eglBindAPI(EGL_OPENGL_API);
EGLConfig config;
EGLint count;
eglChooseConfig(dpy,(EGLint[]){EGL_RENDERABLE_TYPE,EGL_OPENGL_BIT,
    EGL_SURFACE_TYPE,EGL_WINDOW_BIT,EGL_NONE},&config,1,&count);
struct rmi_egl_window window={-1,-1}; /* software fullscreen */
EGLContext context=eglCreateContext(dpy,config,EGL_NO_CONTEXT,
    (EGLint[]){EGL_CONTEXT_MAJOR_VERSION,3,EGL_CONTEXT_MINOR_VERSION,3,
    EGL_CONTEXT_OPENGL_PROFILE_MASK,EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT,EGL_NONE});
EGLSurface surface=eglCreateWindowSurface(dpy,config,&window,0);
if(eglMakeCurrent(dpy,surface,surface,context)) {
    glClearColor(0,0.5f,1,1);
    glClear(GL_COLOR_BUFFER_BIT);
    eglSwapBuffers(dpy,surface);
    eglMakeCurrent(dpy,EGL_NO_SURFACE,EGL_NO_SURFACE,EGL_NO_CONTEXT);
}
eglDestroyContext(dpy,context);
eglDestroySurface(dpy,surface);
eglTerminate(dpy);
```

Check every function's return in production. The address of
`rmi_egl_window` is a local native-window descriptor, not a foreign
window-system handle. Set device and monitor to a selected active
hardware route to explicitly request hardware. Software requires a
boot framebuffer; the actual Mesa software backend must initialize at
make-current. `eglInitialize` only initializes the local binding;
it does not assert that a real GPU or framebuffer is available.
`eglMakeCurrent` opens the protected RMI surface and can fail if the
renderer or requested monitor is unavailable.

The service currently permits one exclusive surface/context at a time.
Handles are process-local non-recycled tokens. Current context and error
state are thread-local. Binding a context already current on another
thread fails with EGL_BAD_ACCESS. Current resources marked for
destruction are freed after unbinding. A context cannot outlive its
backing and then bind a different window: destroy it before creating
another window. Termination while bound fails with EGL_BAD_ACCESS.
Surface extent is available only after successful make-current.
Do not mix the direct RMI GL context lifecycle calls with EGL lifecycle
calls on the same thread. Normal thread exit releases the EGL binding.

The exposed fixed config describes the admitted RGBA8/24-bit depth path
and conservatively reports no stencil requirement or conformance. The
present operation is synchronous and not configurable refresh pacing.
Only OpenGL 3.3 core or compatibility profiles are admitted. No EGL
pbuffer/pixmap, GLES/OpenVG, shared context, split read/draw surfaces,
external buffers, EGLImage, sync objects, EGL extensions, independent
multi-window renderer or contexts are advertised. Unsupported procedure
names return NULL. Supported GL procedure addresses are local typed
wrappers resolved for the current admitted GL profile. No remote function
pointer crosses into the application.

The native client `userspace/rmi/examples/egl_standard_test.c` exercises
configuration and invalid handles, typed procedure retrieval, real GL
clear/readback/swap and deferred object destruction on a software surface.
