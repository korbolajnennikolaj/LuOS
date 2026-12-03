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

static const struct rmi_sym_def display_syms[] = {
    RMI_VAR_GETTER("width", RMI_INT, RMI_ACCESS_PUBLIC_READ, dget_width, NULL),
    RMI_VAR_GETTER("height", RMI_INT, RMI_ACCESS_PUBLIC_READ, dget_height, NULL),
    RMI_VAR_GETTER("pitch", RMI_INT, RMI_ACCESS_PUBLIC_READ, dget_pitch, NULL),
    RMI_VAR_GETTER("headless", RMI_INT, RMI_ACCESS_PUBLIC_READ, dget_headless, NULL),
    RMI_FUNC_DEF("info", RMI_ACCESS_PUBLIC_READ, dfn_info, NULL, "() -> str"),
    RMI_FUNC_DEF("set_resolution", RMI_ACCESS_PUBLIC_RW, dfn_set_resolution, NULL, "(width:int, height:int) -> int"),
    RMI_FUNC_DEF("clear", RMI_ACCESS_PUBLIC_RW, dfn_clear, NULL, "() -> int"),
    RMI_SYM_LAST,
};

RMI_SPACE_REGISTER(display, "framebuffer and display mode", RMI_ACCESS_PUBLIC_READ, display_syms);
