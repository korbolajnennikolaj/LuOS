// SPDX-License-Identifier: MIT
// Copyright (c) 2026 korbolajnennikolaj

#include "drivers/GPU/gfx_lib.h"
#include "drivers/GPU/gpu_core.h"
#include "drivers/GPU/gpu_demo_math.h"
#include "drivers/GPU/mesa.h"
#include "drivers/GPU/mesa_sigs.h"
#include "drivers/GPU/gpu_gl_surface_context.h"
#include "drivers/GPU/gpu_gl_dma.h"
/* Optional managed DMA resource provider; host executable unit tests can
 * omit it, the kernel links the real implementation. */
extern bool gpu_gl_dmabufs_drop(int owner,int64_t session,bool host_alive) __attribute__((weak));
#include "drivers/GPU/mesa_gl_defs.h"

#include "components/Memory/heap.h"
#include "components/logger.h"
#include "drivers/Input/keyboard_driver.h"
#include "drivers/Video/limine_video_driver.h"
#include "kernel/lkpi/lkpi.h"
#include "kernel/proc/syscall.h"
#include "kernel/scheduler/scheduler.h"

#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define GLS_ERR 1
#define GLS_OK 0

#define GLS_TIMEOUT_MS 1180000
#define GLS_FRAME_TIMEOUT_MS 180000
#define GLS_PIX_TIMEOUT_MS 240000

#define GLS_UPLOAD_CHUNK (16 * 1024)

struct gls {
    int cl;
    uint32_t epoch; /* nonzero for epoch-pinned native lease */
    uint16_t last_op;
    bool software, reported_slow;
    char err[128];
    uint64_t r64;
    uint16_t rlen;
    uint8_t rbuf[512];
};

#define GLS_A(...) \
    (uint8_t)(sizeof((uint64_t[]){__VA_ARGS__}) / sizeof(uint64_t)), (const uint64_t[]){__VA_ARGS__}
#define GLS_A0 0, NULL

struct gls_fbo {
    uint32_t tex;
    uint32_t depth;
    uint32_t fbo;
};

static uint64_t msnow(void) { return sys_monotonic_ns() / 1000000ULL; }

static inline uint64_t f32b(float f) {
    uint32_t u;
    memcpy(&u, &f, 4);
    return u;
}

static void gls_fail(struct gls *g, const char *what) {
    if (!g->err[0]) snprintf(g->err, sizeof(g->err), "%s", what);
}

static int gls_flush(struct gls *g, uint32_t timeout_ms) {
    const uint32_t requested=timeout_ms;
    if (g->epoch) {
        if (!mesa_ready() || mesa_epoch_get() != g->epoch) return GLS_ERR;
        /* A software renderer may JIT a new pipeline during a draw. Keep the
         * hardware KMS deadline and a separate finite CPU-renderer deadline. */
        uint32_t cap=g->software ? 30000u : 3000u;
        if (timeout_ms > cap) timeout_ms = cap;
    }
    uint64_t start=msnow();
    int r = gpu_flush(g->cl, timeout_ms);
    if (r != GPU_OK) {
        LOG_WARNING("GL flush failed: code=%d op=%u elapsed=%llu ms limit=%u requested=%u",
                    r,(unsigned)g->last_op,(unsigned long long)(msnow()-start),timeout_ms,requested);
        if (!g->err[0]) snprintf(g->err, sizeof(g->err), "gpu_flush: %d", r);
        return GLS_ERR;
    }
    if(g->software && !g->reported_slow && msnow()-start>=3000) {
        g->reported_slow=true;
        LOG_INFO("Mesa software GL op=%u completed after %llu ms",
                 (unsigned)g->last_op,(unsigned long long)(msnow()-start));
    }
    return GLS_OK;
}

static int gls_put(struct gls *g, uint16_t op, uint8_t argc, const uint64_t *args,
                   const void *payload, uint32_t payload_len) {
    g->last_op=op;
    if (payload_len > 0xFFFF) {
        gls_fail(g, "payload too large");
        return GLS_ERR;
    }
    int r = gpu_cmd_gl(g->cl, op, argc, args, payload, (uint16_t)payload_len, 0);
    if (r) {
        if (!g->err[0]) snprintf(g->err, sizeof(g->err), "encode op 0x%x: %d", op, r);
        return GLS_ERR;
    }
    return GLS_OK;
}

static int gls_call(struct gls *g, uint16_t op, uint8_t argc, const uint64_t *args,
                    const void *payload, uint32_t payload_len) {
    if (gpu_cmd_begin(g->cl)) {
        gls_fail(g, "cmd begin");
        return GLS_ERR;
    }
    if (gls_put(g, op, argc, args, payload, payload_len)) return GLS_ERR;
    return gls_flush(g, GLS_TIMEOUT_MS);
}

static int gls_one(struct gls *g, uint16_t op, uint8_t argc, const uint64_t *args) {
    return gls_call(g, op, argc, args, NULL, 0);
}

static int gls_res(struct gls *g, uint16_t op, uint8_t argc, const uint64_t *args,
                   const void *payload, uint32_t payload_len, uint16_t cap) {
    if (gpu_cmd_begin(g->cl)) {
        gls_fail(g, "cmd begin");
        return GLS_ERR;
    }
    if (payload_len > 0xFFFF ||
        gpu_cmd_gl(g->cl, op, argc, args, payload, (uint16_t)payload_len, cap + 8)) {
        gls_fail(g, "cmd encode");
        return GLS_ERR;
    }
    if (gls_flush(g, GLS_TIMEOUT_MS)) return GLS_ERR;
    uint16_t len = 0;
    memset(g->rbuf, 0, sizeof(g->rbuf));
    if (gpu_result(g->cl, 0, g->rbuf, cap, &len)) {
        gls_fail(g, "result fetch");
        return GLS_ERR;
    }
    g->rlen = len;
    g->r64 = 0;
    memcpy(&g->r64, g->rbuf, len < 8 ? len : 8);
    return GLS_OK;
}

static uint32_t gls_ret32(struct gls *g) { return (uint32_t)g->r64; }

static int gls_gen(struct gls *g, uint16_t op, uint32_t *out) {
    if (gls_res(g, op, GLS_A(1, 0), NULL, 0, 8)) return GLS_ERR;
    memcpy(out, g->rbuf, 4);
    if (!*out) {
        gls_fail(g, "object name 0");
        return GLS_ERR;
    }
    return GLS_OK;
}

static void gls_delete(struct gls *g, uint16_t op, uint32_t *name) {
    if (!*name) return;
    gls_call(g, op, GLS_A(1, 0), name, 4);
    *name = 0;
}

static int gls_check(struct gls *g, const char *what) {
    if (gls_res(g, GPU_CMD_GL_GET_ERROR, GLS_A0, NULL, 0, 8)) return GLS_ERR;
    if (g->epoch && g->rlen<4) {gls_fail(g,"missing GL error result");return GLS_ERR;}
    uint32_t e = gls_ret32(g);
    if (e != 0) {
        snprintf(g->err, sizeof(g->err), "%s: glGetError=0x%x", what, e);
        return GLS_ERR;
    }
    return GLS_OK;
}

static int gls_reset_state(struct gls *g) {
    if (gfx_gl_reset_client(g->cl)) {
        gls_fail(g, "GL state reset");
        return GLS_ERR;
    }
    return GLS_OK;
}

static int gls_shader(struct gls *g, uint32_t type, const char *src, uint32_t *id_out) {
    if (gls_res(g, GPU_CMD_GL_CREATE_SHADER, GLS_A(type), NULL, 0, 8)) return GLS_ERR;
    uint32_t id = gls_ret32(g);
    if (!id) {
        gls_fail(g, "glCreateShader returned 0");
        return GLS_ERR;
    }
    *id_out = id;

    uint32_t srclen = (uint32_t)strlen(src);
    uint8_t payload[1024];
    const uint32_t str_off = 8;
    uint32_t total = str_off + srclen + 1;
    if (total > sizeof(payload)) {
        gls_fail(g, "shader source too long");
        return GLS_ERR;
    }
    memset(payload, 0, str_off);
    memcpy(payload, &str_off, 4);
    memcpy(payload + str_off, src, srclen + 1);
    if (gls_call(g, GPU_CMD_GL_SHADER_SOURCE, GLS_A(id, 1, 0, 0xFFFE), payload, total))
        return GLS_ERR;
    if (gls_one(g, GPU_CMD_GL_COMPILE_SHADER, GLS_A(id))) return GLS_ERR;

    if (gls_res(g, GPU_CMD_GL_GET_SHADERIV, GLS_A(id, GL_COMPILE_STATUS, 0), NULL, 0, 8))
        return GLS_ERR;
    uint32_t ok = 0;
    memcpy(&ok, g->rbuf, 4);
    if (!ok) {
        uint32_t loglen = 0;
        if (!gls_res(g, GPU_CMD_GL_GET_SHADERIV, GLS_A(id, GL_INFO_LOG_LENGTH, 0), NULL, 0, 8))
            memcpy(&loglen, g->rbuf, 4);
        snprintf(g->err, sizeof(g->err), "shader 0x%x compile failed (log %u bytes)", type, loglen);
        return GLS_ERR;
    }
    return GLS_OK;
}

static int gls_program(struct gls *g, uint32_t vs, uint32_t fs, const char *names, int nattr,
                       uint32_t *prog_out) {
    if (gls_res(g, GPU_CMD_GL_CREATE_PROGRAM, GLS_A0, NULL, 0, 8)) return GLS_ERR;
    uint32_t prog = gls_ret32(g);
    if (!prog) {
        gls_fail(g, "glCreateProgram returned 0");
        return GLS_ERR;
    }
    *prog_out = prog;
    if (gls_one(g, GPU_CMD_GL_ATTACH_SHADER, GLS_A(prog, vs))) return GLS_ERR;
    if (gls_one(g, GPU_CMD_GL_ATTACH_SHADER, GLS_A(prog, fs))) return GLS_ERR;

    uint32_t names_len = 0;
    for (int i = 0; i < nattr; i++) names_len += (uint32_t)strlen(names + names_len) + 1;
    uint32_t off = 0;
    for (int i = 0; i < nattr; i++) {
        if (gls_call(g, GPU_CMD_GL_BIND_ATTRIB_LOCATION, GLS_A(prog, (uint64_t)i, off), names,
                     names_len))
            return GLS_ERR;
        off += (uint32_t)strlen(names + off) + 1;
    }
    if (gls_one(g, GPU_CMD_GL_LINK_PROGRAM, GLS_A(prog))) return GLS_ERR;
    if (gls_res(g, GPU_CMD_GL_GET_PROGRAMIV, GLS_A(prog, GL_LINK_STATUS, 0), NULL, 0, 8))
        return GLS_ERR;
    uint32_t ok = 0;
    memcpy(&ok, g->rbuf, 4);
    if (!ok) {
        gls_fail(g, "program link failed");
        return GLS_ERR;
    }
    return GLS_OK;
}

static int gls_uniform_location(struct gls *g, uint32_t prog, const char *name, int32_t *loc) {
    uint32_t len = (uint32_t)strlen(name) + 1;
    if (gls_res(g, GPU_CMD_GL_GET_UNIFORM_LOCATION, GLS_A(prog, 0), name, len, 8)) return GLS_ERR;
    if (g->rlen < 4) {
        gls_fail(g, "glGetUniformLocation: no result");
        return GLS_ERR;
    }
    *loc = (int32_t)gls_ret32(g);
    if (*loc < 0) {
        snprintf(g->err, sizeof(g->err), "uniform '%s' not found", name);
        return GLS_ERR;
    }
    return GLS_OK;
}

static int gls_upload(struct gls *g, const void *data, uint32_t bytes) {
    if (gls_one(g, GPU_CMD_GL_BUFFER_DATA, GLS_A(GL_ARRAY_BUFFER, bytes, 0xFFFE, GL_STATIC_DRAW)))
        return GLS_ERR;
    const uint8_t *p = data;
    for (uint32_t off = 0; off < bytes; off += GLS_UPLOAD_CHUNK) {
        uint32_t n = bytes - off < GLS_UPLOAD_CHUNK ? bytes - off : GLS_UPLOAD_CHUNK;
        if (gls_call(g, GPU_CMD_GL_BUFFER_SUB_DATA, GLS_A(GL_ARRAY_BUFFER, off, n, 0), p + off, n))
            return GLS_ERR;
    }
    return gls_check(g, "vertex upload");
}

static int gls_setup_fbo(struct gls *g, uint32_t w, uint32_t h, struct gls_fbo *f) {
    memset(f, 0, sizeof(*f));
    if (gls_gen(g, GPU_CMD_GL_GEN_TEXTURES, &f->tex)) return GLS_ERR;
    if (gls_one(g, GPU_CMD_GL_BIND_TEXTURE, GLS_A(GL_TEXTURE_2D, f->tex))) return GLS_ERR;
    if (gls_one(g, GPU_CMD_GL_TEX_PARAMETERI, GLS_A(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR)))
        return GLS_ERR;
    if (gls_one(g, GPU_CMD_GL_TEX_PARAMETERI, GLS_A(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR)))
        return GLS_ERR;

    uint64_t texargs[9] = {GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0};
    uint64_t extra[3] = {GL_RGBA, GL_UNSIGNED_BYTE, 0xFFFE};
    if (gpu_cmd_begin(g->cl)) return GLS_ERR;
    if (gls_put(g, GPU_CMD_GL_TEX_IMAGE2D, 9, texargs, extra, sizeof(extra))) return GLS_ERR;
    if (gls_flush(g, GLS_TIMEOUT_MS)) return GLS_ERR;

    if (gls_gen(g, GPU_CMD_GL_GEN_RENDERBUFFERS, &f->depth)) return GLS_ERR;
    if (gls_one(g, GPU_CMD_GL_BIND_RENDERBUFFER, GLS_A(GL_RENDERBUFFER, f->depth))) return GLS_ERR;
    if (gls_one(g, GPU_CMD_GL_RENDERBUFFER_STORAGE, GLS_A(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, w, h)))
        return GLS_ERR;

    if (gls_gen(g, GPU_CMD_GL_GEN_FRAMEBUFFERS, &f->fbo)) return GLS_ERR;
    if (gls_one(g, GPU_CMD_GL_BIND_FRAMEBUFFER, GLS_A(GL_FRAMEBUFFER, f->fbo))) return GLS_ERR;
    if (gls_one(g, GPU_CMD_GL_FRAMEBUFFER_TEXTURE2D,
                GLS_A(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, f->tex, 0)))
        return GLS_ERR;
    if (gls_one(g, GPU_CMD_GL_FRAMEBUFFER_RENDERBUFFER,
                GLS_A(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, f->depth)))
        return GLS_ERR;
    if (gls_res(g, GPU_CMD_GL_CHECK_FRAMEBUFFER_STATUS, GLS_A(GL_FRAMEBUFFER), NULL, 0, 8))
        return GLS_ERR;
    uint32_t st = gls_ret32(g);
    if (st != GL_FRAMEBUFFER_COMPLETE) {
        snprintf(g->err, sizeof(g->err), "FBO incomplete (0x%x)", st);
        return GLS_ERR;
    }
    if (gls_one(g, GPU_CMD_GL_VIEWPORT, GLS_A(0, 0, w, h))) return GLS_ERR;
    return gls_check(g, "FBO setup");
}

static void gls_free_fbo(struct gls *g, struct gls_fbo *f) {
    gls_one(g, GPU_CMD_GL_BIND_FRAMEBUFFER, GLS_A(GL_FRAMEBUFFER, 0));
    gls_delete(g, GPU_CMD_GL_DELETE_FRAMEBUFFERS, &f->fbo);
    gls_delete(g, GPU_CMD_GL_DELETE_RENDERBUFFERS, &f->depth);
    gls_delete(g, GPU_CMD_GL_DELETE_TEXTURES, &f->tex);
}

static int gls_readback(struct gls *g, uint32_t w, uint32_t h) {
    uint64_t marker = 0xFFFF;
    if (gls_put(g, GPU_CMD_GL_READ_PIXELS, GLS_A(0, 0, w, h, GL_BGRA, GL_UNSIGNED_BYTE, 0xFFFF),
                &marker, 8))
        return GLS_ERR;
    if (gls_put(g, GPU_CMD_MESA_PIX, GLS_A((uint64_t)w * h * 4), NULL, 0)) return GLS_ERR;
    return gls_flush(g, GLS_FRAME_TIMEOUT_MS > GLS_PIX_TIMEOUT_MS ? GLS_FRAME_TIMEOUT_MS : GLS_PIX_TIMEOUT_MS);
}

#define GLS_ZC_BUFS 3
#define GLS_ZC_TIMEOUT_MS 20000

struct gls_zc {
    int n;
    int cur;
    uint32_t w, h;
    uint64_t dpy;
    uint64_t bo[GLS_ZC_BUFS];
    uint64_t img[GLS_ZC_BUFS];
    uint32_t rb[GLS_ZC_BUFS];
    uint32_t fbo[GLS_ZC_BUFS];
    int slot[GLS_ZC_BUFS];
    uint32_t depth;
    bool copy;
    uint32_t rcolor;
    uint32_t rfbo;
};

static void gls_zc_free(struct gls *g, struct gls_zc *z) {
    if (!z->dpy) return;
    gls_one(g, GPU_CMD_GL_BIND_FRAMEBUFFER, GLS_A(GL_FRAMEBUFFER, 0));
    for (int i = 0; i < GLS_ZC_BUFS; i++) {
        gls_delete(g, GPU_CMD_GL_DELETE_FRAMEBUFFERS, &z->fbo[i]);
        gls_delete(g, GPU_CMD_GL_DELETE_RENDERBUFFERS, &z->rb[i]);
    }
    gls_delete(g, GPU_CMD_GL_DELETE_RENDERBUFFERS, &z->depth);
    gls_delete(g, GPU_CMD_GL_DELETE_FRAMEBUFFERS, &z->rfbo);
    gls_delete(g, GPU_CMD_GL_DELETE_RENDERBUFFERS, &z->rcolor);
    struct mesa_dc *d = mesa_dc_new();
    if (d) {
        int calls = 0;
        for (int i = 0; i < GLS_ZC_BUFS; i++) {
            if (z->img[i] && mesa_dc_call(d, "eglDestroyImageKHR", 2, (uint64_t[]){z->dpy, z->img[i]}, 0, 0) >= 0)
                calls++;
            if (z->bo[i] && mesa_dc_call(d, "gbm_bo_destroy", 1, (uint64_t[]){z->bo[i]}, 0, 0) >= 0) calls++;
        }
        if (calls && mesa_dc_run(d, NULL, 0, NULL, 0, GLS_ZC_TIMEOUT_MS)) gls_fail(g, "scanout release");
        mesa_dc_free(d);
    } else gls_fail(g, "scanout release allocation");
    memset(z, 0, sizeof(*z));
}

static int gls_zc_setup(struct gls *g, gpu_present *pt, struct gls_zc *z) {
    memset(z, 0, sizeof(*z));
    struct mesa_card_ctx mc;
    if (!pt->kms || !mesa_card_context(&mc) || mc.dev_idx != pt->dev_idx) return GLS_ERR;
    z->w = pt->fb_w;
    z->h = pt->fb_h;
    z->dpy = mc.dpy;
    const struct gpu_device *zd = gpu_get_device(mc.dev_idx);
    z->copy = zd && strcmp(zd->driver, "nouveau") == 0;
    struct mesa_dc *d = mesa_dc_new();
    if (!d) return GLS_ERR;
    uint64_t rets[4 * GLS_ZC_BUFS];
    for (int i = 0; i < GLS_ZC_BUFS; i++)
        mesa_dc_call(d, "gbm_bo_create", 5, (uint64_t[]){mc.gbm, z->w, z->h, 0x34325258u, 1u | 4u | 16u}, 0, 0);
    int r = mesa_dc_run(d, rets, GLS_ZC_BUFS, NULL, 0, GLS_ZC_TIMEOUT_MS);
    mesa_dc_free(d);
    for (int i = 0; i < GLS_ZC_BUFS; i++) z->bo[i] = r ? 0 : rets[i];
    for (int i = 0; i < GLS_ZC_BUFS; i++)
        if (!z->bo[i]) goto fail;

    d = mesa_dc_new();
    if (!d) goto fail;
    for (int i = 0; i < GLS_ZC_BUFS; i++) {
        mesa_dc_call(d, "gbm_bo_get_handle", 1, (uint64_t[]){z->bo[i]}, 0, 0);
        mesa_dc_call(d, "gbm_bo_get_stride", 1, (uint64_t[]){z->bo[i]}, 0, 0);
        mesa_dc_call(d, "eglCreateImageKHR", 5, (uint64_t[]){mc.dpy, 0, 0x30B0, z->bo[i], 0}, 0, 0);
    }
    r = mesa_dc_run(d, rets, 3 * GLS_ZC_BUFS, NULL, 0, GLS_ZC_TIMEOUT_MS);
    mesa_dc_free(d);
    if (r) goto fail;
    for (int i = 0; i < GLS_ZC_BUFS; i++) z->img[i] = rets[3 * i + 2];

    void *host = mesa_host_drm_file(mc.drm_fd);
    if (!host) goto fail;
    for (int i = 0; i < GLS_ZC_BUFS; i++) {
        z->slot[i] = -1;
        if (!z->img[i]) continue;
        z->slot[i] = gpu_present_zc_add(pt, host, (uint32_t)rets[3 * i], (uint32_t)rets[3 * i + 1]);
    }
    lkpi_file_put(host);
    for (int i = 0; i < GLS_ZC_BUFS; i++)
        if (!z->img[i] || z->slot[i] < 0) goto fail;

    if (gls_gen(g, GPU_CMD_GL_GEN_RENDERBUFFERS, &z->depth)) goto fail;
    if (gls_one(g, GPU_CMD_GL_BIND_RENDERBUFFER, GLS_A(GL_RENDERBUFFER, z->depth))) goto fail;
    if (gls_one(g, GPU_CMD_GL_RENDERBUFFER_STORAGE, GLS_A(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, z->w, z->h)))
        goto fail;
    for (int i = 0; i < GLS_ZC_BUFS; i++) {
        if (gls_gen(g, GPU_CMD_GL_GEN_RENDERBUFFERS, &z->rb[i])) goto fail;
        if (gls_one(g, GPU_CMD_GL_BIND_RENDERBUFFER, GLS_A(GL_RENDERBUFFER, z->rb[i]))) goto fail;
        d = mesa_dc_new();
        if (!d) goto fail;
        mesa_dc_call(d, "glEGLImageTargetRenderbufferStorageOES", 2, (uint64_t[]){GL_RENDERBUFFER, z->img[i]}, 0,
                     0);
        r = mesa_dc_run(d, NULL, 0, NULL, 0, GLS_ZC_TIMEOUT_MS);
        mesa_dc_free(d);
        if (r) goto fail;
        if (gls_gen(g, GPU_CMD_GL_GEN_FRAMEBUFFERS, &z->fbo[i])) goto fail;
        if (gls_one(g, GPU_CMD_GL_BIND_FRAMEBUFFER, GLS_A(GL_FRAMEBUFFER, z->fbo[i]))) goto fail;
        if (gls_one(g, GPU_CMD_GL_FRAMEBUFFER_RENDERBUFFER,
                    GLS_A(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, z->rb[i])))
            goto fail;
        if (!z->copy && gls_one(g, GPU_CMD_GL_FRAMEBUFFER_RENDERBUFFER,
                                GLS_A(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, z->depth)))
            goto fail;
        if (gls_res(g, GPU_CMD_GL_CHECK_FRAMEBUFFER_STATUS, GLS_A(GL_FRAMEBUFFER), NULL, 0, 8)) goto fail;
        if (gls_ret32(g) != GL_FRAMEBUFFER_COMPLETE) goto fail;
    }
    if (z->copy) {
        if (gls_gen(g, GPU_CMD_GL_GEN_RENDERBUFFERS, &z->rcolor)) goto fail;
        if (gls_one(g, GPU_CMD_GL_BIND_RENDERBUFFER, GLS_A(GL_RENDERBUFFER, z->rcolor))) goto fail;
        if (gls_one(g, GPU_CMD_GL_RENDERBUFFER_STORAGE, GLS_A(GL_RENDERBUFFER, GL_RGBA8, z->w, z->h))) goto fail;
        if (gls_gen(g, GPU_CMD_GL_GEN_FRAMEBUFFERS, &z->rfbo)) goto fail;
        if (gls_one(g, GPU_CMD_GL_BIND_FRAMEBUFFER, GLS_A(GL_FRAMEBUFFER, z->rfbo))) goto fail;
        if (gls_one(g, GPU_CMD_GL_FRAMEBUFFER_RENDERBUFFER,
                    GLS_A(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, z->rcolor)))
            goto fail;
        if (gls_one(g, GPU_CMD_GL_FRAMEBUFFER_RENDERBUFFER,
                    GLS_A(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, z->depth)))
            goto fail;
        if (gls_res(g, GPU_CMD_GL_CHECK_FRAMEBUFFER_STATUS, GLS_A(GL_FRAMEBUFFER), NULL, 0, 8)) goto fail;
        if (gls_ret32(g) != GL_FRAMEBUFFER_COMPLETE) goto fail;
    }
    if (gls_one(g, GPU_CMD_GL_VIEWPORT, GLS_A(0, 0, z->w, z->h))) goto fail;
    if (gls_check(g, "scanout buffers")) goto fail;
    z->n = GLS_ZC_BUFS;
    if (z->copy)
        LOG_INFO("present: GPU renders off-screen and blits each frame into %d scanout buffers %ux%u, no CPU copy",
                 z->n, z->w, z->h);
    else
        LOG_INFO("present: GPU renders straight into %d scanout buffers %ux%u, no CPU copy", z->n, z->w, z->h);
    return GLS_OK;

fail:
    LOG_WARNING("present: scanout buffers unavailable on this renderer");
    g->err[0] = '\0';
    gls_zc_free(g, z);
    gpu_present_zc_reset(pt);
    return GLS_ERR;
}

/* Renderbuffer-only FBO: no private texture name can be guessed by a client. */
static int gls_software_setup(struct gls *g,gpu_present *pt,struct gls_zc *z,uint64_t dpy) {
    z->dpy=dpy; z->w=pt->fb_w; z->h=pt->fb_h;
    if (gls_gen(g,GPU_CMD_GL_GEN_RENDERBUFFERS,&z->rb[0]) ||
        gls_one(g,GPU_CMD_GL_BIND_RENDERBUFFER,GLS_A(GL_RENDERBUFFER,z->rb[0])) ||
        gls_one(g,GPU_CMD_GL_RENDERBUFFER_STORAGE,GLS_A(GL_RENDERBUFFER,GL_RGBA8,z->w,z->h)) ||
        gls_gen(g,GPU_CMD_GL_GEN_RENDERBUFFERS,&z->depth) ||
        gls_one(g,GPU_CMD_GL_BIND_RENDERBUFFER,GLS_A(GL_RENDERBUFFER,z->depth)) ||
        gls_one(g,GPU_CMD_GL_RENDERBUFFER_STORAGE,GLS_A(GL_RENDERBUFFER,GL_DEPTH24_STENCIL8,z->w,z->h)) ||
        gls_gen(g,GPU_CMD_GL_GEN_FRAMEBUFFERS,&z->fbo[0]) ||
        gls_one(g,GPU_CMD_GL_BIND_FRAMEBUFFER,GLS_A(GL_FRAMEBUFFER,z->fbo[0])) ||
        gls_one(g,GPU_CMD_GL_FRAMEBUFFER_RENDERBUFFER,GLS_A(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_RENDERBUFFER,z->rb[0])) ||
        gls_one(g,GPU_CMD_GL_FRAMEBUFFER_RENDERBUFFER,GLS_A(GL_FRAMEBUFFER,GL_DEPTH_STENCIL_ATTACHMENT,GL_RENDERBUFFER,z->depth)) ||
        gls_res(g,GPU_CMD_GL_CHECK_FRAMEBUFFER_STATUS,GLS_A(GL_FRAMEBUFFER),NULL,0,8) ||
        gls_ret32(g)!=GL_FRAMEBUFFER_COMPLETE ||
        gls_one(g,GPU_CMD_GL_VIEWPORT,GLS_A(0,0,z->w,z->h)) ||
        gls_check(g,"software framebuffer")) return GLS_ERR;
    z->n=1;
    return GLS_OK;
}

static int gls_zc_bind(struct gls *g, gpu_present *pt, struct gls_zc *z) {
    if (pt->lease_card && gpu_present_zc_acquire(pt, z->slot[z->cur])) {
        gls_fail(g, "scanout acquire");
        return GLS_ERR;
    }
    return gls_put(g, GPU_CMD_GL_BIND_FRAMEBUFFER, GLS_A(GL_FRAMEBUFFER, z->copy ? z->rfbo : z->fbo[z->cur]), NULL, 0);
}

static int gls_zc_finish(struct gls *g, gpu_present *pt, struct gls_zc *z) {
    if (gls_put(g, GPU_CMD_GL_FINISH, GLS_A0, NULL, 0)) return GLS_ERR;
    if (gls_flush(g, GLS_FRAME_TIMEOUT_MS)) return GLS_ERR;
    if (pt->lease_card && gls_check(g, "render/finish")) return GLS_ERR;
    if (gpu_present_zc_show(pt, z->slot[z->cur])) {
        gls_fail(g, "scanout flip");
        return GLS_ERR;
    }
    z->cur = (z->cur + 1) % z->n;
    return GLS_OK;
}

static int gls_zc_show(struct gls *g, gpu_present *pt, struct gls_zc *z) {
    if (pt->software) {
        if (gls_put(g,GPU_CMD_GL_BIND_FRAMEBUFFER,GLS_A(GL_READ_FRAMEBUFFER,z->fbo[0]),NULL,0) ||
            gls_put(g,GPU_CMD_GL_READ_BUFFER,GLS_A(GL_COLOR_ATTACHMENT0),NULL,0) ||
            gls_readback(g,z->w,z->h) || gls_check(g,"software readback") ||
            !mesa_pix_complete(z->w*z->h*4u) ||
            gpu_present_software_frame(pt,(const uint32_t *)mesa_pix_data(),true)) return GLS_ERR;
        return GLS_OK;
    }
    if (z->copy) {
        if (gls_put(g, GPU_CMD_GL_BIND_FRAMEBUFFER, GLS_A(GL_READ_FRAMEBUFFER, z->rfbo), NULL, 0) ||
            gls_put(g, GPU_CMD_GL_READ_BUFFER, GLS_A(GL_COLOR_ATTACHMENT0), NULL, 0)) return GLS_ERR;
        if (gls_put(g, GPU_CMD_GL_BIND_FRAMEBUFFER, GLS_A(GL_DRAW_FRAMEBUFFER, z->fbo[z->cur]), NULL, 0) ||
            gls_put(g, GPU_CMD_GL_DRAW_BUFFER, GLS_A(GL_COLOR_ATTACHMENT0), NULL, 0))
            return GLS_ERR;
        uint64_t blit_tail[4] = {z->w, z->h, GL_COLOR_BUFFER_BIT, GL_NEAREST};
        if (gls_put(g, GPU_CMD_GL_BLIT_FRAMEBUFFER, GLS_A(0, 0, z->w, z->h, 0, 0), blit_tail, sizeof(blit_tail)))
            return GLS_ERR;
    }
    return gls_zc_finish(g, pt, z);
}

/* Deliberately small native API, not an unrestricted GL command decoder.
 * BO, EGLImage, FB, VBO, shader and DRM file names never leave the kernel. */
static struct {
    struct gls g;
    struct gls_zc z;
    gpu_present pt;
    uint64_t dpy, boot_ctx, private_ctx;
    uint32_t vs, fs, prog, vbo;
    struct gls_fbo rgba;
    int rgba_w, rgba_h, next_y;
    int64_t h;
    int pid;
    bool reset_host;
    bool surface, acquired, scissor, srgb;
    bool compatibility, in_begin;
    uint32_t pending_error;
    uint32_t draw_fbo, read_fbo, bound_rb, default_draw, default_read;
    uint32_t app_fbo[64], app_rb[64];
} lease;
static int lease_gate;
static int64_t lease_serial; /* never wrap or reuse */
static void enter_lease(void) {
    while (__atomic_exchange_n(&lease_gate, 1, __ATOMIC_ACQUIRE)) scheduler_sleep_ms(1);
}
static void leave_lease(void) { __atomic_store_n(&lease_gate, 0, __ATOMIC_RELEASE); }

/* A fresh, unshared context isolates native frames from other clients' GL
 * masks, arrays and object names. The Mesa host dispatches context creation
 * and binding on its single render thread. */
static bool lease_context(bool create) {
    struct mesa_dc *d = mesa_dc_new();
    if (!d) return false;
    int a, b;
    if (create) {
        uint32_t end = 0x3038; /* EGL_NONE */
        uint32_t off = lease.surface ?
            mesa_dc_in(d,lease.compatibility?gpu_gl_surface_compat_attrs:gpu_gl_surface_context_attrs,sizeof(gpu_gl_surface_context_attrs)) :
            mesa_dc_in(d,&end,sizeof(end));
        a = mesa_dc_call(d, "eglCreateContext", 4, (uint64_t[]){lease.dpy,0,0,off}, 1u<<3, 0);
        b = mesa_dc_call(d, "eglMakeCurrent", 4, (uint64_t[]){lease.dpy,0,0,0}, 0, 1u<<3);
    } else {
        a = mesa_dc_call(d, "eglMakeCurrent", 4, (uint64_t[]){lease.dpy,0,0,lease.boot_ctx}, 0, 0);
        b = mesa_dc_call(d, "eglDestroyContext", 2, (uint64_t[]){lease.dpy,lease.private_ctx}, 0, 0);
    }
    uint64_t ret[2] = {0,0};
    bool ok = a == 0 && b == 1 && !mesa_dc_run(d, ret, 2, NULL, 0, 3000) && ret[0] && ret[1];
    if (ok && create) lease.private_ctx = ret[0];
    mesa_dc_free(d);
    return ok;
}

static int lease_destroy(void) {
    struct gls *g = &lease.g;
    if (lease.in_begin) lease.reset_host=true;
    int status = gpu_present_lease_close(&lease.pt);
    if (g->cl >= 0) {
        gpu_cmd_abort(g->cl); /* harmless if there is no unfinished CPU batch */
        bool host_alive = !lease.reset_host && g->epoch && mesa_ready() && g->epoch == mesa_epoch_get();
        if (lease.surface && lease.h && gpu_gl_dmabufs_drop &&
            !gpu_gl_dmabufs_drop(lease.pid,lease.h,host_alive)) lease.reset_host=true;
        if (!lease.reset_host && g->epoch && mesa_ready() && g->epoch == mesa_epoch_get()) {
            if (lease.rgba.tex || lease.rgba.fbo) gls_free_fbo(g, &lease.rgba);
            gls_zc_free(g, &lease.z);
            gls_one(g, GPU_CMD_GL_USE_PROGRAM, GLS_A(0));
            gls_delete(g, GPU_CMD_GL_DELETE_BUFFERS, &lease.vbo);
            if (lease.prog) gls_one(g, GPU_CMD_GL_DELETE_PROGRAM, GLS_A(lease.prog));
            if (lease.vs) gls_one(g, GPU_CMD_GL_DELETE_SHADER, GLS_A(lease.vs));
            if (lease.fs) gls_one(g, GPU_CMD_GL_DELETE_SHADER, GLS_A(lease.fs));
            if (lease.private_ctx && !lease_context(false)) lease.reset_host = true;
            if (g->err[0]) lease.reset_host = true;
        }
        if (g->epoch && lease.reset_host) mesa_retire_pinned_host();
        gpu_client_close(g->cl);
    }
    if (g->epoch) mesa_unpin_host();
    memset(&lease.rgba, 0, sizeof(lease.rgba));
    lease.rgba_w = lease.rgba_h = lease.next_y = 0;
    lease.h = 0;
    __atomic_store_n(&lease.pid, 0, __ATOMIC_RELEASE);
    return status;
}

static void lease_watch(void *arg) {
    int64_t h = (int64_t)(uintptr_t)arg;
    for (;;) {
        scheduler_sleep_ms(500);
        enter_lease();
        bool done = lease.h != h;
        if (!done && (!mesa_ready() || lease.g.epoch != mesa_epoch_get() || !gpu_present_lease_alive(&lease.pt))) {
            lease_destroy();
            done = true;
        }
        leave_lease();
        if (done) return;
    }
}

void gpu_scanout_drop(int owner) {
    /* owner==0: a stack reconfiguration, including one racing acquisition. */
    if (owner && __atomic_load_n(&lease.pid, __ATOMIC_ACQUIRE) != owner) return;
    enter_lease();
    if (lease.h && (!owner || lease.pid == owner)) lease_destroy();
    leave_lease();
}

static int lease_open(int owner, int dev, int mon, bool surface, bool compatibility,int64_t *handle, int *mode, int *w, int *h) {
    static const char vs[] = "#version 120\nattribute vec2 pos; attribute vec4 col; varying vec4 c;"
        "void main(){c=col;gl_Position=vec4(pos,0.,1.);}";
    static const char fs[] = "#version 120\nvarying vec4 c; void main(){gl_FragColor=c;}";
    struct mesa_card_ctx mc;
    if (owner <= 0 || !handle || !mode || !w || !h || (!surface && dev<0)) return GPU_ERR_PARAM;
    enter_lease();
    if (lease.h || lease_serial == INT64_MAX) { leave_lease(); return GPU_ERR_BUSY; }
    memset(&lease.g, 0, sizeof(lease.g));
    memset(&lease.z, 0, sizeof(lease.z));
    lease.reset_host = false;
    lease.private_ctx = 0;
    lease.prog = lease.vbo = lease.vs = lease.fs = 0;
    lease.surface=surface;lease.acquired=lease.scissor=lease.srgb=false;
    lease.compatibility=compatibility;lease.in_begin=false;lease.pending_error=0;
    lease.draw_fbo=lease.read_fbo=lease.bound_rb=0;
    lease.default_draw=lease.default_read=GL_COLOR_ATTACHMENT0;
    memset(lease.app_fbo,0,sizeof(lease.app_fbo));memset(lease.app_rb,0,sizeof(lease.app_rb));
    lease.g.cl = -1;
    __atomic_store_n(&lease.pid, owner, __ATOMIC_RELEASE);
    int rc = gpu_present_lease_open(&lease.pt, dev, mon);
    if (rc) goto fail;
    lease.g.software=lease.pt.software;
    if ((rc = mesa_start()) || !mesa_pin_host(&lease.g.epoch)) { rc = GPU_ERR_UNSUPPORTED; goto fail; }
    if (!mesa_surface_context(&mc) || mc.dev_idx != lease.pt.dev_idx) { rc = GPU_ERR_UNSUPPORTED; goto fail; }
    lease.g.cl = gpu_client_open_exclusive(lease.pt.dev_idx);
    if (lease.g.cl < 0) { rc = lease.g.cl; goto fail; }
    struct gls *g = &lease.g;
    rc = GPU_ERR_UNSUPPORTED;
    lease.dpy = mc.dpy; lease.boot_ctx = mc.ctx;
    if (!lease_context(true)) goto fail;
    if (surface) {
        /* Pointer offsets for GL vertex arrays/elements are safe only in a
         * real core profile (client-memory arrays are forbidden). */
        if (gls_res(g,GPU_CMD_GL_GET_INTEGERV,GLS_A(GL_CONTEXT_PROFILE_MASK,0),NULL,0,8) ||
            g->rlen<4 || !(gls_ret32(g)&(compatibility?GL_CONTEXT_COMPATIBILITY_PROFILE_BIT:GL_CONTEXT_CORE_PROFILE_BIT)) ||
            gls_res(g,GPU_CMD_GL_GET_INTEGERV,GLS_A(GL_MAJOR_VERSION,0),NULL,0,8) ||
            g->rlen<4 || gls_ret32(g)<3) goto fail;
        bool version3=gls_ret32(g)==3;
        if (gls_res(g,GPU_CMD_GL_GET_INTEGERV,GLS_A(GL_MINOR_VERSION,0),NULL,0,8) ||
            g->rlen<4 || (version3&&gls_ret32(g)<3) ||
            gls_res(g,GPU_CMD_GL_GET_INTEGERV,GLS_A(GL_CONTEXT_FLAGS,0),NULL,0,8) ||
            g->rlen<4 || !(gls_ret32(g)&GL_CONTEXT_FLAG_ROBUST_ACCESS_BIT) ||
            gls_res(g,GPU_CMD_GL_GET_INTEGERV,GLS_A(GL_RESET_NOTIFICATION_STRATEGY,0),NULL,0,8) ||
            g->rlen<4 || gls_ret32(g)!=GL_LOSE_CONTEXT_ON_RESET ||
            gls_check(g,"GL context")) goto fail;
    }
    if (lease.pt.software) {
        if (gls_software_setup(g,&lease.pt,&lease.z,lease.dpy)) goto fail;
    } else if (gls_zc_setup(g, &lease.pt, &lease.z)) goto fail;
    if (surface && (gls_one(g,GPU_CMD_GL_BIND_RENDERBUFFER,GLS_A(GL_RENDERBUFFER,0)) ||
        gls_one(g,GPU_CMD_GL_BIND_FRAMEBUFFER,GLS_A(GL_FRAMEBUFFER,0)) || gls_check(g,"surface namespace"))) goto fail;
    if (!surface && (gls_shader(g, GL_VERTEX_SHADER, vs, &lease.vs) || gls_shader(g, GL_FRAGMENT_SHADER, fs, &lease.fs) ||
        gls_program(g, lease.vs, lease.fs, "pos\0col", 2, &lease.prog) ||
        gls_gen(g, GPU_CMD_GL_GEN_BUFFERS, &lease.vbo) ||
        gls_one(g, GPU_CMD_GL_BIND_BUFFER, GLS_A(GL_ARRAY_BUFFER, lease.vbo)) ||
        gls_one(g, GPU_CMD_GL_USE_PROGRAM, GLS_A(lease.prog)) ||
        gls_one(g, GPU_CMD_GL_ENABLE_VERTEX_ATTRIB_ARRAY, GLS_A(0)) ||
        gls_one(g, GPU_CMD_GL_ENABLE_VERTEX_ATTRIB_ARRAY, GLS_A(1)) ||
        gls_one(g, GPU_CMD_GL_VERTEX_ATTRIB_POINTER, GLS_A(0, 2, GL_SHORT, 1, 8, 0)) ||
        gls_one(g, GPU_CMD_GL_VERTEX_ATTRIB_POINTER, GLS_A(1, 4, GL_UNSIGNED_BYTE, 1, 8, 4)) ||
        gls_check(g, "scanout pipeline"))) goto fail;
    lease.h = ++lease_serial;
    if (!task_create_ex("scanout-watch", lease_watch, (void *)(uintptr_t)lease.h, PRIO_DEFAULT, -1, 64*1024)) {
        rc = GPU_ERR_NOMEM; goto fail;
    }
    *handle = lease.h; *mode = lease.pt.software?3:(lease.z.copy ? 2 : 1); *w = lease.z.w; *h = lease.z.h;
    leave_lease();
    return GPU_OK;
fail:
    lease.reset_host = true;
    lease_destroy();
    leave_lease();
    return rc;
}

int gpu_scanout_open(int owner,int dev,int mon,int64_t *h,int *mode,int *w,int *height) {
    return lease_open(owner,dev,mon,false,false,h,mode,w,height);
}
int gpu_gl_surface_open(int owner,int dev,int mon,int64_t *h,int *mode,int *w,int *height) {
    return lease_open(owner,dev,mon,true,false,h,mode,w,height);
}
int gpu_gl_surface_open_profile(int owner,int dev,int mon,bool compatibility,int64_t *h,int *mode,int *w,int *height) {
    return lease_open(owner,dev,mon,true,compatibility,h,mode,w,height);
}

static bool surface_owned(int owner,int64_t h) {
    return owner>0 && h>0 && lease.pid==owner && lease.h==h && lease.surface;
}
static bool surface_alive(void) {
    return gpu_present_lease_alive(&lease.pt) && mesa_ready() && lease.g.epoch==mesa_epoch_get();
}
static int surface_lost(const char *operation,int line) {
    LOG_WARNING("OpenGL surface lost during %s:%d op=%u: %s (epoch %u/%u ready=%d)",
                operation,line,(unsigned)lease.g.last_op,lease.g.err[0]?lease.g.err:"transport or display failure",
                lease.g.epoch,mesa_epoch_get(),mesa_ready());
    lease.reset_host=true;lease_destroy();return GPU_ERR_DRM;
}
#define surface_broken() surface_lost(__func__,__LINE__)
static uint32_t surface_default(void) {
    return lease.z.copy ? lease.z.rfbo : lease.z.fbo[lease.z.cur];
}
/* Trusted DMA-backed source operations use exactly the same owner gate as
 * all surface commands. No private GL/FBO/GBM pointer is an RMI result. */
int gpu_gl_dma_session_enter(int owner,int64_t session,bool acquired,struct gpu_gl_dma_session_view *out) {
    if (!out) return GPU_ERR_PARAM;
    enter_lease();
    if (!surface_owned(owner,session) || (acquired && !lease.acquired)) {
        leave_lease();return GPU_ERR_STATE;
    }
    if (!surface_alive() || lease.reset_host || !lease.private_ctx) {
        int r=surface_broken();leave_lease();return r;
    }
    if (lease.pt.software) {leave_lease();return GPU_ERR_UNSUPPORTED;}
    struct mesa_card_ctx mc;
    if (!mesa_card_context(&mc) || mc.dev_idx!=lease.pt.dev_idx || mc.dpy!=lease.dpy) {
        int r=surface_broken();leave_lease();return r;
    }
    *out=(struct gpu_gl_dma_session_view){.owner=owner,.session=session,.epoch=lease.g.epoch,
        .width=lease.pt.fb_w,.height=lease.pt.fb_h,.target_fbo=acquired?surface_default():0,
        .gbm=mc.gbm,.dpy=lease.dpy};
    return GPU_OK;
}
void gpu_gl_dma_session_poison(void) {lease.reset_host=true;}
void gpu_gl_dma_session_leave(void) {
    if (lease.surface && lease.h && lease.reset_host) (void)lease_destroy();
    leave_lease();
}
static bool surface_name(const uint32_t *names,uint64_t name) {
    if (!name || name>UINT32_MAX) return false;
    for (unsigned i=0;i<64;i++) if (names[i]==name) return true;
    return false;
}
static int surface_free_name(const uint32_t *names) {
    for (int i=0;i<64;i++) if (!names[i]) return i;
    return -1;
}
static void surface_forget(uint32_t *names,uint32_t name) {
    for (unsigned i=0;i<64;i++) if (names[i]==name) names[i]=0;
}
static bool surface_target(uint64_t t) {
    return t==GL_FRAMEBUFFER || t==GL_READ_FRAMEBUFFER || t==GL_DRAW_FRAMEBUFFER;
}
static uint32_t surface_bound(uint64_t t) {
    return t==GL_READ_FRAMEBUFFER ? lease.read_fbo : lease.draw_fbo;
}

int gpu_gl_surface_acquire(int owner,int64_t h) {
    enter_lease();
    int r=GPU_ERR_STATE;
    struct gls *g=&lease.g;
    if (surface_owned(owner,h) && !lease.acquired) {
        /* A swap changes the backing of logical framebuffer zero, not
         * the application's draw/read bindings or buffer selection. */
        if (!surface_alive() || gpu_cmd_begin(g->cl) || gls_zc_bind(g,&lease.pt,&lease.z) ||
            gls_put(g,GPU_CMD_GL_DRAW_BUFFER,GLS_A(lease.default_draw),NULL,0) ||
            gls_put(g,GPU_CMD_GL_READ_BUFFER,GLS_A(lease.default_read),NULL,0) ||
            (lease.draw_fbo && gls_put(g,GPU_CMD_GL_BIND_FRAMEBUFFER,GLS_A(GL_DRAW_FRAMEBUFFER,lease.draw_fbo),NULL,0)) ||
            (lease.read_fbo && gls_put(g,GPU_CMD_GL_BIND_FRAMEBUFFER,GLS_A(GL_READ_FRAMEBUFFER,lease.read_fbo),NULL,0)) ||
            gls_flush(g,GLS_FRAME_TIMEOUT_MS) || gls_check(g,"surface acquire")) r=surface_broken();
        else {lease.acquired=true;r=GPU_OK;}
    }
    leave_lease();return r;
}

int gpu_gl_surface_present(int owner,int64_t h) {
    enter_lease();
    int r=GPU_ERR_STATE;
    struct gls *g=&lease.g;
    if (surface_owned(owner,h) && lease.acquired && !lease.in_begin) {
        if (!surface_alive() || gpu_cmd_begin(g->cl) ||
            (lease.z.copy && lease.scissor && gls_put(g,GPU_CMD_GL_DISABLE,GLS_A(GL_SCISSOR_TEST),NULL,0)) ||
            (lease.z.copy && lease.srgb && gls_put(g,GPU_CMD_GL_DISABLE,GLS_A(GL_FRAMEBUFFER_SRGB),NULL,0)) ||
            gls_zc_show(g,&lease.pt,&lease.z) ||
            (lease.z.copy && lease.scissor && gls_one(g,GPU_CMD_GL_ENABLE,GLS_A(GL_SCISSOR_TEST))) ||
            (lease.z.copy && lease.srgb && gls_one(g,GPU_CMD_GL_ENABLE,GLS_A(GL_FRAMEBUFFER_SRGB)))) r=surface_broken();
        else {lease.acquired=false;r=GPU_OK;}
    }
    leave_lease();return r;
}

/* Guard the kernel-owned framebuffer/renderbuffer names. The RMI layer has
 * already proved the exact typed layout of each command; no public client
 * ID or unrestricted Mesa method is issued for this private session. */
static uint32_t surface_buffer_binding(uint64_t target) {
    switch(target) {
    case GL_ARRAY_BUFFER:return GL_ARRAY_BUFFER_BINDING;
    case GL_ELEMENT_ARRAY_BUFFER:return GL_ELEMENT_ARRAY_BUFFER_BINDING;
    case GL_COPY_READ_BUFFER:return GL_COPY_READ_BUFFER_BINDING;
    case GL_COPY_WRITE_BUFFER:return GL_COPY_WRITE_BUFFER_BINDING;
    case GL_UNIFORM_BUFFER:return GL_UNIFORM_BUFFER_BINDING;
    default:return 0;
    }
}
static int surface_buffer_extent(struct gls *g,uint64_t target,uint64_t off,uint64_t bytes) {
    uint32_t binding=surface_buffer_binding(target);
    if(!binding) return GPU_ERR_PARAM;
    if(gls_res(g,GPU_CMD_GL_GET_INTEGERV,GLS_A(binding,0),NULL,0,8)||g->rlen<4)
        return GPU_ERR_DRM;
    if(!gls_ret32(g)) return GPU_ERR_PARAM;
    if(gls_res(g,GPU_CMD_GL_GET_BUFFER_PARAMETERI64V,GLS_A(target,GL_BUFFER_SIZE,0),NULL,0,8)||
       g->rlen<8) return GPU_ERR_DRM;
    uint64_t size=g->r64;
    if(gls_check(g,"surface buffer extent")) return GPU_ERR_DRM;
    return size<=INT64_MAX && off<=size && bytes<=size-off?GPU_OK:GPU_ERR_PARAM;
}

int gpu_gl_surface_command(int owner,int64_t h,uint16_t op,uint8_t argc,uint64_t *a,
    const void *payload,uint16_t plen,uint16_t cap,void *out,uint16_t *out_len) {
    if (!a || !out || !out_len || op<GPU_CMD_GL_FIRST || op>=GPU_CMD_GL_FIRST+GPU_CMD_GL_COUNT || cap<GPU_RESULT_HDR || cap>4096) return GPU_ERR_PARAM;
    enter_lease();
    int r=GPU_ERR_STATE, add=-1;uint32_t *names=NULL,logical=0,deleted=0,draw_modes[16];
    struct gls *g=&lease.g;
    if (!surface_owned(owner,h) || !lease.acquired) goto done;
    if (!surface_alive()) {r=surface_broken();goto done;}
    bool immediate = false, legacy = false;
    switch(op) {
    case GPU_CMD_GL_COLOR3F: case GPU_CMD_GL_COLOR4F: case GPU_CMD_GL_COLOR3UB: case GPU_CMD_GL_COLOR4UB:
    case GPU_CMD_GL_NORMAL3F: case GPU_CMD_GL_TEX_COORD1F: case GPU_CMD_GL_TEX_COORD2F:
    case GPU_CMD_GL_TEX_COORD3F: case GPU_CMD_GL_TEX_COORD4F:
    case GPU_CMD_GL_VERTEX2F: case GPU_CMD_GL_VERTEX3F: case GPU_CMD_GL_VERTEX4F:
    case GPU_CMD_GL_VERTEX2D: case GPU_CMD_GL_VERTEX3D: case GPU_CMD_GL_VERTEX4D:
        immediate = true; /* fall through */
    case GPU_CMD_GL_MATRIX_MODE: case GPU_CMD_GL_LOAD_IDENTITY: case GPU_CMD_GL_PUSH_MATRIX:
    case GPU_CMD_GL_POP_MATRIX: case GPU_CMD_GL_ROTATEF: case GPU_CMD_GL_ROTATED:
    case GPU_CMD_GL_TRANSLATEF: case GPU_CMD_GL_TRANSLATED: case GPU_CMD_GL_SCALEF:
    case GPU_CMD_GL_SCALED: case GPU_CMD_GL_FRUSTUM: case GPU_CMD_GL_ORTHO:
    case GPU_CMD_GL_BEGIN: case GPU_CMD_GL_END: case GPU_CMD_GL_ALPHA_FUNC:
    case GPU_CMD_GL_COLOR_MATERIAL: case GPU_CMD_GL_SHADE_MODEL:
        legacy = true; break;
    default:break;
    }
    if (legacy && !lease.compatibility) goto invalid;
    if (op==GPU_CMD_GL_GET_ERROR) {
        uint64_t error=lease.pending_error;
        if (lease.in_begin && !error) error=GL_INVALID_OPERATION;
        lease.pending_error=0;
        if (cap-GPU_RESULT_HDR!=8) goto invalid;
        memcpy(out,&error,8);*out_len=8;r=GPU_OK;goto done;
    }
    if (lease.in_begin && !immediate && op!=GPU_CMD_GL_END) goto invalid;
    if (op==GPU_CMD_GL_END && !lease.in_begin) goto invalid;
    if (op==GPU_CMD_GL_BEGIN && (lease.in_begin || a[0]>GL_POLYGON)) goto invalid;
    switch(op) {
    case GPU_CMD_GL_GET_INTEGERV:
        if(a[0]==GL_DRAW_FRAMEBUFFER_BINDING || a[0]==GL_READ_FRAMEBUFFER_BINDING ||
            ((!lease.draw_fbo)&&(a[0]==GL_DRAW_BUFFER||a[0]==GL_DRAW_BUFFER0)) ||
            ((!lease.read_fbo)&&a[0]==GL_READ_BUFFER)){
            if(cap-GPU_RESULT_HDR!=4)goto invalid;
            uint32_t val;
            if(a[0]==GL_DRAW_FRAMEBUFFER_BINDING)val=lease.draw_fbo;
            else if(a[0]==GL_READ_FRAMEBUFFER_BINDING)val=lease.read_fbo;
            else if(a[0]==GL_READ_BUFFER)val=lease.default_read==GL_NONE?GL_NONE:GL_BACK;
            else val=lease.default_draw==GL_NONE?GL_NONE:GL_BACK;
            memcpy(out,&val,4);*out_len=4;r=GPU_OK;goto done;
        }
        break;
    case GPU_CMD_GL_COPY_BUFFER_SUB_DATA: {
        int e=surface_buffer_extent(g,a[0],a[2],a[4]);
        if(!e)e=surface_buffer_extent(g,a[1],a[3],a[4]);
        if(e==GPU_ERR_DRM) {r=surface_broken();goto done;}
        if(e)goto invalid;
        break;
    }
    case GPU_CMD_GL_BIND_BUFFER_BASE:
    case GPU_CMD_GL_BIND_BUFFER_RANGE: {
        if(!a[2])break;
        if(gls_res(g,GPU_CMD_GL_IS_BUFFER,GLS_A(a[2]),NULL,0,8)||g->rlen<1) {
            r=surface_broken();goto done;
        }
        if(!(uint8_t)gls_ret32(g))goto invalid;
        if(op==GPU_CMD_GL_BIND_BUFFER_BASE)break;
        if(gls_res(g,GPU_CMD_GL_GET_INTEGERV,GLS_A(GL_COPY_READ_BUFFER_BINDING,0),NULL,0,8)||g->rlen<4) {
            r=surface_broken();goto done;
        }
        uint32_t old=gls_ret32(g);
        if(gls_one(g,GPU_CMD_GL_BIND_BUFFER,GLS_A(GL_COPY_READ_BUFFER,a[2]))) {
            r=surface_broken();goto done;
        }
        int e=surface_buffer_extent(g,GL_COPY_READ_BUFFER,a[3],a[4]);
        if(gls_one(g,GPU_CMD_GL_BIND_BUFFER,GLS_A(GL_COPY_READ_BUFFER,old))||
            e==GPU_ERR_DRM || gls_check(g,"restore read binding")) {
            r=surface_broken();goto done;
        }
        if(e)goto invalid;
        break;
    }
    case GPU_CMD_GL_DRAW_RANGE_ELEMENTS:
    case GPU_CMD_GL_DRAW_ELEMENTS_INSTANCED:
    case GPU_CMD_GL_VERTEX_ATTRIB_POINTER:
    case GPU_CMD_GL_VERTEX_ATTRIB_I_POINTER:
    case GPU_CMD_GL_DRAW_ELEMENTS: {
        /* Do not rely solely on core-profile client-memory prohibition.
         * Verify an actual local VBO/EBO is bound before passing any offset. */
        bool range=op==GPU_CMD_GL_DRAW_RANGE_ELEMENTS;
        bool indexed=range || op==GPU_CMD_GL_DRAW_ELEMENTS || op==GPU_CMD_GL_DRAW_ELEMENTS_INSTANCED;
        uint32_t binding=indexed?GL_ELEMENT_ARRAY_BUFFER_BINDING:GL_ARRAY_BUFFER_BINDING;
        uint32_t target=indexed?GL_ELEMENT_ARRAY_BUFFER:GL_ARRAY_BUFFER;
        uint64_t offset=indexed?a[range?5:3]:(op==GPU_CMD_GL_VERTEX_ATTRIB_I_POINTER?a[4]:a[5]);
        if (gls_res(g,GPU_CMD_GL_GET_INTEGERV,GLS_A(binding,0),NULL,0,8) || g->rlen<4) {
            r=surface_broken();goto done;
        }
        uint32_t bound=gls_ret32(g);
        if (gls_check(g,"surface buffer binding")) {r=surface_broken();goto done;}
        if (!bound) goto invalid;
        if (gls_res(g,GPU_CMD_GL_GET_BUFFER_PARAMETERI64V,GLS_A(target,GL_BUFFER_SIZE,0),NULL,0,8) ||
            g->rlen<8) {r=surface_broken();goto done;}
        uint64_t size=g->r64,need=0;
        if (indexed) {
            uint64_t type=a[range?4:2];
            need=a[range?3:1]*(type==GL_UNSIGNED_INT?4u:(type==GL_UNSIGNED_SHORT?2u:1u));
        }
        if (gls_check(g,"surface buffer extent")) {r=surface_broken();goto done;}
        if (size>INT64_MAX || offset>size || need>size-offset) goto invalid;
        break;
    }
    case GPU_CMD_GL_BIND_FRAMEBUFFER:
        if (!surface_target(a[0]) || (a[1]&&!surface_name(lease.app_fbo,a[1]))) goto invalid;
        logical=(uint32_t)a[1];if (!logical) a[1]=surface_default();
        break;
    case GPU_CMD_GL_BIND_RENDERBUFFER:
        if (a[0]!=GL_RENDERBUFFER || (a[1]&&!surface_name(lease.app_rb,a[1]))) goto invalid;
        break;
    case GPU_CMD_GL_RENDERBUFFER_STORAGE:
        if (!surface_name(lease.app_rb,lease.bound_rb)) goto invalid;
        break;
    case GPU_CMD_GL_FRAMEBUFFER_RENDERBUFFER:
        if (!surface_target(a[0]) || !surface_bound(a[0]) ||
            a[2]!=GL_RENDERBUFFER || (a[3]&&!surface_name(lease.app_rb,a[3]))) goto invalid;
        break;
    case GPU_CMD_GL_FRAMEBUFFER_TEXTURE2D:
        if (!surface_target(a[0]) || !surface_bound(a[0]) || a[2]!=GL_TEXTURE_2D) goto invalid;
        break;
    case GPU_CMD_GL_GEN_FRAMEBUFFERS:
    case GPU_CMD_GL_GEN_RENDERBUFFERS:
        names=op==GPU_CMD_GL_GEN_FRAMEBUFFERS?lease.app_fbo:lease.app_rb;
        add=surface_free_name(names);if (add<0) {r=GPU_ERR_BUSY;goto done;}
        break;
    case GPU_CMD_GL_DELETE_FRAMEBUFFERS:
    case GPU_CMD_GL_DELETE_RENDERBUFFERS:
        names=op==GPU_CMD_GL_DELETE_FRAMEBUFFERS?lease.app_fbo:lease.app_rb;
        if (plen!=4 || !payload) goto invalid;
        memcpy(&deleted,payload,4);
        if (!surface_name(names,deleted)) goto invalid;
        /* Deleting bound FBO would rebind actual GL 0 rather than our
         * logical default; require explicit unbind first. */
        if (op==GPU_CMD_GL_DELETE_FRAMEBUFFERS &&
            (deleted==lease.read_fbo || deleted==lease.draw_fbo)) goto invalid;
        break;
    case GPU_CMD_GL_DRAW_BUFFERS:
        if(a[0]>16 || plen!=a[0]*4 || (a[0]&&!payload))goto invalid;
        if(!lease.draw_fbo && a[0]>1)goto invalid;
        for(uint32_t i=0;i<a[0];i++) {
            memcpy(draw_modes+i,(const uint8_t *)payload+4*i,4);
            if(!lease.draw_fbo) {
                if(draw_modes[i]==GL_BACK)draw_modes[i]=GL_COLOR_ATTACHMENT0;
                if(draw_modes[i]!=GL_NONE && draw_modes[i]!=GL_COLOR_ATTACHMENT0)goto invalid;
            } else if(draw_modes[i]!=GL_NONE &&
                      (draw_modes[i]<GL_COLOR_ATTACHMENT0 || draw_modes[i]>=GL_COLOR_ATTACHMENT0+16))goto invalid;
        }
        if(a[0])payload=draw_modes;
        break;
    case GPU_CMD_GL_DRAW_BUFFER:
    case GPU_CMD_GL_READ_BUFFER:
        /* COLOR_ATTACHMENT0 is the only supported default-buffer selector.
         * Translate GL_BACK for ordinary GL applications. */
        if (!(op==GPU_CMD_GL_DRAW_BUFFER?lease.draw_fbo:lease.read_fbo)) {
            if (a[0]==GL_BACK) a[0]=GL_COLOR_ATTACHMENT0;
            if (a[0]!=GL_COLOR_ATTACHMENT0 && a[0]!=GL_NONE) goto invalid;
        }
        break;
    default:break;
    }
    g->last_op=op;
    if (gpu_cmd_begin(g->cl) || gpu_cmd_gl(g->cl,op,argc,a,payload,plen,cap) ||
        gls_flush(g,GLS_FRAME_TIMEOUT_MS) ||
        gpu_result(g->cl,0,out,cap-GPU_RESULT_HDR,out_len) || *out_len>cap-GPU_RESULT_HDR) {r=surface_broken();goto done;}
    const struct mesa_gl_sig *sig=&mesa_gl_sigs[op-GPU_CMD_GL_FIRST];
    uint16_t expected=sig->out_kind==M_OUT_SRCS?0:cap-GPU_RESULT_HDR;
    if (sig->out_kind==M_OUT_CSTR) {
        /* Translator appends a raw internal return slot. Never export it. */
        if (*out_len!=263) {r=surface_broken();goto done;}
        *out_len=255;
        ((uint8_t*)out)[254]=0;
    } else if (*out_len!=expected) {r=surface_broken();goto done;}
    if (op==GPU_CMD_GL_BEGIN) lease.in_begin=true;
    if (op==GPU_CMD_GL_END) lease.in_begin=false;
    if (!lease.in_begin) {
        if (gls_res(g,GPU_CMD_GL_GET_ERROR,GLS_A0,NULL,0,8) || g->rlen<4) {
            r=surface_broken();goto done;
        }
        uint32_t err=gls_ret32(g);
        if (err==GL_CONTEXT_LOST) {r=surface_broken();goto done;}
        if (err) {
            if (!lease.pending_error) lease.pending_error=err;
            r=GPU_OK;goto done; /* No shadow-state changes on GL error. */
        }
    }
    if (add>=0) {
        uint32_t name=0;
        if (*out_len!=4) {r=surface_broken();goto done;}
        memcpy(&name,out,4);
        if (!name || surface_name(names,name)) {r=surface_broken();goto done;}
        names[add]=name;
    }
    if (deleted) {
        surface_forget(names,deleted);
        if (op==GPU_CMD_GL_DELETE_RENDERBUFFERS && lease.bound_rb==deleted) lease.bound_rb=0;
    }
    if (op==GPU_CMD_GL_BIND_RENDERBUFFER) lease.bound_rb=(uint32_t)a[1];
    if (op==GPU_CMD_GL_BIND_FRAMEBUFFER) {
        if (a[0]!=GL_DRAW_FRAMEBUFFER) lease.read_fbo=logical;
        if (a[0]!=GL_READ_FRAMEBUFFER) lease.draw_fbo=logical;
    }
    if(op==GPU_CMD_GL_DRAW_BUFFER && !lease.draw_fbo)lease.default_draw=(uint32_t)a[0];
    if(op==GPU_CMD_GL_READ_BUFFER && !lease.read_fbo)lease.default_read=(uint32_t)a[0];
    if(op==GPU_CMD_GL_DRAW_BUFFERS && !lease.draw_fbo)lease.default_draw=a[0]?draw_modes[0]:GL_NONE;
    if (op==GPU_CMD_GL_ENABLE || op==GPU_CMD_GL_DISABLE) {
        if (a[0]==GL_SCISSOR_TEST) lease.scissor=op==GPU_CMD_GL_ENABLE;
        if (a[0]==GL_FRAMEBUFFER_SRGB) lease.srgb=op==GPU_CMD_GL_ENABLE;
    }
    r=GPU_OK;goto done;
invalid:r=GPU_ERR_PARAM;
done:leave_lease();return r;
}

int gpu_scanout_frame(int owner, int64_t handle, uint32_t rgb, const void *v, uint32_t bytes) {
    if (owner <= 0 || handle <= 0 || rgb > 0xffffff || bytes > 12288 || bytes % 24 || (!v && bytes))
        return GPU_ERR_PARAM;
    enter_lease();
    int r = GPU_ERR_STATE;
    if (owner != lease.pid || handle != lease.h || lease.surface) goto out;
    struct gls *g = &lease.g;
    r = GPU_ERR_DRM;
    if (!gpu_present_lease_alive(&lease.pt) || !mesa_ready() || mesa_epoch_get() != g->epoch ||
        gpu_cmd_begin(g->cl) || gls_zc_bind(g, &lease.pt, &lease.z) ||
        gls_put(g, GPU_CMD_GL_CLEAR_COLOR, GLS_A(f32b(((rgb>>16)&255)/255.f), f32b(((rgb>>8)&255)/255.f),
                       f32b((rgb&255)/255.f), f32b(1.f)), NULL, 0) ||
        gls_put(g, GPU_CMD_GL_CLEAR, GLS_A(GL_COLOR_BUFFER_BIT), NULL, 0)) goto broken;
    if (bytes && (gls_put(g, GPU_CMD_GL_BUFFER_DATA, GLS_A(GL_ARRAY_BUFFER, bytes, 0, GL_STREAM_DRAW), v, bytes) ||
                  gls_put(g, GPU_CMD_GL_DRAW_ARRAYS, GLS_A(GL_TRIANGLES, 0, bytes/8), NULL, 0))) goto broken;
    if (gls_zc_show(g, &lease.pt, &lease.z)) goto broken;
    r = GPU_OK;
    goto out;
broken:
    lease.reset_host = true;
    lease_destroy(); /* no further write or retry into a possibly-scanned buffer */
out:
    leave_lease();
    return r;
}

/* Generic CPU producer. A small Mesa wire payload is reused only while
 * holding the lease gate (never copy a whole frame into kernel memory). */
#define RGBA_CHUNK 16384u
static struct { uint64_t tail[3]; uint8_t px[RGBA_CHUNK]; } rgba_msg;
int gpu_scanout_rgba_rows(int owner, int64_t h, int w, int height, int y, const void *rgba, uint32_t bytes) {
    if (owner<=0 || h<=0 || !rgba || w<1 || w>2048 || height<1 || height>2048 ||
        y<0 || y>=height || !bytes || bytes>RGBA_CHUNK || bytes%(4u*(unsigned)w)) return GPU_ERR_PARAM;
    int rows=(int)(bytes/(4u*(unsigned)w));
    if (rows>height-y) return GPU_ERR_PARAM;
    enter_lease();
    int r=GPU_ERR_STATE;
    if (lease.pid!=owner || lease.h!=h || lease.surface) goto out;
    struct gls *g=&lease.g;
    if (!gpu_present_lease_alive(&lease.pt) || !mesa_ready() || mesa_epoch_get()!=g->epoch) goto broken;
    /* Row zero explicitly begins or abandons a transaction. No stale strips. */
    if (y && (w!=lease.rgba_w || height!=lease.rgba_h || y!=lease.next_y)) {r=GPU_ERR_PARAM; goto out;}
    if (!y) {
        lease.next_y=0;
        if (w!=lease.rgba_w || height!=lease.rgba_h) {
            if (lease.rgba.tex || lease.rgba.fbo) gls_free_fbo(g,&lease.rgba);
            if (gls_setup_fbo(g,w,height,&lease.rgba)) goto broken;
            lease.rgba_w=w; lease.rgba_h=height;
        }
    }
    rgba_msg.tail[0]=GL_RGBA; rgba_msg.tail[1]=GL_UNSIGNED_BYTE; rgba_msg.tail[2]=0;
    memcpy(rgba_msg.px,rgba,bytes);
    uint64_t a[9]={GL_TEXTURE_2D,0,0,(uint32_t)y,(uint32_t)w,(uint32_t)rows};
    if (gpu_cmd_begin(g->cl) || gls_put(g,GPU_CMD_GL_BIND_TEXTURE,GLS_A(GL_TEXTURE_2D,lease.rgba.tex),NULL,0) ||
        gls_put(g,GPU_CMD_GL_TEX_SUB_IMAGE2D,9,a,&rgba_msg,bytes+sizeof(rgba_msg.tail)) ||
        gls_flush(g,GLS_TIMEOUT_MS)) goto broken;
    lease.next_y=y+rows; r=GPU_OK; goto out;
broken:
    lease.reset_host=true; lease_destroy(); r=GPU_ERR_DRM;
out:
    leave_lease(); return r;
}
int gpu_scanout_rgba_show(int owner,int64_t h) {
    if (owner<=0 || h<=0) return GPU_ERR_PARAM;
    enter_lease();
    int r=GPU_ERR_STATE;
    if (lease.pid!=owner || lease.h!=h || lease.surface) goto out;
    struct gls *g=&lease.g; struct gls_zc *z=&lease.z; gpu_present *pt=&lease.pt;
    if (!gpu_present_lease_alive(pt) || !mesa_ready() || mesa_epoch_get()!=g->epoch) goto broken;
    if (!lease.rgba_h || lease.next_y!=lease.rgba_h) {r=GPU_ERR_PARAM;goto out;}
    uint32_t w=lease.rgba_w,ht=lease.rgba_h;
    uint32_t dw=z->w,dh=(uint32_t)((uint64_t)dw*ht/w);
    if (dh>z->h) {dh=z->h;dw=(uint32_t)((uint64_t)dh*w/ht);}
    if (!dw || !dh) {r=GPU_ERR_PARAM;goto out;}
    uint32_t x=(z->w-dw)/2,y=(z->h-dh)/2;
    /* Sampling top-first input requires one Y inversion. Destination is the
     * ACQUIRED scanout slot on both direct and nouveau blit paths. */
    uint64_t blit[4]={x+dw,y,GL_COLOR_BUFFER_BIT,GL_NEAREST};
    if (gpu_present_zc_acquire(pt,z->slot[z->cur]) || gpu_cmd_begin(g->cl) ||
        gls_put(g,GPU_CMD_GL_BIND_FRAMEBUFFER,GLS_A(GL_DRAW_FRAMEBUFFER,z->fbo[z->cur]),NULL,0) ||
        gls_put(g,GPU_CMD_GL_CLEAR_COLOR,GLS_A(0,0,0,f32b(1.f)),NULL,0) ||
        gls_put(g,GPU_CMD_GL_CLEAR,GLS_A(GL_COLOR_BUFFER_BIT),NULL,0) ||
        gls_put(g,GPU_CMD_GL_BIND_FRAMEBUFFER,GLS_A(GL_READ_FRAMEBUFFER,lease.rgba.fbo),NULL,0) ||
        gls_put(g,GPU_CMD_GL_BLIT_FRAMEBUFFER,GLS_A(0,0,w,ht,x,y+dh),blit,sizeof(blit)) ||
        gls_zc_finish(g,pt,z)) goto broken;
    lease.next_y=0; r=GPU_OK;goto out;
broken:
    lease.reset_host=true; lease_destroy(); r=GPU_ERR_DRM;
out:
    leave_lease();return r;
}

int gpu_scanout_close(int owner, int64_t handle) {
    enter_lease();
    int r = owner > 0 && handle > 0 && owner == lease.pid && handle == lease.h ? lease_destroy() : GPU_ERR_STATE;
    leave_lease();
    return r;
}

static bool gls_abort(void) {
    struct keyboard_driver *kbd = get_self_driver(KEYBOARD_DRIVER, VIRTUAL_KEYBOARD);
    if (!kbd) return false;
    struct key_event ev;
    bool stop = false;
    while (kbd->get_key_event(&ev))
        if (ev.code == KEY_ESC) stop = true;
    return stop;
}

static uint32_t gls_fps(uint32_t frames, uint64_t elapsed) {
    return elapsed > 500 ? (uint32_t)(frames * 1000ULL / elapsed) : frames;
}

static const char cube_vs[] =
    "#version 120\n"
    "attribute vec3 pos;\n"
    "attribute vec3 col;\n"
    "uniform mat4 mvp;\n"
    "varying vec3 vcol;\n"
    "void main() { vcol = col; gl_Position = mvp * vec4(pos, 1.0); }\n";
static const char cube_fs[] =
    "#version 120\n"
    "varying vec3 vcol;\n"
    "void main() { gl_FragColor = vec4(vcol, 1.0); }\n";
static const char cube_attrs[] = "pos\0col";

int gpu_gl_cube_run(const gpu_cube_opts *opts, uint32_t *frames_out, uint32_t *fps_out) {
    int ms = mesa_start();
    if (ms) return ms;
    struct gls g;
    memset(&g, 0, sizeof(g));
    g.cl = gpu_client_open(opts->dev_idx >= 0 ? opts->dev_idx : 0, GPU_API_OPENGL);
    if (g.cl < 0) return GPU_ERR_BUSY;

    gpu_present pt;
    int pr = gpu_present_open(&pt, opts, opts->width, opts->height);
    pt.src_bgra = true;
    if (pr) {
        LOG_WARNING("kmscube(GL): present open failed (%d)", pr);
        gpu_client_close(g.cl);
        return pr;
    }

    float verts[DEMO_CUBE_FLOATS];
    dm_cube_build(verts);

    uint32_t vs = 0, fs = 0, prog = 0, vbo = 0;
    struct gls_fbo fb;
    memset(&fb, 0, sizeof(fb));
    int32_t mvp_loc = -1;
    uint32_t frames = 0;
    const char *why = "";
    int rc = GLS_OK;

    if (gls_reset_state(&g)) { rc = GLS_ERR; why = "state reset"; }
    if (!rc && gls_shader(&g, GL_VERTEX_SHADER, cube_vs, &vs)) { rc = GLS_ERR; why = "vertex shader"; }
    if (!rc && gls_shader(&g, GL_FRAGMENT_SHADER, cube_fs, &fs)) { rc = GLS_ERR; why = "fragment shader"; }
    if (!rc && gls_program(&g, vs, fs, cube_attrs, 2, &prog)) { rc = GLS_ERR; why = "program"; }
    if (!rc && gls_uniform_location(&g, prog, "mvp", &mvp_loc)) { rc = GLS_ERR; why = "uniform"; }
    if (!rc && gls_gen(&g, GPU_CMD_GL_GEN_BUFFERS, &vbo)) { rc = GLS_ERR; why = "glGenBuffers"; }
    if (!rc && gls_one(&g, GPU_CMD_GL_BIND_BUFFER, GLS_A(GL_ARRAY_BUFFER, vbo))) { rc = GLS_ERR; why = "bind VBO"; }
    if (!rc && gls_upload(&g, verts, sizeof(verts))) { rc = GLS_ERR; why = "VBO upload"; }
    struct gls_zc zc;
    memset(&zc, 0, sizeof(zc));
    if (!rc && gls_zc_setup(&g, &pt, &zc) == GLS_OK) {
        pt.width = zc.w;
        pt.height = zc.h;
    } else if (!rc && gls_setup_fbo(&g, pt.width, pt.height, &fb)) {
        rc = GLS_ERR;
        why = "FBO";
    }
    if (!rc) {
        int r = gpu_cmd_begin(g.cl);
        r |= gls_put(&g, GPU_CMD_GL_USE_PROGRAM, GLS_A(prog), NULL, 0);
        r |= gls_put(&g, GPU_CMD_GL_ENABLE, GLS_A(GL_DEPTH_TEST), NULL, 0);
        r |= gls_put(&g, GPU_CMD_GL_CLEAR_COLOR,
                     GLS_A(f32b(0.05f), f32b(0.05f), f32b(0.08f), f32b(1.0f)), NULL, 0);
        r |= gls_put(&g, GPU_CMD_GL_ENABLE_VERTEX_ATTRIB_ARRAY, GLS_A(0), NULL, 0);
        r |= gls_put(&g, GPU_CMD_GL_ENABLE_VERTEX_ATTRIB_ARRAY, GLS_A(1), NULL, 0);
        r |= gls_put(&g, GPU_CMD_GL_VERTEX_ATTRIB_POINTER, GLS_A(0, 3, GL_FLOAT, 0, 24, 0), NULL, 0);
        r |= gls_put(&g, GPU_CMD_GL_VERTEX_ATTRIB_POINTER, GLS_A(1, 3, GL_FLOAT, 0, 24, 12), NULL, 0);
        if (r || gls_flush(&g, GLS_TIMEOUT_MS) || gls_check(&g, "cube state")) {
            rc = GLS_ERR;
            why = "pipeline state";
        }
    }

    uint32_t run_ms = opts->seconds ? opts->seconds * 1000 : GPU_CUBE_DEFAULT_SECONDS * 1000;
    uint64_t t0 = msnow();
    while (!rc) {
        uint64_t now = msnow();
        if (now - t0 >= run_ms || gls_abort()) break;

        float mvp[16];
        dm_cube_mvp(mvp, (float)((now - t0) / 1000.0), pt.width, pt.height, 0);

        if (gpu_cmd_begin(g.cl)) break;
        int r = zc.n ? gls_zc_bind(&g, &pt, &zc) : GLS_OK;
        r |= gls_put(&g, GPU_CMD_GL_CLEAR, GLS_A(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT), NULL, 0);
        r |= gls_put(&g, GPU_CMD_GL_UNIFORM_MATRIX4FV, GLS_A((uint32_t)mvp_loc, 1, 0, 0), mvp, sizeof(mvp));
        r |= gls_put(&g, GPU_CMD_GL_DRAW_ARRAYS, GLS_A(GL_TRIANGLES, 0, DEMO_CUBE_VERTS), NULL, 0);
        if (r) break;
        if (zc.n) {
            if (gls_zc_show(&g, &pt, &zc)) break;
        } else {
            if (gls_readback(&g, pt.width, pt.height)) break;
            gpu_present_frame(&pt, (const uint32_t *)mesa_pix_data(), pt.width, pt.height);
        }
        frames++;
    }
    uint64_t elapsed = msnow() - t0;
    if (!rc && !frames && g.err[0]) {
        rc = GLS_ERR;
        why = "frame";
    }

    gpu_present_zc_reset(&pt);
    gls_zc_free(&g, &zc);
    gls_free_fbo(&g, &fb);
    gls_delete(&g, GPU_CMD_GL_DELETE_BUFFERS, &vbo);
    if (prog) gls_one(&g, GPU_CMD_GL_DELETE_PROGRAM, GLS_A(prog));
    if (vs) gls_one(&g, GPU_CMD_GL_DELETE_SHADER, GLS_A(vs));
    if (fs) gls_one(&g, GPU_CMD_GL_DELETE_SHADER, GLS_A(fs));
    gls_reset_state(&g);

    gpu_present_close(&pt);
    if (frames_out) *frames_out = frames;
    if (fps_out) *fps_out = gls_fps(frames, elapsed);
    if (rc) {
        LOG_WARNING("kmscube(GL): failed at %s: %s", why, g.err);
        if (opts->progress) {
            char line[200];
            snprintf(line, sizeof(line), "  OpenGL path failed (%s: %s) - see dmesg", why, g.err);
            opts->progress(opts->user, line);
        }
    } else if (g.err[0]) {
        LOG_WARNING("kmscube(GL): stopped after %u frames: %s", frames, g.err);
    }
    gpu_client_close(g.cl);
    return rc ? GLS_ERR : GLS_OK;
}

#define GEAR_FLOATS_PER_VERT 6
#define GEAR_MAX_VERTS 4096

struct gear_mesh {
    float *data;
    uint32_t verts;
    bool overflow;
};

static void gear_vert(struct gear_mesh *m, const float n[3], float x, float y, float z) {
    if (m->verts >= GEAR_MAX_VERTS) {
        m->overflow = true;
        return;
    }
    float *p = m->data + (size_t)m->verts * GEAR_FLOATS_PER_VERT;
    p[0] = n[0];
    p[1] = n[1];
    p[2] = n[2];
    p[3] = x;
    p[4] = y;
    p[5] = z;
    m->verts++;
}

static void gear_tri(struct gear_mesh *m, const float n[3], const float a[3], const float b[3],
                     const float c[3]) {
    gear_vert(m, n, a[0], a[1], a[2]);
    gear_vert(m, n, b[0], b[1], b[2]);
    gear_vert(m, n, c[0], c[1], c[2]);
}

static void gear_pt(float *p, float r, float ang, float z) {
    p[0] = r * (float)cos((double)ang);
    p[1] = r * (float)sin((double)ang);
    p[2] = z;
}

static void gear_build(struct gear_mesh *m, float inner, float outer, float width, int teeth,
                       float tooth_depth) {
    const float r0 = inner;
    const float r1 = outer - tooth_depth / 2.0f;
    const float r2 = outer + tooth_depth / 2.0f;
    const float da = 2.0f * DEMO_PI / (float)teeth / 4.0f;
    const float hw = width * 0.5f;

    for (int i = 0; i < teeth; i++) {
        float a = (float)i * 2.0f * DEMO_PI / (float)teeth;
        float ang[5] = {a, a + da, a + 2 * da, a + 3 * da, a + 4 * da};

        for (int side = 0; side < 2; side++) {
            float z = side ? -hw : hw;
            float n[3] = {0.0f, 0.0f, side ? -1.0f : 1.0f};
            float i0[3], i4[3], o0[3], o3[3], o4[3], t1[3], t2[3];
            gear_pt(i0, r0, ang[0], z);
            gear_pt(i4, r0, ang[4], z);
            gear_pt(o0, r1, ang[0], z);
            gear_pt(o3, r1, ang[3], z);
            gear_pt(o4, r1, ang[4], z);
            gear_pt(t1, r2, ang[1], z);
            gear_pt(t2, r2, ang[2], z);
            gear_tri(m, n, i0, o0, o3);
            gear_tri(m, n, i0, o3, i4);
            gear_tri(m, n, i4, o3, o4);
            gear_tri(m, n, o0, t1, t2);
            gear_tri(m, n, o0, t2, o3);
        }

        const float pr[5] = {r1, r2, r2, r1, r1};
        for (int s = 0; s < 4; s++) {
            float p[3], q[3], pb[3], qb[3];
            gear_pt(p, pr[s], ang[s], hw);
            gear_pt(q, pr[s + 1], ang[s + 1], hw);
            gear_pt(pb, pr[s], ang[s], -hw);
            gear_pt(qb, pr[s + 1], ang[s + 1], -hw);
            float dx = q[0] - p[0], dy = q[1] - p[1];
            float len = (float)sqrt((double)(dx * dx + dy * dy));
            if (len <= 0.0f) continue;
            float n[3] = {dy / len, -dx / len, 0.0f};
            gear_tri(m, n, p, q, qb);
            gear_tri(m, n, p, qb, pb);
        }

        float c0[3], c1[3], c0b[3], c1b[3];
        gear_pt(c0, r0, ang[0], hw);
        gear_pt(c1, r0, ang[4], hw);
        gear_pt(c0b, r0, ang[0], -hw);
        gear_pt(c1b, r0, ang[4], -hw);
        float mid = (ang[0] + ang[4]) * 0.5f;
        float n[3] = {-(float)cos((double)mid), -(float)sin((double)mid), 0.0f};
        gear_tri(m, n, c0, c1b, c1);
        gear_tri(m, n, c0, c0b, c1b);
    }
}

int gpu_glxgears_run(const gpu_cube_opts *opts, uint32_t *frames_out, uint32_t *fps_out) {
    int ms = mesa_start();
    if (ms) return ms;
    struct gls g;
    memset(&g, 0, sizeof(g));
    g.cl = gpu_client_open(opts->dev_idx >= 0 ? opts->dev_idx : 0, GPU_API_OPENGL);
    if (g.cl < 0) return GPU_ERR_BUSY;

    gpu_present pt;
    int pr = gpu_present_open(&pt, opts, opts->width, opts->height);
    pt.src_bgra = true;
    if (pr) {
        LOG_WARNING("glxgears(GL): present open failed (%d)", pr);
        gpu_client_close(g.cl);
        return pr;
    }

    float *mesh = kmalloc((size_t)GEAR_MAX_VERTS * GEAR_FLOATS_PER_VERT * sizeof(float));
    if (!mesh) {
        gpu_present_close(&pt);
        gpu_client_close(g.cl);
        return GPU_ERR_NOMEM;
    }

    static const struct {
        float inner, outer, width;
        int teeth;
        float color[4];
        float x, y;
        float speed, phase;
    } gear_def[3] = {
        {1.0f, 4.0f, 1.0f, 20, {0.8f, 0.1f, 0.0f, 1.0f}, -3.0f, -2.0f, 1.0f, 0.0f},
        {0.5f, 2.0f, 2.0f, 10, {0.0f, 0.8f, 0.2f, 1.0f}, 3.1f, -2.0f, -2.0f, -9.0f},
        {1.3f, 2.0f, 0.5f, 10, {0.2f, 0.2f, 1.0f, 1.0f}, -3.1f, 4.2f, -2.0f, -25.0f},
    };
    struct gear_mesh gm = {.data = mesh, .verts = 0, .overflow = false};
    uint32_t gear_first[3], gear_count[3];
    for (int i = 0; i < 3; i++) {
        gear_first[i] = gm.verts;
        gear_build(&gm, gear_def[i].inner, gear_def[i].outer, gear_def[i].width,
                   gear_def[i].teeth, 0.7f);
        gear_count[i] = gm.verts - gear_first[i];
    }

    uint32_t frames = 0, vbo = 0;
    struct gls_fbo fb;
    memset(&fb, 0, sizeof(fb));
    int rc = GLS_OK;
    const char *why = "";

    if (gm.overflow) {
        gls_fail(&g, "gear mesh overflow");
        rc = GLS_ERR;
        why = "mesh";
    }
    if (!rc && gls_reset_state(&g)) { rc = GLS_ERR; why = "state reset"; }
    if (!rc && gls_gen(&g, GPU_CMD_GL_GEN_BUFFERS, &vbo)) { rc = GLS_ERR; why = "glGenBuffers"; }
    if (!rc && gls_one(&g, GPU_CMD_GL_BIND_BUFFER, GLS_A(GL_ARRAY_BUFFER, vbo))) { rc = GLS_ERR; why = "bind VBO"; }
    if (!rc && gls_upload(&g, mesh, gm.verts * GEAR_FLOATS_PER_VERT * (uint32_t)sizeof(float))) {
        rc = GLS_ERR;
        why = "VBO upload";
    }
    struct gls_zc zc;
    memset(&zc, 0, sizeof(zc));
    if (!rc && gls_zc_setup(&g, &pt, &zc) == GLS_OK) {
        pt.width = zc.w;
        pt.height = zc.h;
    } else if (!rc && gls_setup_fbo(&g, pt.width, pt.height, &fb)) {
        rc = GLS_ERR;
        why = "FBO";
    }

    float proj[16];
    {
        float aspect = (float)pt.width / (float)(pt.height ? pt.height : 1);
        float top = aspect >= 1.0f ? 1.0f : 1.0f / aspect;
        float fovy = 2.0f * (float)atan((double)(top / 5.0f));
        dm_perspective(proj, fovy, aspect, 5.0f, 60.0f, 0, 1);
    }
    if (!rc) {
        static const float light_pos[4] = {5.0f, 5.0f, 10.0f, 0.0f};
        int r = gpu_cmd_begin(g.cl);
        r |= gls_put(&g, GPU_CMD_GL_ENABLE, GLS_A(GL_DEPTH_TEST), NULL, 0);
        r |= gls_put(&g, GPU_CMD_GL_ENABLE, GLS_A(GL_LIGHTING), NULL, 0);
        r |= gls_put(&g, GPU_CMD_GL_ENABLE, GLS_A(GL_LIGHT0), NULL, 0);
        r |= gls_put(&g, GPU_CMD_GL_FRONT_FACE, GLS_A(GL_CW), NULL, 0);
        r |= gls_put(&g, GPU_CMD_GL_SHADE_MODEL, GLS_A(GL_FLAT), NULL, 0);
        r |= gls_put(&g, GPU_CMD_GL_CLEAR_COLOR,
                     GLS_A(f32b(0.0f), f32b(0.0f), f32b(0.0f), f32b(1.0f)), NULL, 0);
        r |= gls_put(&g, GPU_CMD_GL_MATRIX_MODE, GLS_A(GL_PROJECTION), NULL, 0);
        r |= gls_put(&g, GPU_CMD_GL_LOAD_MATRIXF, GLS_A(0), proj, sizeof(proj));
        r |= gls_put(&g, GPU_CMD_GL_MATRIX_MODE, GLS_A(GL_MODELVIEW), NULL, 0);
        r |= gls_put(&g, GPU_CMD_GL_LOAD_IDENTITY, GLS_A0, NULL, 0);
        r |= gls_put(&g, GPU_CMD_GL_LIGHTFV, GLS_A(GL_LIGHT0, GL_POSITION, 0), light_pos,
                     sizeof(light_pos));
        r |= gls_put(&g, GPU_CMD_GL_ENABLE_CLIENT_STATE, GLS_A(GL_NORMAL_ARRAY), NULL, 0);
        r |= gls_put(&g, GPU_CMD_GL_ENABLE_CLIENT_STATE, GLS_A(GL_VERTEX_ARRAY), NULL, 0);
        r |= gls_put(&g, GPU_CMD_GL_NORMAL_POINTER, GLS_A(GL_FLOAT, 24, 0), NULL, 0);
        r |= gls_put(&g, GPU_CMD_GL_VERTEX_POINTER, GLS_A(3, GL_FLOAT, 24, 12), NULL, 0);
        if (r || gls_flush(&g, GLS_TIMEOUT_MS) || gls_check(&g, "gears state")) {
            rc = GLS_ERR;
            why = "pipeline state";
        }
    }

    uint32_t run_ms = opts->seconds ? opts->seconds * 1000 : GPU_CUBE_DEFAULT_SECONDS * 1000;
    uint64_t t0 = msnow();
    while (!rc) {
        uint64_t now = msnow();
        if (now - t0 >= run_ms || gls_abort()) break;
        float angle = (float)((now - t0) / 1000.0) * 70.0f;

        float view[16], rx[16], ry[16], cam[16];
        dm_translate(cam, 0.0f, 0.0f, -40.0f);
        dm_rotate(rx, 20.0f * DEMO_PI / 180.0f, 1.0f, 0.0f, 0.0f);
        dm_rotate(ry, 30.0f * DEMO_PI / 180.0f, 0.0f, 1.0f, 0.0f);
        dm_mul(view, cam, rx);
        dm_mul(view, view, ry);

        if (gpu_cmd_begin(g.cl)) break;
        int r = zc.n ? gls_zc_bind(&g, &pt, &zc) : GLS_OK;
        r |= gls_put(&g, GPU_CMD_GL_CLEAR, GLS_A(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT), NULL, 0);
        for (int gi = 0; gi < 3 && !r; gi++) {
            float mv[16], tr[16], rz[16];
            float deg = gear_def[gi].speed * angle + gear_def[gi].phase;
            dm_translate(tr, gear_def[gi].x, gear_def[gi].y, 0.0f);
            dm_rotate(rz, deg * DEMO_PI / 180.0f, 0.0f, 0.0f, 1.0f);
            dm_mul(mv, view, tr);
            dm_mul(mv, mv, rz);
            r |= gls_put(&g, GPU_CMD_GL_MATERIALFV,
                         GLS_A(GL_FRONT_AND_BACK, GL_AMBIENT_AND_DIFFUSE, 0), gear_def[gi].color, 16);
            r |= gls_put(&g, GPU_CMD_GL_LOAD_MATRIXF, GLS_A(0), mv, sizeof(mv));
            r |= gls_put(&g, GPU_CMD_GL_DRAW_ARRAYS, GLS_A(GL_TRIANGLES, gear_first[gi], gear_count[gi]),
                         NULL, 0);
        }
        if (r) break;
        if (zc.n) {
            if (gls_zc_show(&g, &pt, &zc)) break;
        } else {
            if (gls_readback(&g, pt.width, pt.height)) break;
            gpu_present_frame(&pt, (const uint32_t *)mesa_pix_data(), pt.width, pt.height);
        }
        frames++;
    }
    uint64_t elapsed = msnow() - t0;
    if (!rc && !frames && g.err[0]) {
        rc = GLS_ERR;
        why = "frame";
    }

    gpu_present_zc_reset(&pt);
    gls_zc_free(&g, &zc);
    gls_free_fbo(&g, &fb);
    gls_delete(&g, GPU_CMD_GL_DELETE_BUFFERS, &vbo);
    gls_reset_state(&g);
    kfree(mesh);

    gpu_present_close(&pt);
    if (frames_out) *frames_out = frames;
    if (fps_out) *fps_out = gls_fps(frames, elapsed);
    if (rc) {
        LOG_WARNING("glxgears(GL): failed at %s: %s", why, g.err);
        if (opts->progress) {
            char line[200];
            snprintf(line, sizeof(line), "  glxgears(GL) failed (%s: %s) - see dmesg", why, g.err);
            opts->progress(opts->user, line);
        }
    } else if (g.err[0]) {
        LOG_WARNING("glxgears(GL): stopped after %u frames: %s", frames, g.err);
    }
    gpu_client_close(g.cl);
    return rc ? GLS_ERR : GLS_OK;
}

static uint32_t shader_crc32(const uint8_t *data, uint32_t len) {
    uint32_t crc = 0xFFFFFFFFu;
    for (uint32_t i = 0; i < len; i++) {
        crc ^= data[i];
        for (int k = 0; k < 8; k++)
            crc = (crc >> 1) ^ (0xEDB88320u & (uint32_t)-(int32_t)(crc & 1));
    }
    return crc ^ 0xFFFFFFFFu;
}

static const char test_vs[] =
    "#version 120\n"
    "attribute vec2 pos;\n"
    "varying vec2 uv;\n"
    "void main() { uv = pos * 0.5 + 0.5; gl_Position = vec4(pos, 0.0, 1.0); }\n";
static const char test_fs[] =
    "#version 120\n"
    "varying vec2 uv;\n"
    "void main() { gl_FragColor = vec4(uv.x, uv.y, 0.5 + 0.5 * sin(uv.x * 6.28), 1.0); }\n";

static const float test_verts[] = {
    -1.0f, -1.0f, 1.0f, -1.0f, 1.0f, 1.0f, -1.0f, -1.0f, 1.0f, 1.0f, -1.0f, 1.0f,
};

int gpu_shader_test_gl(uint32_t *crc_out, char *note, int note_cap) {
    int ms = mesa_start();
    if (ms) return ms;
    struct gls g;
    memset(&g, 0, sizeof(g));
    g.cl = gpu_client_open(0, GPU_API_OPENGL);
    if (g.cl < 0) return GPU_ERR_BUSY;

    uint32_t vs = 0, fs = 0, prog = 0, vbo = 0;
    struct gls_fbo fb;
    memset(&fb, 0, sizeof(fb));
    int rc = GLS_OK;
    const uint32_t w = 128, h = 128;
    if (gls_reset_state(&g)) rc = GLS_ERR;
    if (!rc && gls_shader(&g, GL_VERTEX_SHADER, test_vs, &vs)) rc = GLS_ERR;
    if (!rc && gls_shader(&g, GL_FRAGMENT_SHADER, test_fs, &fs)) rc = GLS_ERR;
    if (!rc && gls_program(&g, vs, fs, "pos", 1, &prog)) rc = GLS_ERR;
    if (!rc && gls_gen(&g, GPU_CMD_GL_GEN_BUFFERS, &vbo)) rc = GLS_ERR;
    if (!rc && gls_one(&g, GPU_CMD_GL_BIND_BUFFER, GLS_A(GL_ARRAY_BUFFER, vbo))) rc = GLS_ERR;
    if (!rc && gls_upload(&g, test_verts, sizeof(test_verts))) rc = GLS_ERR;
    if (!rc && gls_setup_fbo(&g, w, h, &fb)) rc = GLS_ERR;
    if (!rc) {
        int r = gpu_cmd_begin(g.cl);
        r |= gls_put(&g, GPU_CMD_GL_CLEAR, GLS_A(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT), NULL, 0);
        r |= gls_put(&g, GPU_CMD_GL_USE_PROGRAM, GLS_A(prog), NULL, 0);
        r |= gls_put(&g, GPU_CMD_GL_ENABLE_VERTEX_ATTRIB_ARRAY, GLS_A(0), NULL, 0);
        r |= gls_put(&g, GPU_CMD_GL_VERTEX_ATTRIB_POINTER, GLS_A(0, 2, GL_FLOAT, 0, 8, 0), NULL, 0);
        r |= gls_put(&g, GPU_CMD_GL_DRAW_ARRAYS, GLS_A(GL_TRIANGLES, 0, 6), NULL, 0);
        if (r || gls_readback(&g, w, h)) rc = GLS_ERR;
    }
    if (!rc && crc_out) *crc_out = shader_crc32(mesa_pix_data(), w * h * 4);
    if (!rc && note) snprintf(note, note_cap, "GLSL vertex+fragment linked, 128x128 gradient");
    if (rc) LOG_WARNING("gpu-shader(GL): %s", g.err);

    gls_free_fbo(&g, &fb);
    gls_delete(&g, GPU_CMD_GL_DELETE_BUFFERS, &vbo);
    if (prog) gls_one(&g, GPU_CMD_GL_DELETE_PROGRAM, GLS_A(prog));
    if (vs) gls_one(&g, GPU_CMD_GL_DELETE_SHADER, GLS_A(vs));
    if (fs) gls_one(&g, GPU_CMD_GL_DELETE_SHADER, GLS_A(fs));
    gls_reset_state(&g);
    gpu_client_close(g.cl);
    return rc ? GLS_ERR : GLS_OK;
}
