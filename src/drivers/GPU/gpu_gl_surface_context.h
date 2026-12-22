// SPDX-License-Identifier: MIT
#ifndef LUOS_GPU_GL_SURFACE_CONTEXT_H
#define LUOS_GPU_GL_SURFACE_CONTEXT_H
#include <stdint.h>

/* EGL_KHR_create_context attributes: OpenGL 3.3 core, robust access,
 * lose-context-on-reset. The native session verifies the resulting GL
 * profile, flags and reset strategy before admitting client GL calls. */
static const uint32_t gpu_gl_surface_context_attrs[] = {
    0x3098,3,       /* EGL_CONTEXT_MAJOR_VERSION_KHR */
    0x30fb,3,       /* EGL_CONTEXT_MINOR_VERSION_KHR */
    0x30fd,1,       /* EGL_CONTEXT_OPENGL_PROFILE_MASK_KHR: core */
    0x30fc,4,       /* EGL_CONTEXT_FLAGS_KHR: robust access */
    0x31bd,0x31bf,  /* EGL_CONTEXT_OPENGL_RESET_NOTIFICATION_STRATEGY_KHR: lose context */
    0x3038,         /* EGL_NONE */
};
static const uint32_t gpu_gl_surface_compat_attrs[] = {
    0x3098,3, 0x30fb,3, 0x30fd,2, 0x30fc,4,
    0x31bd,0x31bf, 0x3038,
};
#endif
