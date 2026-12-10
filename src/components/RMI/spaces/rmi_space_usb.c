// SPDX-License-Identifier: MIT
// Copyright (c) 2026 korbolajnennikolaj

#include "components/RMI/rmi_spaces.h"
#include "components/Memory/heap.h"
#include "drivers/USB/usb_core.h"
#include "drivers/USB/usb_event.h"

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

static const char *speed_name(uint8_t speed) {
    switch (speed) {
        case 1: return "full";
        case 2: return "low";
        case 3: return "high";
        case 4: return "super";
        case 5: return "superplus";
        default: return "unknown";
    }
}

static void format_device(int index, struct usb_device *d, char *out, size_t cap) {
    snprintf(out, cap,
             "index=%d port=%u address=%u speed=%s vid=%04x pid=%04x class=%s name=\"%s\" vendor=\"%s\" interfaces=%u functions=%u",
             index, d->port, d->address, speed_name(d->speed_id), d->desc.idVendor, d->desc.idProduct,
             usb_class_name(d->device_class, d->device_subclass, d->device_protocol), d->product_str, d->vendor_str,
             d->interface_count, d->function_count);
}

static int uget_count(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    (void)a;
    (void)n;
    return ret_int(ret, cap, (int64_t)usb_get_device_count());
}

static int ufn_devices(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    (void)a;
    (void)n;
    char buf[8192];
    size_t o = 0;
    buf[0] = '\0';
    int count = usb_get_device_count();
    for (int i = 0; i < count && o + 512 < sizeof(buf); i++) {
        struct usb_device *d = usb_get_device(i);
        if (!d || !d->valid) continue;
        char line[512];
        format_device(i, d, line, sizeof(line));
        size_t len = strlen(line);
        if (o + len + 1 >= sizeof(buf)) break;
        memcpy(buf + o, line, len);
        o += len;
        buf[o++] = '\n';
    }
    buf[o] = '\0';
    return ret_str(ret, cap, buf);
}

static int ufn_device(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    int index = (int)arg_int(a, n, 0, -1);
    struct usb_device *d = index >= 0 ? usb_get_device(index) : NULL;
    if (!d || !d->valid) return RMI_ERR_NOENT;
    char line[512];
    format_device(index, d, line, sizeof(line));
    return ret_str(ret, cap, line);
}

static int ufn_rescan(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    (void)a;
    (void)n;
    struct usb_core_driver *usb = return_usb_core_driver();
    if (!usb || !usb->scan_all) return RMI_ERR_NOIMPL;
    usb->scan_all();
    return ret_int(ret, cap, 0);
}

static rmi_space_t self_space(void) {
    return rmi_import(RMI_NAMED, "usb");
}

static void publish_device(const char *event, struct usb_device *d, uint8_t port) {
    rmi_space_t sp = self_space();
    if (!sp) return;
    rmi_value_t v[4];
    memset(v, 0, sizeof(v));
    v[0].type = RMI_INT;
    v[0].u.i = d ? d->desc.idVendor : 0;
    v[1].type = RMI_INT;
    v[1].u.i = d ? d->desc.idProduct : 0;
    v[2].type = RMI_INT;
    v[2].u.i = port;
    v[3].type = RMI_STR;
    v[3].u.s = d && d->product_str[0] ? d->product_str : (d ? d->vendor_str : "");
    rmi_publish_kernel(sp, event, v, 4);
}

static void usb_event_handler(const usb_event_t *evt, void *ctx) {
    (void)ctx;
    if (evt->type == USB_EVENT_DEVICE_CONN) {
        publish_device("device_added", (struct usb_device *)evt->device, evt->port);
    } else if (evt->type == USB_EVENT_DEVICE_DISC) {
        publish_device("device_removed", (struct usb_device *)evt->device, evt->port);
    } else if (evt->type == USB_EVENT_PORT_CHANGE) {
        rmi_space_t sp = self_space();
        if (!sp) return;
        rmi_value_t v[2];
        memset(v, 0, sizeof(v));
        v[0].type = RMI_INT;
        v[0].u.i = evt->port;
        v[1].type = RMI_INT;
        v[1].u.i = evt->completion_code;
        rmi_publish_kernel(sp, "port_change", v, 2);
    }
}

void rmi_space_usb_init(void) {
    usb_event_register_handler(usb_event_handler, NULL);
}

static const struct rmi_sym_def usb_syms[] = {
    RMI_VAR_GETTER("device_count", RMI_INT, RMI_ACCESS_PUBLIC_READ, uget_count, NULL),
    RMI_FUNC_DEF("devices", RMI_ACCESS_PUBLIC_READ, ufn_devices, NULL, "() -> str"),
    RMI_FUNC_DEF("device", RMI_ACCESS_PUBLIC_READ, ufn_device, NULL, "(index:int) -> str"),
    RMI_FUNC_DEF("rescan", RMI_ACCESS_PUBLIC_RW, ufn_rescan, NULL, "() -> int"),
    RMI_EVENT_DEF("device_added", "(vid:int, pid:int, port:int, name:str)"),
    RMI_EVENT_DEF("device_removed", "(vid:int, pid:int, port:int, name:str)"),
    RMI_EVENT_DEF("port_change", "(port:int, status:int)"),
    RMI_SYM_LAST,
};

RMI_SPACE_REGISTER(usb, "USB devices, topology and hotplug", RMI_ACCESS_PUBLIC_READ, usb_syms);
