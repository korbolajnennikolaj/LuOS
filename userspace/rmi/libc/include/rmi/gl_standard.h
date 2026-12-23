// SPDX-License-Identifier: MIT
#ifndef LUOS_GL_STANDARD_H
#define LUOS_GL_STANDARD_H
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <rmi/gl_surface.h>

/* Standalone native OpenGL-style binding. The registry-generated functions
 * have Khronos signatures; only the commands in the guarded transport are
 * exported. No Linux ABI, external memory or native host pointers. */
#ifdef __cplusplus
extern "C" {
#endif
typedef unsigned int GLenum, GLuint, GLbitfield;
typedef int GLint, GLsizei;
typedef unsigned char GLboolean, GLubyte;
typedef signed char GLbyte;
typedef char GLchar;
typedef short GLshort;
typedef unsigned short GLushort;
typedef float GLfloat, GLclampf;
typedef double GLdouble, GLclampd;
typedef intptr_t GLintptr, GLsizeiptr;
typedef int64_t GLint64;
typedef uint64_t GLuint64;
typedef void GLvoid;

typedef struct rmi_gl_context {
    rmi_gl_surface_t surface;
    uintptr_t owner;
    uint32_t error;
    int transport_error;
    int compatibility;
    GLubyte strings[4][256];
    uint32_t queued_errors;
} rmi_gl_context_t;
typedef void (*rmi_gl_proc)(void);

int rmi_gl_context_open(rmi_gl_context_t *ctx,rmi_space_t gpu,int dev,int mon,int compatibility);
int rmi_gl_make_current(rmi_gl_context_t *ctx);
rmi_gl_context_t *rmi_gl_current(void);
int rmi_gl_swap_buffers(rmi_gl_context_t *ctx);
int rmi_gl_context_close(rmi_gl_context_t *ctx);
int rmi_gl_transport_error(void);
void rmi_gl_local_error(uint32_t error);
GLenum rmi_gl_take_local_error(rmi_gl_context_t *ctx);
uint32_t rmi_gl_split_begin(void);
void rmi_gl_split_finish(uint32_t saved, GLenum error);
void rmi_gl_shader_source(GLuint shader,GLsizei count,const GLchar *const *strings,const GLint *lengths);
int rmi_gl_wire_call(const char *name,const rmi_gl_args_t *args,void *out,uint32_t cap,uint32_t *actual);

#include <rmi/gl_standard_generated.h>
#ifdef __cplusplus
}
#endif
#endif
