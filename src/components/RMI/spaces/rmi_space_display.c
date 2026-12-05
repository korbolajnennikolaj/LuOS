// SPDX-License-Identifier: MIT
// Copyright (c) 2026 korbolajnennikolaj

#include "components/RMI/rmi_spaces.h"
#include "drivers/Video/limine_video_driver.h"

#include <stdio.h>
#include <string.h>

static int ret_int(rmi_value_t *ret, int cap, int64_t v) {
    if (cap < 1) return RMI_ERR_TOOBIG;
    rmi_value_clear(&ret[0]);
    ret[0].type = RMI_INT;
    ret[0].u.i = v;
    return 1;
}

static int ret_str(rmi_value_t *ret, int cap, const char *s) {
    if (cap < 1) return RMI_ERR_TOOBIG;
    int r = rmi_value_set_str(&ret[0], s);
    return r == RMI_OK ? 1 : r;
}

static int64_t arg_int(const rmi_value_t *a, int n, int i, int64_t def) {
    if (!a || i >= n || i < 0) return def;
    if (a[i].type == RMI_INT || a[i].type == RMI_BOOL) return a[i].u.i;
    if (a[i].type == RMI_FLOAT) return (int64_t)a[i].u.f;
    return def;
}

static void fb(uint32_t *w, uint32_t *h, uint32_t *pitch) {
    uint8_t *pixels = NULL;
    if (!limine_video_fb_info(&pixels, w, h, pitch)) {
        if (w) *w = 0;
        if (h) *h = 0;
        if (pitch) *pitch = 0;
    }
}

static int dget_width(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    (void)a;
    (void)n;
    uint32_t w = 0, h = 0, pitch = 0;
    fb(&w, &h, &pitch);
    return ret_int(ret, cap, (int64_t)w);
}

static int dget_height(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    (void)a;
    (void)n;
    uint32_t w = 0, h = 0, pitch = 0;
    fb(&w, &h, &pitch);
    return ret_int(ret, cap, (int64_t)h);
}

static int dget_pitch(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    (void)a;
    (void)n;
    uint32_t w = 0, h = 0, pitch = 0;
    fb(&w, &h, &pitch);
    return ret_int(ret, cap, (int64_t)pitch);
}

static int dget_headless(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    (void)a;
    (void)n;
    return ret_int(ret, cap, limine_video_is_headless() ? 1 : 0);
}

static int dfn_info(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    (void)a;
    (void)n;
    uint32_t w = 0, h = 0, pitch = 0;
    fb(&w, &h, &pitch);
    char line[160];
    snprintf(line, sizeof(line), "width=%u height=%u pitch=%u bpp=%u headless=%d", w, h, pitch,
             w ? pitch / w * 8 : 0, limine_video_is_headless() ? 1 : 0);
    return ret_str(ret, cap, line);
}

static int dfn_set_resolution(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    struct limine_video_driver *v = return_limine_video_driver();
    if (!v || !v->set_resolution) return RMI_ERR_NOIMPL;
    uint64_t w = (uint64_t)arg_int(a, n, 0, 0);
    uint64_t h = (uint64_t)arg_int(a, n, 1, 0);
    if (w < 320 || h < 200 || w > 7680 || h > 4320) return RMI_ERR_INVAL;
    return v->set_resolution(w, h) ? ret_int(ret, cap, 0) : RMI_ERR_IO;
}

static int dfn_clear(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    (void)a;
    (void)n;
    struct limine_video_driver *v = return_limine_video_driver();
    if (!v || !v->clear) return RMI_ERR_NOIMPL;
    v->clear(0xFF000000u);
    return ret_int(ret, cap, 0);
}

/* Scanout buffer for blit().  Without a display driver the firmware framebuffer is the
 * scanout and the pixels go there directly.  Once gpu-init has bound a driver the firmware
 * buffer is no longer shown: the console draws into its backbuffer and the driver flushes
 * damaged rectangles out of it, so blit() has to draw into that backbuffer and report the
 * rectangle as damaged, otherwise nothing a ring-3 renderer draws reaches the screen. */
static bool display_scanout(uint8_t **fb, uint32_t *w, uint32_t *h, uint32_t *pitch, bool *via_console) {
    *via_console = false;
    if (limine_video_driver_owns_scanout() && limine_video_fb_info(fb, w, h, pitch)) {
        *via_console = true;
        return true;
    }
    return limine_video_fw_info(fb, w, h, pitch);
}

/* Draw a block of 32-bit pixels (0x00RRGGBB, alpha ignored) into the
 * scanout buffer, optionally scaled by an integer factor.  This is
 * the fast path for RMI programs that render on the CPU (DOOM, emulators,
 * software renderers): each call carries at most RMI_MSG_BUF_MAX bytes,
 * so a client splits a frame into horizontal strips and calls blit() once
 * per strip.  Pixels go straight into the scanout buffer, or into the console
 * backbuffer in front of it; no GPU command is submitted. */
static int dfn_blit(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    int64_t dx = arg_int(a, n, 0, 0);
    int64_t dy = arg_int(a, n, 1, 0);
    int64_t w = arg_int(a, n, 2, 0);
    int64_t h = arg_int(a, n, 3, 0);
    int64_t scale = arg_int(a, n, 4, 1);
    if (n < 6 || a[5].type != RMI_BYTES || !a[5].u.b.data) return RMI_ERR_INVAL;
    const uint8_t *px = a[5].u.b.data;
    uint32_t len = a[5].u.b.len;
    if (w <= 0 || h <= 0 || scale < 1 || scale > 8) return RMI_ERR_INVAL;
    if (w > 4096 || h > 4096) return RMI_ERR_INVAL;
    if ((uint64_t)w * (uint64_t)h * 4u > (uint64_t)len) return RMI_ERR_INVAL;
    if (dx < 0 || dy < 0) return RMI_ERR_INVAL;

    uint8_t *fb = NULL;
    uint32_t fw = 0, fh = 0, pitch = 0;
    bool via_console = false;
    if (!display_scanout(&fb, &fw, &fh, &pitch, &via_console) || !fb || !fw || !fh) return RMI_ERR_IO;
    if ((uint64_t)dx >= fw || (uint64_t)dy >= fh) return RMI_ERR_INVAL;
    if ((uint64_t)dx + (uint64_t)w * (uint64_t)scale > fw) return RMI_ERR_INVAL;
    if ((uint64_t)dy + (uint64_t)h * (uint64_t)scale > fh) return RMI_ERR_INVAL;

    for (int64_t y = 0; y < h; y++) {
        const uint32_t *src = (const uint32_t *)(px + (uint64_t)y * (uint64_t)w * 4u);
        for (int64_t s = 0; s < scale; s++) {
            uint32_t *dst = (uint32_t *)(fb + (uint64_t)(dy + y * scale + s) * pitch + (uint64_t)dx * 4u);
            for (int64_t x = 0; x < w; x++) {
                uint32_t p = src[x] | 0xFF000000u;
                for (int64_t k = 0; k < scale; k++) dst[x * scale + k] = p;
            }
        }
    }
    if (via_console) limine_video_damage_rect((uint32_t)dx, (uint32_t)dy, (uint32_t)(w * scale), (uint32_t)(h * scale));
    return ret_int(ret, cap, 0);
}

static const struct rmi_sym_def display_syms[] = {
    RMI_VAR_GETTER("width", RMI_INT, RMI_ACCESS_PUBLIC_READ, dget_width, NULL),
    RMI_VAR_GETTER("height", RMI_INT, RMI_ACCESS_PUBLIC_READ, dget_height, NULL),
    RMI_VAR_GETTER("pitch", RMI_INT, RMI_ACCESS_PUBLIC_READ, dget_pitch, NULL),
    RMI_VAR_GETTER("headless", RMI_INT, RMI_ACCESS_PUBLIC_READ, dget_headless, NULL),
    RMI_FUNC_DEF("info", RMI_ACCESS_PUBLIC_READ, dfn_info, NULL, "() -> str"),
    RMI_FUNC_DEF("set_resolution", RMI_ACCESS_PUBLIC_RW, dfn_set_resolution, NULL, "(width:int, height:int) -> int"),
    RMI_FUNC_DEF("clear", RMI_ACCESS_PUBLIC_RW, dfn_clear, NULL, "() -> int"),
    RMI_FUNC_DEF("blit", RMI_ACCESS_PUBLIC_RW, dfn_blit, NULL,
                 "(x:int, y:int, w:int, h:int, scale:int, pixels:bytes) -> int"),
    RMI_SYM_LAST,
};

RMI_SPACE_REGISTER(display, "framebuffer and display mode", RMI_ACCESS_PUBLIC_READ, display_syms);
