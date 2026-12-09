// SPDX-License-Identifier: MIT
// Copyright (c) 2026 korbolajnennikolaj

#include "components/RMI/rmi_spaces.h"
#include "components/pci.h"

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

static struct pci_device *dev_at(int64_t index) {
    if (index < 0 || index >= (int64_t)pci_get_device_count()) return NULL;
    return pci_get_device((int)index);
}

static int pget_count(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    (void)a;
    (void)n;
    return ret_int(ret, cap, (int64_t)pci_get_device_count());
}

static int pfn_devices(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    (void)a;
    (void)n;
    char buf[8192];
    size_t o = 0;
    buf[0] = '\0';
    int count = pci_get_device_count();
    for (int i = 0; i < count && o + 160 < sizeof(buf); i++) {
        struct pci_device *d = pci_get_device(i);
        if (!d) continue;
        int w = snprintf(buf + o, sizeof(buf) - o, "%d %04x:%02x:%02x.%x %04x:%04x class=%02x%02x%02x\n", i,
                         d->segment, d->bus, d->slot, d->func, d->vendor_id, d->device_id, d->class_code, d->subclass,
                         d->prog_if);
        if (w > 0) o += (size_t)w;
    }
    return ret_str(ret, cap, buf);
}

static int pfn_device(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    struct pci_device *d = dev_at(arg_int(a, n, 0, -1));
    if (!d) return RMI_ERR_NOENT;
    char line[512];
    snprintf(line, sizeof(line),
             "index=%lld bdf=%04x:%02x:%02x.%x vendor=%04x device=%04x class=%02x%02x%02x revision=%02x irq=%u",
             (long long)arg_int(a, n, 0, 0), d->segment, d->bus, d->slot, d->func, d->vendor_id, d->device_id,
             d->class_code, d->subclass, d->prog_if, d->revision, d->irq_line);
    return ret_str(ret, cap, line);
}

static int pfn_bars(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    struct pci_device *d = dev_at(arg_int(a, n, 0, -1));
    if (!d) return RMI_ERR_NOENT;
    char line[512];
    size_t o = 0;
    line[0] = '\0';
    for (int i = 0; i < 6 && o + 96 < sizeof(line); i++) {
        if (!d->bars[i].size) continue;
        int w = snprintf(line + o, sizeof(line) - o, "bar%d=0x%llx size=0x%llx%s\n", i,
                         (unsigned long long)d->bars[i].base, (unsigned long long)d->bars[i].size,
                         (d->bars[i].flags & PCI_BAR_IO) ? " io" : " mem");
        if (w > 0) o += (size_t)w;
    }
    return ret_str(ret, cap, line);
}

static int pfn_config_read(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    struct pci_device *d = dev_at(arg_int(a, n, 0, -1));
    if (!d) return RMI_ERR_NOENT;
    int64_t off = arg_int(a, n, 1, 0);
    if (off < 0 || off > 0xFF || (off & 3)) return RMI_ERR_INVAL;
    return ret_int(ret, cap, (int64_t)pci_dev_read32(d, (uint16_t)off));
}

static const struct rmi_sym_def pci_syms[] = {
    RMI_VAR_GETTER("count", RMI_INT, RMI_ACCESS_PUBLIC_READ, pget_count, NULL),
    RMI_FUNC_DEF("devices", RMI_ACCESS_PUBLIC_READ, pfn_devices, NULL, "() -> str"),
    RMI_FUNC_DEF("device", RMI_ACCESS_PUBLIC_READ, pfn_device, NULL, "(index:int) -> str"),
    RMI_FUNC_DEF("bars", RMI_ACCESS_PUBLIC_READ, pfn_bars, NULL, "(index:int) -> str"),
    RMI_FUNC_DEF("config_read", RMI_ACCESS_PUBLIC_READ, pfn_config_read, NULL, "(index:int, offset:int) -> int"),
    RMI_SYM_LAST,
};

RMI_SPACE_REGISTER(pci, "PCI devices and configuration space", RMI_ACCESS_PUBLIC_READ, pci_syms);
