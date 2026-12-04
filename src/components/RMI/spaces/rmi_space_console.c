// SPDX-License-Identifier: MIT
// Copyright (c) 2026 korbolajnennikolaj

#include "components/RMI/rmi_spaces.h"
#include "drivers/Video/limine_video_driver.h"
#include "kernel/console.h"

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

static const char *arg_str(const rmi_value_t *a, int n, int i, const char *def) {
    if (!a || i >= n || i < 0 || a[i].type != RMI_STR || !a[i].u.s) return def;
    return a[i].u.s;
}

static int64_t arg_int(const rmi_value_t *a, int n, int i, int64_t def) {
    if (!a || i >= n || i < 0) return def;
    if (a[i].type == RMI_INT || a[i].type == RMI_BOOL) return a[i].u.i;
    if (a[i].type == RMI_FLOAT) return (int64_t)a[i].u.f;
    return def;
}

static struct limine_video_driver *video(void) {
    return return_limine_video_driver();
}

static int cfn_write(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    const char *s = arg_str(a, n, 0, "");
    /* Go through the kernel console, not the raw video driver: this keeps
     * the console cursor/scroll state consistent and mirrors the text to
     * the serial log, exactly like kernel printf(). */
    luos_console_write(s);
    return ret_int(ret, cap, (int64_t)strlen(s));
}

static int cfn_clear(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    (void)a;
    (void)n;
    (void)ret;
    (void)cap;
    struct limine_video_driver *v = video();
    if (!v || !v->clear) return RMI_ERR_IO;
    v->clear(LIMINE_COLOR_BLACK);
    return 0;
}

static int cget_width(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    (void)a;
    (void)n;
    uint64_t w = 0, h = 0;
    struct limine_video_driver *v = video();
    if (v && v->get_display_resolution) v->get_display_resolution(&w, &h);
    return ret_int(ret, cap, (int64_t)w);
}

static int cget_height(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    (void)a;
    (void)n;
    uint64_t w = 0, h = 0;
    struct limine_video_driver *v = video();
    if (v && v->get_display_resolution) v->get_display_resolution(&w, &h);
    return ret_int(ret, cap, (int64_t)h);
}

static int cfn_resolution(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    (void)a;
    (void)n;
    uint64_t w = 0, h = 0;
    struct limine_video_driver *v = video();
    if (v && v->get_display_resolution) v->get_display_resolution(&w, &h);
    char buf[64];
    snprintf(buf, sizeof(buf), "%llu x %llu", (unsigned long long)w, (unsigned long long)h);
    return ret_str(ret, cap, buf);
}

static int cfn_set_resolution(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    struct limine_video_driver *v = video();
    if (!v || !v->set_resolution) return RMI_ERR_NOIMPL;
    uint64_t w = (uint64_t)arg_int(a, n, 0, 0);
    uint64_t h = (uint64_t)arg_int(a, n, 1, 0);
    if (w < 320 || h < 200 || w > 7680 || h > 4320) return RMI_ERR_INVAL;
    return v->set_resolution(w, h) ? ret_int(ret, cap, 0) : RMI_ERR_IO;
}

static int cfn_cursor(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    struct limine_video_driver *v = video();
    if (!v || !v->set_cursor_visible) return RMI_ERR_NOIMPL;
    v->set_cursor_visible(arg_int(a, n, 0, 1) != 0);
    return ret_int(ret, cap, 0);
}

static const struct rmi_sym_def console_syms[] = {
    RMI_VAR_GETTER("width", RMI_INT, RMI_ACCESS_PUBLIC_READ, cget_width, NULL),
    RMI_VAR_GETTER("height", RMI_INT, RMI_ACCESS_PUBLIC_READ, cget_height, NULL),
    RMI_FUNC_DEF("write", RMI_ACCESS_PUBLIC_RW, cfn_write, NULL, "(text:str) -> int"),
    RMI_FUNC_DEF("clear", RMI_ACCESS_PUBLIC_RW, cfn_clear, NULL, "()"),
    RMI_FUNC_DEF("resolution", RMI_ACCESS_PUBLIC_READ, cfn_resolution, NULL, "() -> str"),
    RMI_FUNC_DEF("set_resolution", RMI_ACCESS_PUBLIC_RW, cfn_set_resolution, NULL, "(width:int, height:int) -> int"),
    RMI_FUNC_DEF("cursor", RMI_ACCESS_PUBLIC_RW, cfn_cursor, NULL, "(visible:int) -> int"),
    RMI_SYM_LAST,
};

RMI_SPACE_REGISTER(console, "kernel console and framebuffer", RMI_ACCESS_PUBLIC_READ, console_syms);
