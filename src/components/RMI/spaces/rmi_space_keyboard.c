// SPDX-License-Identifier: MIT
// Copyright (c) 2026 korbolajnennikolaj

#include "components/RMI/rmi_spaces.h"
#include "components/Memory/heap.h"
#include "drivers/Input/keyboard_driver.h"
#include "kernel/scheduler/spinlock.h"

#include <stdio.h>
#include <string.h>

#define RMI_KBD_QUEUE 64

static struct key_event kbd_queue[RMI_KBD_QUEUE];
static volatile uint32_t kbd_head;
static volatile uint32_t kbd_tail;
static volatile int kbd_in_listener;
static spinlock_t kbd_lock = SPINLOCK_INIT;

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

static struct keyboard_driver *kbd(void) {
    return return_keyboard_driver();
}

static void kbd_push(const struct key_event *ev) {
    uint64_t f = spin_lock_irqsave(&kbd_lock);
    uint32_t next = (kbd_head + 1) % RMI_KBD_QUEUE;
    if (next == kbd_tail) kbd_tail = (kbd_tail + 1) % RMI_KBD_QUEUE;
    kbd_queue[kbd_head] = *ev;
    kbd_head = next;
    spin_unlock_irqrestore(&kbd_lock, f);
}

static void kbd_listener(const struct key_event *ev) {
    kbd_push(ev);
    if (__atomic_exchange_n(&kbd_in_listener, 1, __ATOMIC_ACQ_REL)) return;
    rmi_space_t sp = rmi_import(RMI_NAMED, "keyboard");
    if (!sp) {
        __atomic_store_n(&kbd_in_listener, 0, __ATOMIC_RELEASE);
        return;
    }
    rmi_value_t v[5];
    memset(v, 0, sizeof(v));
    v[0].type = RMI_INT;
    v[0].u.i = ev->code;
    v[1].type = RMI_INT;
    v[1].u.i = (unsigned char)ev->ch;
    v[2].type = RMI_BOOL;
    v[2].u.i = ev->ctrl ? 1 : 0;
    v[3].type = RMI_BOOL;
    v[3].u.i = ev->shift ? 1 : 0;
    v[4].type = RMI_BOOL;
    v[4].u.i = ev->alt ? 1 : 0;
    rmi_publish_kernel(sp, "key", v, 5);
    __atomic_store_n(&kbd_in_listener, 0, __ATOMIC_RELEASE);
}

void rmi_space_keyboard_init(void) {
    keyboard_add_listener(kbd_listener);
}

static int kget_backend_count(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    (void)a;
    (void)n;
    struct keyboard_driver *k = kbd();
    return ret_int(ret, cap, k ? k->backend_count : 0);
}

static int kget_active_type(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    (void)a;
    (void)n;
    struct keyboard_driver *k = kbd();
    return ret_int(ret, cap, k && k->get_active_type ? k->get_active_type() : -1);
}

static int kget_has_key(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    (void)a;
    (void)n;
    struct keyboard_driver *k = kbd();
    return ret_int(ret, cap, k && k->has_key && k->has_key() ? 1 : 0);
}

static int kget_caps(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    (void)a;
    (void)n;
    struct keyboard_driver *k = kbd();
    struct ps2_keyboard_state *st = k && k->get_state ? k->get_state() : NULL;
    return ret_int(ret, cap, st && st->is_caps_lock ? 1 : 0);
}

static int kget_num(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    (void)a;
    (void)n;
    struct keyboard_driver *k = kbd();
    struct ps2_keyboard_state *st = k && k->get_state ? k->get_state() : NULL;
    return ret_int(ret, cap, st && st->is_num_lock ? 1 : 0);
}

static int kget_scroll(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    (void)a;
    (void)n;
    struct keyboard_driver *k = kbd();
    struct ps2_keyboard_state *st = k && k->get_state ? k->get_state() : NULL;
    return ret_int(ret, cap, st && st->is_scroll_lock ? 1 : 0);
}

static int kfn_get_key(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    (void)a;
    (void)n;
    struct keyboard_driver *k = kbd();
    if (!k || !k->get_key) return RMI_ERR_NOIMPL;
    return ret_int(ret, cap, k->get_key());
}

static int kfn_key_event(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    (void)a;
    (void)n;
    uint64_t f = spin_lock_irqsave(&kbd_lock);
    if (kbd_head == kbd_tail) {
        spin_unlock_irqrestore(&kbd_lock, f);
        return RMI_ERR_NOENT;
    }
    struct key_event ev = kbd_queue[kbd_tail];
    kbd_tail = (kbd_tail + 1) % RMI_KBD_QUEUE;
    spin_unlock_irqrestore(&kbd_lock, f);
    char line[160];
    snprintf(line, sizeof(line), "code=%d scancode=%u ch=%u ctrl=%d shift=%d alt=%d enter=%d backspace=%d", ev.code,
             ev.scancode, (unsigned char)ev.ch, ev.ctrl ? 1 : 0, ev.shift ? 1 : 0, ev.alt ? 1 : 0,
             ev.is_enter ? 1 : 0, ev.is_backspace ? 1 : 0);
    return ret_str(ret, cap, line);
}

static int kfn_pressed(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    struct keyboard_driver *k = kbd();
    if (!k || !k->is_key_pressed) return RMI_ERR_NOIMPL;
    return ret_int(ret, cap, k->is_key_pressed((uint8_t)arg_int(a, n, 0, 0)) ? 1 : 0);
}

static int kfn_pressed_mask(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    (void)a;
    (void)n;
    struct keyboard_driver *k = kbd();
    if (!k || !k->is_key_pressed) return RMI_ERR_NOIMPL;
    uint8_t mask[16];
    memset(mask, 0, sizeof(mask));
    for (int sc = 0; sc < 128; sc++) {
        if (k->is_key_pressed((uint8_t)sc)) mask[sc >> 3] |= (uint8_t)(1u << (sc & 7));
    }
    if (cap < 1) return RMI_ERR_TOOBIG;
    return rmi_value_set_bytes(&ret[0], mask, sizeof(mask)) == RMI_OK ? 1 : RMI_ERR_NOMEM;
}

static int kfn_hid_pressed_mask(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    (void)a;
    if (n != 0) return RMI_ERR_INVAL;
    if (cap < 1) return RMI_ERR_TOOBIG;
    struct keyboard_driver *k = kbd();
    if (!k || !k->snapshot_usages) return RMI_ERR_NOIMPL;
    uint8_t mask[32];
    k->snapshot_usages(mask);
    int rc = rmi_value_set_bytes(&ret[0], mask, sizeof(mask));
    return rc == RMI_OK ? 1 : rc;
}

static int kfn_char(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    struct keyboard_driver *k = kbd();
    if (!k || !k->scancode_to_char) return RMI_ERR_NOIMPL;
    return ret_int(ret, cap, (unsigned char)k->scancode_to_char((uint8_t)arg_int(a, n, 0, 0)));
}

static int kfn_set_leds(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    struct keyboard_driver *k = kbd();
    if (!k || !k->set_leds) return RMI_ERR_NOIMPL;
    k->set_leds(arg_int(a, n, 0, 0) != 0, arg_int(a, n, 1, 0) != 0, arg_int(a, n, 2, 0) != 0);
    return ret_int(ret, cap, 0);
}

static int kfn_state(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    (void)a;
    (void)n;
    struct keyboard_driver *k = kbd();
    struct ps2_keyboard_state *st = k && k->get_state ? k->get_state() : NULL;
    char line[160];
    if (!st) {
        snprintf(line, sizeof(line), "none");
    } else {
        snprintf(line, sizeof(line), "caps=%d num=%d scroll=%d ctrl=%d shift=%d alt=%d", st->is_caps_lock ? 1 : 0,
                 st->is_num_lock ? 1 : 0, st->is_scroll_lock ? 1 : 0,
                 (st->is_ctrl_pressed || st->is_rctrl_pressed) ? 1 : 0, st->is_shift_pressed ? 1 : 0,
                 (st->is_alt_pressed || st->is_ralt_pressed) ? 1 : 0);
    }
    return ret_str(ret, cap, line);
}

static const struct rmi_sym_def keyboard_syms[] = {
    RMI_VAR_GETTER("backend_count", RMI_INT, RMI_ACCESS_PUBLIC_READ, kget_backend_count, NULL),
    RMI_VAR_GETTER("active_type", RMI_INT, RMI_ACCESS_PUBLIC_READ, kget_active_type, NULL),
    RMI_VAR_GETTER("has_key", RMI_INT, RMI_ACCESS_PUBLIC_READ, kget_has_key, NULL),
    RMI_VAR_GETTER("caps_lock", RMI_INT, RMI_ACCESS_PUBLIC_READ, kget_caps, NULL),
    RMI_VAR_GETTER("num_lock", RMI_INT, RMI_ACCESS_PUBLIC_READ, kget_num, NULL),
    RMI_VAR_GETTER("scroll_lock", RMI_INT, RMI_ACCESS_PUBLIC_READ, kget_scroll, NULL),
    RMI_FUNC_DEF("get_key", RMI_ACCESS_PUBLIC_RW, kfn_get_key, NULL, "() -> int"),
    RMI_FUNC_DEF("key_event", RMI_ACCESS_PUBLIC_RW, kfn_key_event, NULL, "() -> str"),
    RMI_FUNC_DEF("pressed", RMI_ACCESS_PUBLIC_READ, kfn_pressed, NULL, "(scancode:int) -> int"),
    RMI_FUNC_DEF("pressed_mask", RMI_ACCESS_PUBLIC_READ, kfn_pressed_mask, NULL, "() -> bytes"),
    RMI_FUNC_DEF("hid_pressed_mask", RMI_ACCESS_PUBLIC_READ, kfn_hid_pressed_mask, NULL, "() -> bytes"),
    RMI_FUNC_DEF("char", RMI_ACCESS_PUBLIC_READ, kfn_char, NULL, "(scancode:int) -> int"),
    RMI_FUNC_DEF("set_leds", RMI_ACCESS_PUBLIC_RW, kfn_set_leds, NULL, "(caps:int, num:int, scroll:int) -> int"),
    RMI_FUNC_DEF("state", RMI_ACCESS_PUBLIC_READ, kfn_state, NULL, "() -> str"),
    RMI_EVENT_DEF("key", "(code:int, ch:int, ctrl:int, shift:int, alt:int)"),
    RMI_SYM_LAST,
};

RMI_SPACE_REGISTER(keyboard, "keyboard state, keys and LEDs", RMI_ACCESS_PUBLIC_READ, keyboard_syms);
