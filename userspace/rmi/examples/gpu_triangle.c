// SPDX-License-Identifier: MIT
// GPU program that renders a triangle with OpenGL on llvmpipe (LLVM),
// so it works on a machine without any GPU.  It creates an off-screen
// FBO, draws a coloured triangle, reads the framebuffer back through
// the GPU space and checks the centre pixel.
#include <rmi.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static void put_u8(uint8_t *p, uint32_t *n, uint8_t v) { p[(*n)++] = v; }
static void put_u32(uint8_t *p, uint32_t *n, uint32_t v) { memcpy(p + *n, &v, 4); *n += 4; }
static void put_u64(uint8_t *p, uint32_t *n, uint64_t v) { memcpy(p + *n, &v, 8); *n += 8; }
static void put_f32(uint8_t *p, uint32_t *n, float v) { uint32_t u; memcpy(&u, &v, 4); put_u32(p, n, u); }
static void put_int(uint8_t *p, uint32_t *n, uint64_t v) { put_u8(p, n, 0); put_u64(p, n, v); }
static void put_out(uint8_t *p, uint32_t *n, uint32_t bytes) { put_u8(p, n, 4); put_u32(p, n, bytes); }
static void put_null(uint8_t *p, uint32_t *n) { put_u8(p, n, 5); }

static int call_gl(rmi_space_t gpu, int client, const char *name, const uint8_t *args, uint32_t len,
                   rmi_value_t *ret, int *nret) {
    rmi_value_t a[3];
    memset(a, 0, sizeof(a));
    a[0].type = RMI_INT; a[0].u.i = client;
    a[1].type = RMI_STR; a[1].u.s = name;
    a[2].type = RMI_BYTES; a[2].u.b.data = args; a[2].u.b.len = len;
    return rmi_call(gpu, "call_gl", a, 3, ret, 1, nret);
}

static int gl_gen(rmi_space_t gpu, int client, const char *name, uint32_t count, uint32_t *id) {
    uint8_t args[16];
    uint32_t n = 0;
    put_int(args, &n, count);
    put_out(args, &n, 4);
    rmi_value_t ret[1];
    int nret = 0;
    int r = call_gl(gpu, client, name, args, n, ret, &nret);
    if (r == RMI_OK && nret > 0 && ret[0].type == RMI_BYTES && ret[0].u.b.len >= 4) {
        memcpy(id, ret[0].u.b.data, 4);
        return RMI_OK;
    }
    return r == RMI_OK ? RMI_ERR_PROTO : r;
}

static int gl_int(rmi_space_t gpu, int client, const char *name, const uint8_t *args, uint32_t len, int64_t *out) {
    rmi_value_t a[3], ret[1];
    memset(a, 0, sizeof(a));
    a[0].type = RMI_INT; a[0].u.i = client;
    a[1].type = RMI_STR; a[1].u.s = name;
    a[2].type = RMI_BYTES; a[2].u.b.data = args; a[2].u.b.len = len;
    int nret = 0;
    int r = rmi_call(gpu, "call_gl_int", a, 3, ret, 1, &nret);
    if (r == RMI_OK && nret > 0) *out = ret[0].u.i;
    return r;
}

int main(void) {
    rmi_space_t gpu = rmi_import(RMI_NAMED, "gpu");
    if (!gpu) { printf("gpu space not found\n"); return 1; }

    rmi_value_t a[5], ret[1];
    int nret = 0;
    memset(a, 0, sizeof(a));
    a[0].type = RMI_INT; a[0].u.i = 0;
    a[1].type = RMI_INT; a[1].u.i = 1; /* OpenGL */
    int r = rmi_call(gpu, "client_open", a, 2, ret, 1, &nret);
    if (r != RMI_OK || nret < 1) { printf("client_open failed: %s\n", rmi_strerror(r)); return 1; }
    int client = (int)ret[0].u.i;
    printf("OpenGL client %d opened\n", client);

    uint8_t args[128];
    uint32_t n;

    /* renderer */
    n = 0; put_int(args, &n, 0x1F01); /* GL_RENDERER */
    nret = 0;
    r = call_gl(gpu, client, "glGetString", args, n, ret, &nret);
    if (r == RMI_OK && nret > 0 && ret[0].type == RMI_BYTES)
        printf("renderer: %.*s\n", (int)ret[0].u.b.len, (const char *)ret[0].u.b.data);
    else
        printf("glGetString failed: %s\n", rmi_strerror(r));

    /* --- off-screen FBO: 64x64 colour texture + 24-bit depth --- */
    uint32_t tex = 0, fbo = 0, depth = 0;
    if (gl_gen(gpu, client, "glGenTextures", 1, &tex) != RMI_OK || !tex) { printf("glGenTextures failed\n"); return 1; }
    n = 0; put_int(args, &n, 0x0DE1); put_int(args, &n, tex); /* GL_TEXTURE_2D */
    call_gl(gpu, client, "glBindTexture", args, n, ret, &nret);
    n = 0; put_int(args, &n, 0x0DE1); put_int(args, &n, 0x2801); put_int(args, &n, 0x2600); /* MIN_FILTER, NEAREST */
    call_gl(gpu, client, "glTexParameteri", args, n, ret, &nret);
    n = 0; put_int(args, &n, 0x0DE1); put_int(args, &n, 0x2800); put_int(args, &n, 0x2600); /* MAG_FILTER, NEAREST */
    call_gl(gpu, client, "glTexParameteri", args, n, ret, &nret);
    n = 0;
    put_int(args, &n, 0x0DE1); put_int(args, &n, 0); put_int(args, &n, 0x8058); /* RGBA8 */
    put_int(args, &n, 64); put_int(args, &n, 64); put_int(args, &n, 0);
    put_int(args, &n, 0x1908); put_int(args, &n, 0x1401); put_null(args, &n);
    call_gl(gpu, client, "glTexImage2D", args, n, ret, &nret);

    if (gl_gen(gpu, client, "glGenFramebuffers", 1, &fbo) != RMI_OK || !fbo) { printf("glGenFramebuffers failed\n"); return 1; }
    n = 0; put_int(args, &n, 0x8D40); put_int(args, &n, fbo); /* GL_FRAMEBUFFER */
    call_gl(gpu, client, "glBindFramebuffer", args, n, ret, &nret);
    n = 0;
    put_int(args, &n, 0x8D40); put_int(args, &n, 0x8CE0); put_int(args, &n, 0x0DE1);
    put_int(args, &n, tex); put_int(args, &n, 0);
    call_gl(gpu, client, "glFramebufferTexture2D", args, n, ret, &nret);

    if (gl_gen(gpu, client, "glGenRenderbuffers", 1, &depth) != RMI_OK || !depth) { printf("glGenRenderbuffers failed\n"); return 1; }
    n = 0; put_int(args, &n, 0x8D41); put_int(args, &n, depth); /* GL_RENDERBUFFER */
    call_gl(gpu, client, "glBindRenderbuffer", args, n, ret, &nret);
    n = 0; put_int(args, &n, 0x8D41); put_int(args, &n, 0x81A6); put_int(args, &n, 64); put_int(args, &n, 64);
    call_gl(gpu, client, "glRenderbufferStorage", args, n, ret, &nret);
    n = 0;
    put_int(args, &n, 0x8D40); put_int(args, &n, 0x8D00); put_int(args, &n, 0x8D41); put_int(args, &n, depth);
    call_gl(gpu, client, "glFramebufferRenderbuffer", args, n, ret, &nret);

    int64_t status = 0;
    n = 0; put_int(args, &n, 0x8D40);
    gl_int(gpu, client, "glCheckFramebufferStatus", args, n, &status);
    printf("framebuffer status: 0x%llx%s\n", (unsigned long long)status, status == 0x8CD5 ? " (complete)" : "");
    if (status != 0x8CD5) return 1;

    /* --- draw --- */
    n = 0;
    for (int i = 0; i < 4; i++) put_int(args, &n, i < 2 ? 0 : 64);
    call_gl(gpu, client, "glViewport", args, n, ret, &nret);

    n = 0;
    put_u8(args, &n, 1); put_f32(args, &n, 0.0f);
    put_u8(args, &n, 1); put_f32(args, &n, 0.0f);
    put_u8(args, &n, 1); put_f32(args, &n, 0.0f);
    put_u8(args, &n, 1); put_f32(args, &n, 1.0f);
    call_gl(gpu, client, "glClearColor", args, n, ret, &nret);
    n = 0; put_int(args, &n, 0x4000);
    call_gl(gpu, client, "glClear", args, n, ret, &nret);

    n = 0; put_int(args, &n, 0x0004); /* GL_TRIANGLES */
    call_gl(gpu, client, "glBegin", args, n, ret, &nret);
    n = 0;
    put_u8(args, &n, 1); put_f32(args, &n, 1.0f);
    put_u8(args, &n, 1); put_f32(args, &n, 0.0f);
    put_u8(args, &n, 1); put_f32(args, &n, 0.0f);
    call_gl(gpu, client, "glColor3f", args, n, ret, &nret);
    n = 0;
    put_u8(args, &n, 1); put_f32(args, &n, -0.8f);
    put_u8(args, &n, 1); put_f32(args, &n, -0.8f);
    call_gl(gpu, client, "glVertex2f", args, n, ret, &nret);
    n = 0;
    put_u8(args, &n, 1); put_f32(args, &n, 0.0f);
    put_u8(args, &n, 1); put_f32(args, &n, 1.0f);
    put_u8(args, &n, 1); put_f32(args, &n, 0.0f);
    call_gl(gpu, client, "glColor3f", args, n, ret, &nret);
    n = 0;
    put_u8(args, &n, 1); put_f32(args, &n, 0.8f);
    put_u8(args, &n, 1); put_f32(args, &n, -0.8f);
    call_gl(gpu, client, "glVertex2f", args, n, ret, &nret);
    n = 0;
    put_u8(args, &n, 1); put_f32(args, &n, 0.0f);
    put_u8(args, &n, 1); put_f32(args, &n, 0.0f);
    put_u8(args, &n, 1); put_f32(args, &n, 1.0f);
    call_gl(gpu, client, "glColor3f", args, n, ret, &nret);
    n = 0;
    put_u8(args, &n, 1); put_f32(args, &n, 0.0f);
    put_u8(args, &n, 1); put_f32(args, &n, 0.8f);
    call_gl(gpu, client, "glVertex2f", args, n, ret, &nret);
    call_gl(gpu, client, "glEnd", NULL, 0, ret, &nret);
    call_gl(gpu, client, "glFlush", NULL, 0, ret, &nret);

    /* read_pixels(client, 0, 0, 30, 30) -> bytes */
    memset(a, 0, sizeof(a));
    a[0].type = RMI_INT; a[0].u.i = client;
    a[1].type = RMI_INT; a[1].u.i = 0;
    a[2].type = RMI_INT; a[2].u.i = 0;
    a[3].type = RMI_INT; a[3].u.i = 30;
    a[4].type = RMI_INT; a[4].u.i = 30;
    nret = 0;
    r = rmi_call(gpu, "read_pixels", a, 5, ret, 1, &nret);
    if (r == RMI_OK && nret > 0 && ret[0].type == RMI_BYTES && ret[0].u.b.len >= 30 * 30 * 4) {
        const uint8_t *px = ret[0].u.b.data;
        const uint8_t *p = px + (15 * 30 + 15) * 4;
        printf("centre pixel: r=%u g=%u b=%u a=%u\n", p[0], p[1], p[2], p[3]);
        if (p[0] || p[1] || p[2]) printf("gpu triangle rendered through llvmpipe\n");
        else printf("triangle is black - rendering failed\n");
    } else {
        printf("read_pixels failed: %s (nret %d, len %u)\n", rmi_strerror(r), nret,
               nret > 0 && ret[0].type == RMI_BYTES ? ret[0].u.b.len : 0);
    }

    memset(a, 0, sizeof(a));
    a[0].type = RMI_INT; a[0].u.i = client;
    rmi_call(gpu, "client_close", a, 1, ret, 1, &nret);
    return 0;
}
