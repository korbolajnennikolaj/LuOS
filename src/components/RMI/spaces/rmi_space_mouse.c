// SPDX-License-Identifier: MIT
// Copyright (c) 2026 korbolajnennikolaj

#include "components/RMI/rmi_spaces.h"
#include "drivers/Input/mouse_driver.h"
#include "kernel/programs/service_mouse_updater.h"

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

static struct mouse_driver *mouse(void) {
    return return_mouse_driver();
}

static mouse_state_t *state(void) {
    struct mouse_driver *m = mouse();
    return m && m->get_state ? m->get_state() : NULL;
}

static int mget_x(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    (void)a;
    (void)n;
    mouse_state_t *s = state();
    return ret_int(ret, cap, s ? s->x : 0);
}

static int mget_y(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    (void)a;
    (void)n;
    mouse_state_t *s = state();
    return ret_int(ret, cap, s ? s->y : 0);
}

static int mget_wheel(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    (void)a;
    (void)n;
    mouse_state_t *s = state();
    return ret_int(ret, cap, s ? s->wheel : 0);
}

static int mget_left(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    (void)a;
    (void)n;
    mouse_state_t *s = state();
    return ret_int(ret, cap, s && s->btn_left ? 1 : 0);
}

static int mget_right(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    (void)a;
    (void)n;
    mouse_state_t *s = state();
    return ret_int(ret, cap, s && s->btn_right ? 1 : 0);
}

static int mget_middle(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    (void)a;
    (void)n;
    mouse_state_t *s = state();
    return ret_int(ret, cap, s && s->btn_middle ? 1 : 0);
}

static int mfn_state(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    (void)a;
    (void)n;
    mouse_state_t *s = state();
    char line[160];
    if (!s) {
        snprintf(line, sizeof(line), "none");
    } else {
        snprintf(line, sizeof(line), "x=%d y=%d wheel=%d left=%d right=%d middle=%d", s->x, s->y, s->wheel,
                 s->btn_left ? 1 : 0, s->btn_right ? 1 : 0, s->btn_middle ? 1 : 0);
    }
    return ret_str(ret, cap, line);
}

static int mfn_reset(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    (void)a;
    (void)n;
    struct mouse_driver *m = mouse();
    if (m && m->reset_deltas) m->reset_deltas();
    return ret_int(ret, cap, 0);
}

static int mfn_type(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    (void)a;
    (void)n;
    struct mouse_driver *m = mouse();
    int t = m && m->get_active_type ? m->get_active_type() : -1;
    return ret_str(ret, cap, t == USB_MOUSE ? "usb" : t == PS2_MOUSE ? "ps2" : t == VIRTUAL_MOUSE ? "virtual" : "none");
}

/* Accumulated relative motion since the previous take().  The kernel's
 * mouse updater service absorbs every PS/2 packet and clears the
 * backend's deltas; a ring-3 consumer therefore cannot poll mouse.x/y
 * (they are always ~0) but must drain the updater's own accumulator.
 * Returns 15 bytes: int32 dx, int32 dy, int32 wheel, then three bytes
 * for left/right/middle buttons. */
static int mfn_take(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    (void)a;
    (void)n;
    mouse_sample_t s;
    memset(&s, 0, sizeof(s));
    mouse_updater_take(&s);
    uint8_t b[15];
    memcpy(b, &s.dx, 4);
    memcpy(b + 4, &s.dy, 4);
    memcpy(b + 8, &s.wheel, 4);
    b[12] = s.btn_left ? 1 : 0;
    b[13] = s.btn_right ? 1 : 0;
    b[14] = s.btn_middle ? 1 : 0;
    if (cap < 1) return RMI_ERR_TOOBIG;
    return rmi_value_set_bytes(&ret[0], b, sizeof(b)) == RMI_OK ? 1 : RMI_ERR_NOMEM;
}

static const struct rmi_sym_def mouse_syms[] = {
    RMI_VAR_GETTER("x", RMI_INT, RMI_ACCESS_PUBLIC_READ, mget_x, NULL),
    RMI_VAR_GETTER("y", RMI_INT, RMI_ACCESS_PUBLIC_READ, mget_y, NULL),
    RMI_VAR_GETTER("wheel", RMI_INT, RMI_ACCESS_PUBLIC_READ, mget_wheel, NULL),
    RMI_VAR_GETTER("left", RMI_INT, RMI_ACCESS_PUBLIC_READ, mget_left, NULL),
    RMI_VAR_GETTER("right", RMI_INT, RMI_ACCESS_PUBLIC_READ, mget_right, NULL),
    RMI_VAR_GETTER("middle", RMI_INT, RMI_ACCESS_PUBLIC_READ, mget_middle, NULL),
    RMI_FUNC_DEF("state", RMI_ACCESS_PUBLIC_READ, mfn_state, NULL, "() -> str"),
    RMI_FUNC_DEF("reset", RMI_ACCESS_PUBLIC_RW, mfn_reset, NULL, "() -> int"),
    RMI_FUNC_DEF("take", RMI_ACCESS_PUBLIC_READ, mfn_take, NULL, "() -> bytes"),
    RMI_FUNC_DEF("type", RMI_ACCESS_PUBLIC_READ, mfn_type, NULL, "() -> str"),
    RMI_SYM_LAST,
};

RMI_SPACE_REGISTER(mouse, "mouse state and buttons", RMI_ACCESS_PUBLIC_READ, mouse_syms);
