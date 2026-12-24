// SPDX-License-Identifier: MIT
// Copyright (c) 2026 korbolajnennikolaj

#include "components/RMI/rmi_spaces.h"
#include "../../../../userspace/rmi/libc/include/rmi/vk_graph_wire.h"
#include "components/Memory/heap.h"
#include "components/firmware.h"
#include "drivers/GPU/gpu_core.h"
#include "drivers/GPU/mesa.h"
#include "drivers/GPU/mesa_gl_defs.h"
#include "drivers/GPU/mesa_sigs.h"
#include "kernel/proc/process.h"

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

static int gget_device_count(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    (void)a;
    (void)n;
    return ret_int(ret, cap, (int64_t)gpu_get_device_count());
}

static int gget_monitor_count(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    (void)a;
    (void)n;
    return ret_int(ret, cap, (int64_t)gpu_monitor_count());
}

static int gget_stack_started(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    (void)a;
    (void)n;
    return ret_int(ret, cap, gpu_stack_started() ? 1 : 0);
}

static int gget_desktop_width(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    (void)a;
    (void)n;
    return ret_int(ret, cap, (int64_t)gpu_monitor_desktop_width());
}

static int gget_desktop_height(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    (void)a;
    (void)n;
    return ret_int(ret, cap, (int64_t)gpu_monitor_desktop_height());
}

static int gfn_devices(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    (void)a;
    (void)n;
    char buf[8192];
    size_t o = 0;
    buf[0] = '\0';
    int count = gpu_get_device_count();
    for (int i = 0; i < count && o + 512 < sizeof(buf); i++) {
        struct gpu_device *d = gpu_get_device(i);
        if (!d) continue;
        char line[512];
        snprintf(line, sizeof(line),
                 "index=%d bdf=%s vendor=%04x device=%04x class=%06x driver=%s card=%s render=%s vram=%llu crtcs=%d connectors=%d flags=0x%x",
                 i, d->pci_name, d->vendor, d->device, d->class_code, d->driver, d->card, d->render,
                 (unsigned long long)d->vram_bytes, d->num_crtcs, d->num_connectors, d->flags);
        size_t len = strlen(line);
        if (o + len + 1 >= sizeof(buf)) break;
        memcpy(buf + o, line, len);
        o += len;
        buf[o++] = '\n';
    }
    buf[o] = '\0';
    return ret_str(ret, cap, buf);
}

static int gfn_device(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    struct gpu_device *d = gpu_get_device((int)arg_int(a, n, 0, -1));
    if (!d) return RMI_ERR_NOENT;
    char line[640];
    snprintf(line, sizeof(line),
             "index=%d bdf=%s vendor=%04x device=%04x class=%06x revision=%02x driver=%s card=%s render=%s vram=%llu crtcs=%d connectors=%d drm=%s",
             d->index, d->pci_name, d->vendor, d->device, d->class_code, d->revision, d->driver, d->card, d->render,
             (unsigned long long)d->vram_bytes, d->num_crtcs, d->num_connectors, d->drm_name);
    return ret_str(ret, cap, line);
}

static void format_monitor(int index, const gpu_monitor *m, char *out, size_t cap) {
    snprintf(out, cap,
             "index=%d name=%s connected=%d enabled=%d modes=%d current=%d x=%u y=%u brightness=%u light=%s",
             index, m->name, m->connected ? 1 : 0, m->enabled ? 1 : 0, m->mode_count, m->mode_current, m->x, m->y,
             m->brightness, gpu_monitor_light_name(index) ? gpu_monitor_light_name(index) : "none");
}

static int gfn_monitors(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    (void)a;
    (void)n;
    char buf[8192];
    size_t o = 0;
    buf[0] = '\0';
    int count = gpu_monitor_count();
    for (int i = 0; i < count && o + 512 < sizeof(buf); i++) {
        const gpu_monitor *m = gpu_monitor_get(i);
        if (!m) continue;
        char line[512];
        format_monitor(i, m, line, sizeof(line));
        size_t len = strlen(line);
        if (o + len + 1 >= sizeof(buf)) break;
        memcpy(buf + o, line, len);
        o += len;
        buf[o++] = '\n';
    }
    buf[o] = '\0';
    return ret_str(ret, cap, buf);
}

static int gfn_monitor(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    int index = (int)arg_int(a, n, 0, -1);
    const gpu_monitor *m = gpu_monitor_get(index);
    if (!m) return RMI_ERR_NOENT;
    char line[512];
    format_monitor(index, m, line, sizeof(line));
    return ret_str(ret, cap, line);
}

static int gfn_modes(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    int index = (int)arg_int(a, n, 0, -1);
    const gpu_monitor *m = gpu_monitor_get(index);
    if (!m) return RMI_ERR_NOENT;
    char buf[8192];
    size_t o = 0;
    buf[0] = '\0';
    for (int i = 0; i < m->mode_count && o + 160 < sizeof(buf); i++) {
        const gpu_drm_modeinfo_uapi *mode = &m->modes[i];
        int w = snprintf(buf + o, sizeof(buf) - o, "%d %ux%u@%u %s\n", i, mode->hdisplay, mode->vdisplay,
                         mode->vrefresh, mode->name);
        if (w > 0) o += (size_t)w;
    }
    return ret_str(ret, cap, buf);
}

static int gfn_set_mode(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    int index = (int)arg_int(a, n, 0, -1);
    int mode = (int)arg_int(a, n, 1, -1);
    if (index < 0 || mode < 0) return RMI_ERR_INVAL;
    return gpu_monitor_set_mode(index, mode) ? RMI_ERR_IO : ret_int(ret, cap, 0);
}

static int gfn_set_mode_wh(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    int index = (int)arg_int(a, n, 0, -1);
    uint32_t w = (uint32_t)arg_int(a, n, 1, 0);
    uint32_t h = (uint32_t)arg_int(a, n, 2, 0);
    uint32_t hz = (uint32_t)arg_int(a, n, 3, 60);
    if (index < 0 || w < 320 || h < 200) return RMI_ERR_INVAL;
    return gpu_monitor_set_mode_wh(index, w, h, hz) ? RMI_ERR_IO : ret_int(ret, cap, 0);
}

static int gfn_enable(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    int index = (int)arg_int(a, n, 0, -1);
    int mode = (int)arg_int(a, n, 1, 0);
    if (index < 0) return RMI_ERR_INVAL;
    return gpu_monitor_enable(index, mode) ? RMI_ERR_IO : ret_int(ret, cap, 0);
}

static int gfn_disable(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    int index = (int)arg_int(a, n, 0, -1);
    if (index < 0) return RMI_ERR_INVAL;
    return gpu_monitor_disable(index) ? RMI_ERR_IO : ret_int(ret, cap, 0);
}

static int gfn_brightness(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    int index = (int)arg_int(a, n, 0, -1);
    uint32_t percent = (uint32_t)arg_int(a, n, 1, 100);
    if (index < 0 || percent > 100) return RMI_ERR_INVAL;
    int r = gpu_monitor_set_brightness(index, percent);
    if (r == GPU_ERR_UNSUPPORTED) return RMI_ERR_NOIMPL;
    return r ? RMI_ERR_IO : ret_int(ret, cap, 0);
}

static int gfn_move(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    int index = (int)arg_int(a, n, 0, -1);
    uint32_t x = (uint32_t)arg_int(a, n, 1, 0);
    uint32_t y = (uint32_t)arg_int(a, n, 2, 0);
    if (index < 0) return RMI_ERR_INVAL;
    return gpu_monitor_move(index, x, y) ? RMI_ERR_IO : ret_int(ret, cap, 0);
}

static int gfn_layout_auto(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    (void)a;
    (void)n;
    return gpu_monitor_layout_auto() ? RMI_ERR_IO : ret_int(ret, cap, 0);
}

static int gfn_clone(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    int dst = (int)arg_int(a, n, 0, -1);
    int src = (int)arg_int(a, n, 1, -1);
    if (dst < 0 || src < 0) return RMI_ERR_INVAL;
    return gpu_monitor_clone(dst, src) ? RMI_ERR_IO : ret_int(ret, cap, 0);
}

/* These calls are kernel-only: the current RMI principal model has no trusted
 * administrator identity for a ring-3 process. Do not authorize by PID/name. */
static int gpu_init_rmi_error(int r, int fw) {
    if (r == GPU_ERR_BUSY) return RMI_ERR_BUSY;
    if (r == GPU_ERR_TIMEOUT) return RMI_ERR_TIMEOUT;
    if (r == GPU_ERR_FIRMWARE) {
        switch (fw) {
        case FIRMWARE_ERR_PARAM: case FIRMWARE_ERR_SOURCE: return RMI_ERR_INVAL;
        case FIRMWARE_ERR_NOENT: return RMI_ERR_NOENT;
        case FIRMWARE_ERR_NOMEM: return RMI_ERR_NOMEM;
        default: return RMI_ERR_IO;
        }
    }
    return RMI_ERR_IO;
}

static int gfn_start_stack(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx; (void)a;
    if (n != 0) return RMI_ERR_INVAL;
    if (cap < 1) return RMI_ERR_TOOBIG;
    int r = gpu_start_stack();
    return r < 0 ? gpu_init_rmi_error(r, 0) : ret_int(ret, cap, r);
}

static int gfn_init(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    if (n != 1 || !a || a[0].type != RMI_STR || !a[0].u.s ||
        a[0].u.s[0] != '/' || strnlen(a[0].u.s, FIRMWARE_PATH_MAX) == FIRMWARE_PATH_MAX)
        return RMI_ERR_INVAL;
    if (cap < 2) return RMI_ERR_TOOBIG;
    int fw = 0;
    int r = gpu_init_with_firmware(a[0].u.s, &fw);
    if (r < 0) return gpu_init_rmi_error(r, fw);
    ret_int(ret, cap, r);
    ret_int(ret + 1, cap - 1, gpu_stack_started() ? 1 : 0);
    return 2;
}

static int gfn_stack_status(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    (void)a;
    (void)n;
    char line[128];
    snprintf(line, sizeof(line), "started=%d devices=%d monitors=%d", gpu_stack_started() ? 1 : 0,
             gpu_get_device_count(), gpu_monitor_count());
    return ret_str(ret, cap, line);
}

static int gfn_drivers(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    (void)a;
    (void)n;
    char *buf = kmalloc(8192);
    if (!buf) return RMI_ERR_NOMEM;
    memset(buf, 0, 8192);
    gpu_driver_list(buf, 64, 128);
    int r = ret_str(ret, cap, buf);
    kfree(buf);
    return r;
}

#define RMI_GPU_ARG_INT 0
#define RMI_GPU_ARG_FLOAT 1
#define RMI_GPU_ARG_DOUBLE 2
#define RMI_GPU_ARG_BYTES 3
#define RMI_GPU_ARG_OUT 4
#define RMI_GPU_ARG_NULL 5

struct rmi_gpu_client {
    int used;
    int id;
    int pid;
    int api;
    int batch_open;
};

static struct rmi_gpu_client rmi_gpu_clients[GPU_MAX_CLIENTS];
static spinlock_t rmi_gpu_lock = SPINLOCK_INIT;

static int current_pid(void) {
    struct process *p = rmi_caller();
    return p ? p->pid : 0;
}

static int client_find(int id, int pid) {
    uint64_t f = spin_lock_irqsave(&rmi_gpu_lock);
    int found = -1;
    for (int i = 0; i < GPU_MAX_CLIENTS; i++) {
        if (rmi_gpu_clients[i].used && rmi_gpu_clients[i].id == id && rmi_gpu_clients[i].pid == pid) {
            found = i;
            break;
        }
    }
    spin_unlock_irqrestore(&rmi_gpu_lock, f);
    return found;
}

static void client_reap(void) {
    uint64_t f = spin_lock_irqsave(&rmi_gpu_lock);
    for (int i = 0; i < GPU_MAX_CLIENTS; i++) {
        struct rmi_gpu_client *c = &rmi_gpu_clients[i];
        if (!c->used || c->pid == 0 || c->batch_open) continue;
        if (!proc_find_pid(c->pid)) {
            int id = c->id;
            memset(c, 0, sizeof(*c));
            spin_unlock_irqrestore(&rmi_gpu_lock, f);
            gpu_client_close(id);
            f = spin_lock_irqsave(&rmi_gpu_lock);
        }
    }
    spin_unlock_irqrestore(&rmi_gpu_lock, f);
}

static int client_open(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    int dev = (int)arg_int(a, n, 0, 0);
    int api = (int)arg_int(a, n, 1, GPU_API_OPENGL);
    if (api != GPU_API_OPENGL && api != GPU_API_OPENGL_ES && api != GPU_API_VULKAN) return RMI_ERR_INVAL;
    client_reap();
    int id = gpu_client_open(dev, (uint8_t)api);
    if (id < 0) return RMI_ERR_IO;
    int pid = current_pid();
    uint64_t f = spin_lock_irqsave(&rmi_gpu_lock);
    int slot = -1;
    int mine = 0;
    for (int i = 0; i < GPU_MAX_CLIENTS; i++) {
        if (!rmi_gpu_clients[i].used) {
            if (slot < 0) slot = i;
            continue;
        }
        if (rmi_gpu_clients[i].pid == pid) mine++;
    }
    if (mine >= 2) {
        spin_unlock_irqrestore(&rmi_gpu_lock, f);
        gpu_client_close(id);
        return RMI_ERR_BUSY;
    }
    if (slot < 0) {
        spin_unlock_irqrestore(&rmi_gpu_lock, f);
        gpu_client_close(id);
        return RMI_ERR_NOSPACE;
    }
    rmi_gpu_clients[slot].used = 1;
    rmi_gpu_clients[slot].id = id;
    rmi_gpu_clients[slot].pid = pid;
    rmi_gpu_clients[slot].api = api;
    rmi_gpu_clients[slot].batch_open = 0;
    spin_unlock_irqrestore(&rmi_gpu_lock, f);
    return ret_int(ret, cap, id);
}

static int client_close(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    int id = (int)arg_int(a, n, 0, -1);
    int slot = client_find(id, current_pid());
    if (slot < 0) return RMI_ERR_NOENT;
    uint64_t f = spin_lock_irqsave(&rmi_gpu_lock);
    struct rmi_gpu_client *c = &rmi_gpu_clients[slot];
    int gid = c->id;
    memset(c, 0, sizeof(*c));
    spin_unlock_irqrestore(&rmi_gpu_lock, f);
    gpu_client_close(gid);
    return ret_int(ret, cap, 0);
}

struct rmi_argbuf {
    const uint8_t *p;
    uint32_t len;
    uint32_t pos;
};

static int ab_read(struct rmi_argbuf *b, void *dst, uint32_t n) {
    if (b->pos + n > b->len) return RMI_ERR_INVAL;
    memcpy(dst, b->p + b->pos, n);
    b->pos += n;
    return RMI_OK;
}

static int arg_next(struct rmi_argbuf *b, uint8_t *type, uint64_t *scalar, const uint8_t **data, uint32_t *len) {
    *type = 255;
    *scalar = 0;
    *data = NULL;
    *len = 0;
    if (b->pos >= b->len) return RMI_OK;
    if (ab_read(b, type, 1)) return RMI_ERR_INVAL;
    if (*type == RMI_GPU_ARG_INT || *type == RMI_GPU_ARG_DOUBLE) {
        return ab_read(b, scalar, 8);
    }
    if (*type == RMI_GPU_ARG_FLOAT) {
        uint32_t u;
        if (ab_read(b, &u, 4)) return RMI_ERR_INVAL;
        memcpy(scalar, &u, 4);
        return RMI_OK;
    }
    if (*type == RMI_GPU_ARG_BYTES) {
        if (ab_read(b, len, 4)) return RMI_ERR_INVAL;
        if ((uint64_t)b->pos + *len > b->len) return RMI_ERR_INVAL;
        *data = b->p + b->pos;
        b->pos += *len;
        return RMI_OK;
    }
    if (*type == RMI_GPU_ARG_OUT) {
        return ab_read(b, len, 4);
    }
    if (*type == RMI_GPU_ARG_NULL) return RMI_OK;
    return RMI_ERR_INVAL;
}

static const struct mesa_gl_sig *gl_find(const char *name) {
    if (!name) return NULL;
    for (int i = 0; i < GPU_CMD_GL_COUNT; i++) {
        if (mesa_gl_sigs[i].name && strcmp(mesa_gl_sigs[i].name, name) == 0) return &mesa_gl_sigs[i];
    }
    return NULL;
}

static const struct mesa_vk_sig *vk_find(const char *name, uint8_t *op_out) {
    if (!name) return NULL;
    for (int i = 0; i < GPU_CMD_VK_COUNT; i++) {
        const char *n = gpu_cmd_name(GPU_API_VULKAN, (uint16_t)(GPU_CMD_VK_FIRST + i));
        if (n && strcmp(n, name) == 0) {
            if (op_out) *op_out = (uint8_t)i;
            return &mesa_vk_sigs[i];
        }
    }
    return NULL;
}

static int gl_build(const struct mesa_gl_sig *sig, const uint8_t *args, uint32_t alen, uint64_t *cargs,
                    uint8_t *payload, uint32_t *plen, uint16_t *rcap) {
    uint32_t extra = sig->argc > 6 ? (uint32_t)sig->argc - 6 : 0;
    uint32_t data_off = 8 * extra;
    uint32_t used = 0;
    uint32_t out_len = 0;
    struct rmi_argbuf b = { args, alen, 0 };
    for (int i = 0; i < sig->argc; i++) {
        uint8_t type;
        uint64_t scalar = 0;
        const uint8_t *data = NULL;
        uint32_t len = 0;
        int rr = arg_next(&b, &type, &scalar, &data, &len);
        if (rr) return rr;
        bool is_out_arg = (i == sig->out_arg || i == sig->out2_arg);
        if (sig->types[i] == M_T_P) {
            if (type == RMI_GPU_ARG_BYTES) {
                if ((uint64_t)data_off + used + len > GPU_BATCH_PAYLOAD) return RMI_ERR_TOOBIG;
                if (len) memcpy(payload + data_off + used, data, len);
                cargs[i] = used;
                used += len;
            } else if (type == RMI_GPU_ARG_OUT || (type == 255 && is_out_arg)) {
                cargs[i] = 0;
                uint32_t want = len ? len : 4;
                if (want > out_len) out_len = want;
            } else {
                cargs[i] = 0xFFFE;
            }
        } else if (type == RMI_GPU_ARG_INT || type == RMI_GPU_ARG_DOUBLE) {
            cargs[i] = scalar;
        } else if (type == RMI_GPU_ARG_FLOAT) {
            uint32_t u = (uint32_t)scalar;
            uint32_t bits;
            memcpy(&bits, &u, 4);
            cargs[i] = bits;
        } else if (type == RMI_GPU_ARG_BYTES && len >= 8) {
            memcpy(&cargs[i], data, 8);
        } else if (type == RMI_GPU_ARG_OUT) {
            cargs[i] = 0xFFFF;
            uint32_t want = len ? len : 4;
            if (want > out_len) out_len = want;
        } else {
            cargs[i] = 0;
        }
        if (i >= 6) memcpy(payload + 8 * (uint32_t)(i - 6), &cargs[i], 8);
    }
    if (sig->out_kind == M_OUT_EXACT && sig->out_len_arg != MESA_SIG_NONE && sig->out_len_arg < sig->argc) {
        uint64_t cnt = cargs[sig->out_len_arg];
        uint32_t need = (uint32_t)(cnt * sig->out_mul);
        if (need > out_len) out_len = need;
    }
    if (sig->out_kind == M_OUT_ATTACHED_SHADERS) {
        if(cargs[1]>1019)return RMI_ERR_TOOBIG;
        out_len=4+4*(uint32_t)cargs[1];
    }
    if (sig->out_kind == M_OUT_ACTIVE_DECL) {
        if (cargs[2] > 4064) return RMI_ERR_TOOBIG;
        out_len = 12 + (uint32_t)cargs[2];
    }
    if (sig->out_kind == M_OUT_CSTR && out_len < 256) out_len = 256;
    if (sig->out_kind != M_OUT_NONE && out_len == 0) out_len = 4;
    uint32_t rc = out_len + 4 + (sig->has_ret ? 8 : 0);
    if (rc > 4096) return RMI_ERR_TOOBIG;
    *rcap = (uint16_t)rc;
    *plen = data_off + used;
    return RMI_OK;
}

/* Flat typed structs never carry process-local pointers or callbacks.
 * Complex input graphs still use the explicitly packed raw protocol. */
static bool vk_typed_flat(const uint8_t *data, uint32_t len, uint16_t id, unsigned depth) {
    if (!id || id >= VK_S_COUNT || depth > 8) return false;
    const struct mesa_vk_struct *st = &mesa_vk_structs[id];
    if (!st->size || len < st->size) return false;
    for (uint16_t j = 0; j < st->nfld; ++j) {
        const struct mesa_vk_fld *f = &st->flds[j];
        if (f->kind == M_VF_PTR) {
            uint64_t ptr = 0;
            if ((uint32_t)f->off + 8 > st->size) return false;
            memcpy(&ptr, data + f->off, 8);
            if (ptr) return false;
        } else if (f->kind == M_VF_INLINE) {
            if (f->off >= st->size || !vk_typed_flat(data + f->off, st->size - f->off, f->strct, depth + 1)) return false;
        }
    }
    return true;
}

static bool vk_typed_available(uint16_t op) {
    return op != GPU_CMD_VK_MAP_MEMORY && op != GPU_CMD_VK_GET_INSTANCE_PROC_ADDR &&
           op != GPU_CMD_VK_GET_DEVICE_PROC_ADDR && op != GPU_CMD_VK_CREATE_DEBUG_UTILS_MESSENGER_EXT;
}

static int vk_build(const struct mesa_vk_sig *sig, const uint8_t *args, uint32_t alen, uint64_t *cargs,
                    uint8_t *payload, uint32_t *plen, uint16_t *rcap) {
    memset(payload, 0, 8);
    uint32_t used = 0, out_len = 0, nout = 0;
    struct rmi_argbuf b = { args, alen, 0 };
    if (!sig->argc || sig->argc > 12) return RMI_ERR_INVAL;
    for (int i = 0; i < sig->argc; i++) {
        uint8_t type;
        uint64_t scalar = 0;
        const uint8_t *data = NULL;
        uint32_t len = 0;
        int rr = arg_next(&b, &type, &scalar, &data, &len);
        if (rr) return rr;
        const struct mesa_vk_arg *a = &sig->a[i];
        uint8_t kind = a->kind & 0xF;
        bool is_out = kind == M_VA_POUT_STRUCT || kind == M_VA_POUT_HANDLE || kind == M_VA_PSCALAR_OUT;
        bool is_ptr = kind == M_VA_PSTRUCT || kind == M_VA_PSTRUCT_ARR || kind == M_VA_PSCALAR_IN ||
                      kind == M_VA_PSTR || kind == M_VA_POPEN;
        if (is_out) {
            if (type == RMI_GPU_ARG_NULL) {
                if (kind == M_VA_PSCALAR_OUT || i == 0 || (sig->a[i - 1].kind & 0xF) != M_VA_PSCALAR_OUT)
                    return RMI_ERR_INVAL;
                cargs[i] = 0xFFFE;
                continue;
            }
            if (type != RMI_GPU_ARG_OUT && type != RMI_GPU_ARG_BYTES && type != 255) return RMI_ERR_INVAL;
            uint32_t elem = kind == M_VA_POUT_STRUCT && a->strct ? mesa_vk_structs[a->strct].size :
                            kind == M_VA_PSCALAR_OUT ? (a->fixed_len ? a->fixed_len : 4) : 8;
            uint64_t count = 1;
            if (kind != M_VA_PSCALAR_OUT && a->count_arg != MESA_SIG_NONE) {
                if (a->count_arg >= i) return RMI_ERR_INVAL;
                count = cargs[a->count_arg];
            } else if (kind != M_VA_PSCALAR_OUT && i > 0 && (sig->a[i - 1].kind & 0xF) == M_VA_PSCALAR_OUT) {
                uint64_t prev = cargs[i - 1];
                if (!(prev & MESA_VK_TYPED_OUT)) return RMI_ERR_INVAL;
                uint32_t n = 0;
                memcpy(&n, payload + 8 + (uint32_t)prev, 4);
                count = n;
            } else if (kind == M_VA_POUT_HANDLE && i == 2 &&
                       (sig == &mesa_vk_sigs[GPU_CMD_VK_ALLOCATE_COMMAND_BUFFERS - GPU_CMD_VK_FIRST] ||
                        sig == &mesa_vk_sigs[GPU_CMD_VK_ALLOCATE_DESCRIPTOR_SETS - GPU_CMD_VK_FIRST])) {
                uint32_t off = (uint32_t)cargs[1], n = 0;
                if (off > used || used - off < 32) return RMI_ERR_INVAL;
                memcpy(&n, payload + 8 + off + (sig == &mesa_vk_sigs[GPU_CMD_VK_ALLOCATE_COMMAND_BUFFERS - GPU_CMD_VK_FIRST] ? 28 : 24), 4);
                count = n;
            }
            if (!elem || count > GPU_BATCH_RESULT / elem) return RMI_ERR_TOOBIG;
            uint32_t want = elem * (uint32_t)(count ? count : 1);
            if (type == RMI_GPU_ARG_OUT && len && len < want) return RMI_ERR_INVAL;
            if (type == RMI_GPU_ARG_BYTES && len != want) return RMI_ERR_INVAL;
            if (type == RMI_GPU_ARG_BYTES && kind == M_VA_POUT_STRUCT && a->strct) {
                for (uint32_t at = 0; at < len; at += elem)
                    if (!vk_typed_flat(data + at, elem, a->strct, 0)) return RMI_ERR_NOIMPL;
            }
            if (nout++ == 2 || want > GPU_BATCH_RESULT - out_len ||
                8u + (uint64_t)used + want > GPU_BATCH_PAYLOAD) return RMI_ERR_TOOBIG;
            cargs[i] = MESA_VK_TYPED_OUT | ((uint64_t)want << 32) | used;
            memset(payload + 8 + used, 0, want);
            if (type == RMI_GPU_ARG_BYTES) memcpy(payload + 8 + used, data, want);
            used += want;
            out_len += want;
        } else if (is_ptr) {
            if (type == RMI_GPU_ARG_BYTES) {
                uint64_t need = 0;
                if (kind == M_VA_PSCALAR_IN && a->fixed_len) {
                    if (a->count_arg == MESA_SIG_NONE) need = a->fixed_len;
                    else {
                        if (a->count_arg >= i || cargs[a->count_arg] > GPU_BATCH_PAYLOAD / a->fixed_len) return RMI_ERR_INVAL;
                        need = cargs[a->count_arg] * a->fixed_len;
                    }
                } else if ((kind == M_VA_PSTRUCT || kind == M_VA_PSTRUCT_ARR) && a->strct) {
                    need = mesa_vk_structs[a->strct].size;
                    if (kind == M_VA_PSTRUCT_ARR && a->count_arg != MESA_SIG_NONE) {
                        if (a->count_arg >= i || !need || cargs[a->count_arg] > GPU_BATCH_PAYLOAD / need) return RMI_ERR_INVAL;
                        need *= cargs[a->count_arg];
                    }
                }
                if (len < need || !len) return RMI_ERR_INVAL;
                if ((kind == M_VA_PSTRUCT || kind == M_VA_PSTRUCT_ARR) && a->strct) {
                    if (a->strct == VK_S_VKALLOCATIONCALLBACKS) return RMI_ERR_NOIMPL;
                    uint32_t step = mesa_vk_structs[a->strct].size;
                    if (!step || need % step) return RMI_ERR_NOIMPL;
                    for (uint32_t at = 0; at < need; at += step)
                        if (!vk_typed_flat(data + at, step, a->strct, 0)) return RMI_ERR_NOIMPL;
                }
                if (8u + (uint64_t)used + len > GPU_BATCH_PAYLOAD) return RMI_ERR_TOOBIG;
                memcpy(payload + 8 + used, data, len);
                cargs[i] = used;
                used += len;
            } else if (type == RMI_GPU_ARG_NULL || type == 255) {
                if (kind == M_VA_PSCALAR_IN && a->fixed_len &&
                    (a->count_arg == MESA_SIG_NONE || (a->count_arg < i && cargs[a->count_arg]))) return RMI_ERR_INVAL;
                cargs[i] = 0xFFFE;
            } else if (type == RMI_GPU_ARG_OUT) return RMI_ERR_NOIMPL;
            else return RMI_ERR_INVAL;
        } else if (type == RMI_GPU_ARG_INT || type == RMI_GPU_ARG_DOUBLE || type == RMI_GPU_ARG_FLOAT) {
            cargs[i] = scalar;
        } else if (type == RMI_GPU_ARG_BYTES && len == 8) {
            memcpy(&cargs[i], data, 8);
        } else if (type == RMI_GPU_ARG_NULL || type == 255) {
            cargs[i] = 0;
        } else return RMI_ERR_INVAL;
    }
    if (b.pos != b.len) return RMI_ERR_INVAL;
    uint32_t rc = out_len + GPU_RESULT_HDR + (sig->has_ret ? 8 : 0);
    if (rc > GPU_BATCH_RESULT) return RMI_ERR_TOOBIG;
    *rcap = (uint16_t)rc;
    *plen = 8 + used;
    return RMI_OK;
}

static int result_bytes(rmi_value_t *ret, int cap, int client, int index) {
    if (!ret || cap < 1) return RMI_ERR_TOOBIG;
    if (index < 0 || index >= GPU_BATCH_MAX_CMDS) return RMI_ERR_INVAL;
    uint16_t len = 0;
    uint8_t *out = kmalloc(GPU_BATCH_RESULT);
    if (!out) return RMI_ERR_NOMEM;
    int r = gpu_result(client, (uint16_t)index, out, GPU_BATCH_RESULT, &len);
    int reply;
    if (r == GPU_OK && len <= GPU_BATCH_RESULT) {
        reply = rmi_value_set_bytes(ret, out, len);
        if (reply == RMI_OK) reply = 1; /* legitimate empty result included */
    } else if (r == GPU_ERR_STATE) reply = RMI_ERR_AGAIN;
    else if (r == GPU_ERR_PARAM) reply = RMI_ERR_INVAL;
    else if (r == GPU_ERR_TIMEOUT) reply = RMI_ERR_TIMEOUT;
    else if (r == GPU_ERR_UNSUPPORTED) reply = RMI_ERR_NOIMPL;
    else if (r == GPU_ERR_OVERFLOW) reply = RMI_ERR_TOOBIG;
    else reply = (r == GPU_OK ? RMI_ERR_PROTO : RMI_ERR_IO);
    kfree(out);
    return reply;
}

static int call_gl_common(const rmi_value_t *a, int n, rmi_value_t *ret, int cap, int immediate) {
    int id = (int)arg_int(a, n, 0, -1);
    const char *name = NULL;
    const uint8_t *args = NULL;
    uint32_t alen = 0;
    if (n > 1 && a[1].type == RMI_STR) name = a[1].u.s;
    if (n > 2 && a[2].type == RMI_BYTES) {
        args = a[2].u.b.data;
        alen = a[2].u.b.len;
    }
    if (!name) return RMI_ERR_INVAL;
    const struct mesa_gl_sig *sig = gl_find(name);
    if (!sig) return RMI_ERR_NOENT;
    int slot = client_find(id, current_pid());
    if (slot < 0) return RMI_ERR_NOENT;
    if (rmi_gpu_clients[slot].api == GPU_API_VULKAN) return RMI_ERR_INVAL;
    uint64_t cargs[16];
    memset(cargs, 0, sizeof(cargs));
    uint8_t *payload = kmalloc(GPU_BATCH_PAYLOAD);
    if (!payload) return RMI_ERR_NOMEM;
    uint32_t plen = 0;
    uint16_t rcap = 0;
    int r = gl_build(sig, args, alen, cargs, payload, &plen, &rcap);
    if (r) {
        kfree(payload);
        return r;
    }
    uint16_t op = (uint16_t)(GPU_CMD_GL_FIRST + (sig - mesa_gl_sigs));
    if (immediate && rmi_gpu_clients[slot].batch_open) {
        kfree(payload);
        return RMI_ERR_BUSY;
    }
    if (!rmi_gpu_clients[slot].batch_open) {
        r = gpu_cmd_begin(id);
        if (r) {
            kfree(payload);
            return RMI_ERR_IO;
        }
        rmi_gpu_clients[slot].batch_open = 1;
    }
    r = gpu_cmd_gl(id, op, (uint8_t)sig->argc, cargs, plen ? payload : NULL, (uint16_t)plen, rcap);
    kfree(payload);
    if (r) {
        /* Explicit batching keeps the preceding commands available to flush. */
        if (immediate) {
            gpu_cmd_abort(id);
            rmi_gpu_clients[slot].batch_open = 0;
        }
        return r == GPU_ERR_OVERFLOW ? RMI_ERR_TOOBIG : RMI_ERR_IO;
    }
    if (!immediate) return ret_int(ret, cap, 0);
    r = gpu_flush(id, 15000);
    rmi_gpu_clients[slot].batch_open = 0;
    if (r) return RMI_ERR_IO;
    return result_bytes(ret, cap, id, 0);
}

enum { VK_CALL_TYPED=0,VK_CALL_LEGACY_RAW=1,VK_CALL_TRUSTED_GRAPH=2 };
static int call_vk_common(const rmi_value_t *a, int n, rmi_value_t *ret, int cap, int immediate, int raw) {
    int id = (int)arg_int(a, n, 0, -1);
    const char *name = NULL;
    const uint8_t *args = NULL;
    const uint8_t *payload = NULL;
    uint32_t alen = 0, payload_len = 0;
    int result_cap_arg = -1;
    if (n > 1 && a[1].type == RMI_STR) name = a[1].u.s;
    if (n > 2 && a[2].type == RMI_BYTES) {
        args = a[2].u.b.data;
        alen = a[2].u.b.len;
    }
    if (raw) {
        if (n > 3 && a[3].type == RMI_BYTES) {
            payload = a[3].u.b.data;
            payload_len = a[3].u.b.len;
        }
        result_cap_arg = (int)arg_int(a, n, 4, 8);
    }
    if (!name) return RMI_ERR_INVAL;
    /* VG_MAGIC is the new native-handle graph protocol, not the legacy
     * relocation map. Only the private graph RMI symbol may enter this
     * mode. Do not infer principal from the current kernel worker: async
     * dispatch may execute on behalf of a non-kernel caller. */
    bool graph_payload=raw && payload && payload_len>=4 && vg_get(payload,4)==VG_MAGIC;
    if (graph_payload && raw!=VK_CALL_TRUSTED_GRAPH) return RMI_ERR_ACCESS;
    if (raw==VK_CALL_TRUSTED_GRAPH && !graph_payload) return RMI_ERR_INVAL;
    uint8_t vki = 0;
    const struct mesa_vk_sig *sig = vk_find(name, &vki);
    if (!sig) return RMI_ERR_NOENT;
    uint16_t op = (uint16_t)(GPU_CMD_VK_FIRST + vki);
    if (!sig->argc || (!raw && !vk_typed_available(op))) return RMI_ERR_NOIMPL;
    int slot = client_find(id, current_pid());
    if (slot < 0) return RMI_ERR_NOENT;
    if (rmi_gpu_clients[slot].api != GPU_API_VULKAN) return RMI_ERR_INVAL;
    uint64_t cargs[12];
    memset(cargs, 0, sizeof(cargs));
    uint8_t *buf = kmalloc(GPU_BATCH_PAYLOAD);
    if (!buf) return RMI_ERR_NOMEM;
    uint32_t plen = 0;
    uint16_t rcap = 0;
    int r;
    if (raw) {
        for (uint32_t i = 0; i < 12 && i * 8 + 8 <= alen; i++) memcpy(&cargs[i], args + i * 8, 8);
        if (payload_len > GPU_BATCH_PAYLOAD) {
            kfree(buf);
            return RMI_ERR_TOOBIG;
        }
        if (payload_len) memcpy(buf, payload, payload_len);
        plen = payload_len;
        rcap = (uint16_t)(result_cap_arg > 0 && result_cap_arg < 4096 ? result_cap_arg : 8);
    } else {
        r = vk_build(sig, args, alen, cargs, buf, &plen, &rcap);
        if (r) {
            kfree(buf);
            return r;
        }
    }
    if (op == GPU_CMD_VK_WAIT_FOR_FENCES && (!immediate || !cargs[1] || cargs[3] > 1 ||
                                             cargs[4] > MESA_VK_FENCE_WAIT_MAX_NS)) {
        kfree(buf);
        return RMI_ERR_INVAL;
    }
    if (immediate && rmi_gpu_clients[slot].batch_open) {
        kfree(buf);
        return RMI_ERR_BUSY;
    }
    if (!rmi_gpu_clients[slot].batch_open) {
        r = gpu_cmd_begin(id);
        if (r) {
            kfree(buf);
            return RMI_ERR_IO;
        }
        rmi_gpu_clients[slot].batch_open = 1;
    }
    r = gpu_cmd_vk(id, op, (uint8_t)sig->argc, cargs, plen ? buf : NULL, (uint16_t)plen, rcap);
    kfree(buf);
    if (r) {
        /* Explicit batching keeps the preceding commands available to flush. */
        if (immediate) {
            gpu_cmd_abort(id);
            rmi_gpu_clients[slot].batch_open = 0;
        }
        return r == GPU_ERR_OVERFLOW ? RMI_ERR_TOOBIG : RMI_ERR_IO;
    }
    if (!immediate) return ret_int(ret, cap, 0);
    r = gpu_flush(id, 15000);
    rmi_gpu_clients[slot].batch_open = 0;
    if (r) return RMI_ERR_IO;
    return result_bytes(ret, cap, id, 0);
}

static int gfn_client_open(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    return client_open(ctx, a, n, ret, cap);
}

static int gfn_client_close(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    return client_close(ctx, a, n, ret, cap);
}

static int gfn_read_pixels(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    int id = (int)arg_int(a, n, 0, -1);
    int x = (int)arg_int(a, n, 1, 0);
    int y = (int)arg_int(a, n, 2, 0);
    int w = (int)arg_int(a, n, 3, 0);
    int h = (int)arg_int(a, n, 4, 0);
    if (w <= 0 || h <= 0 || w > 2048 || h > 2048) return RMI_ERR_INVAL;
    if (cap < 1) return RMI_ERR_TOOBIG;
    uint64_t need = (uint64_t)w * (uint64_t)h * 4;
    if (need > MESA_PIX_MAX) return RMI_ERR_TOOBIG;
    int slot = client_find(id, current_pid());
    if (slot < 0) return RMI_ERR_NOENT;
    if (rmi_gpu_clients[slot].batch_open) return RMI_ERR_BUSY;
    int r = gpu_cmd_begin(id);
    if (r) return RMI_ERR_IO;
    rmi_gpu_clients[slot].batch_open = 1;
    uint64_t args[7] = { (uint64_t)(uint32_t)x, (uint64_t)(uint32_t)y,
                         (uint64_t)(uint32_t)w, (uint64_t)(uint32_t)h,
                         0x1908, 0x1401, 0 };
    uint8_t payload[8];
    uint64_t marker = 0xFFFF;
    memcpy(payload, &marker, sizeof(marker));
    r = gpu_cmd_gl(id, GPU_CMD_GL_READ_PIXELS, 7, args, payload, sizeof(payload), 0);
    if (r) {
        gpu_cmd_abort(id);
        rmi_gpu_clients[slot].batch_open = 0;
        return r == GPU_ERR_OVERFLOW ? RMI_ERR_TOOBIG : RMI_ERR_IO;
    }
    uint64_t pixargs[1] = { need };
    r = gpu_cmd_gl(id, GPU_CMD_MESA_PIX, 1, pixargs, NULL, 0, 0);
    if (r) {
        gpu_cmd_abort(id);
        rmi_gpu_clients[slot].batch_open = 0;
        return r == GPU_ERR_OVERFLOW ? RMI_ERR_TOOBIG : RMI_ERR_IO;
    }
    r = gpu_flush(id, 15000);
    rmi_gpu_clients[slot].batch_open = 0;
    if (r) return RMI_ERR_IO;
    int rr = rmi_value_set_bytes(&ret[0], mesa_pix_data(), (uint32_t)need);
    return rr == RMI_OK ? 1 : rr;
}

static int gfn_call_gl(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    return call_gl_common(a, n, ret, cap, 1);
}

static int gfn_call_gl_int(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    rmi_value_t tmp;
    int r = call_gl_common(a, n, &tmp, 1, 1);
    if (r != 1) return r;
    int64_t v = 0;
    if (tmp.type == RMI_BYTES) {
        if (tmp.u.b.len >= 8) memcpy(&v, tmp.u.b.data, 8);
        else if (tmp.u.b.len >= 4) {
            uint32_t u;
            memcpy(&u, tmp.u.b.data, 4);
            v = (int64_t)u;
        }
    }
    rmi_value_free(&tmp);
    return ret_int(ret, cap, v);
}

static int gfn_call_vk(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    return call_vk_common(a, n, ret, cap, 1, 0);
}

/* Kernel-principal-only graph calls compute capacity from a validated graph.
 * The legacy client owner check still applies, but raw Vulkan objects are not
 * virtualized here; ordinary ring-3 code uses vk_surface_query_graph. */
static int gfn_call_vk_graph(void *ctx,const rmi_value_t *a,int n,rmi_value_t *ret,int cap) {
    (void)ctx;
    if(n!=4 || cap<1 || !a || a[0].type!=RMI_INT || a[0].u.i<0 || a[0].u.i>2147483647 ||
       a[1].type!=RMI_STR || !a[1].u.s || a[2].type!=RMI_BYTES || a[3].type!=RMI_BYTES)
        return RMI_ERR_INVAL;
    const struct vg_command *cmd=vg_command_find(a[1].u.s);
    if(!cmd)return RMI_ERR_NOIMPL;
    if(a[2].u.b.len!=(uint32_t)cmd->argc*8 || !a[2].u.b.data)return RMI_ERR_INVAL;
    uint64_t args[VG_MAX_ARGS]={0};memcpy(args,a[2].u.b.data,a[2].u.b.len);
    struct vg_plan plan;
    if(!vg_validate(cmd,args,cmd->argc,a[3].u.b.data,a[3].u.b.len,&plan))return RMI_ERR_INVAL;
    rmi_value_t b[5];memcpy(b,a,4*sizeof(*a));
    b[4]=(rmi_value_t){.type=RMI_INT,.u.i=a[3].u.b.len-8+GPU_RESULT_HDR+(cmd->has_ret?8:0)};
    return call_vk_common(b,5,ret,cap,1,VK_CALL_TRUSTED_GRAPH);
}

static int gfn_call_vk_raw(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    return call_vk_common(a, n, ret, cap, 1, VK_CALL_LEGACY_RAW);
}

static int gfn_batch_begin(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    int id = (int)arg_int(a, n, 0, -1);
    int slot = client_find(id, current_pid());
    if (slot < 0) return RMI_ERR_NOENT;
    if (rmi_gpu_clients[slot].batch_open) return RMI_ERR_BUSY;
    int r = gpu_cmd_begin(id);
    if (r) return RMI_ERR_IO;
    rmi_gpu_clients[slot].batch_open = 1;
    return ret_int(ret, cap, 0);
}

static int gfn_batch_gl(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    return call_gl_common(a, n, ret, cap, 0);
}

static int gfn_batch_vk(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    return call_vk_common(a, n, ret, cap, 0, 0);
}

static int gfn_batch_flush(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    int id = (int)arg_int(a, n, 0, -1);
    uint32_t timeout = (uint32_t)arg_int(a, n, 1, 15000);
    int slot = client_find(id, current_pid());
    if (slot < 0) return RMI_ERR_NOENT;
    if (!rmi_gpu_clients[slot].batch_open) return RMI_ERR_INVAL;
    int r = gpu_flush(id, timeout);
    rmi_gpu_clients[slot].batch_open = 0;
    return r ? RMI_ERR_IO : ret_int(ret, cap, 0);
}

static int gfn_batch_result(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    if (!a || n != 2 || a[0].type != RMI_INT || a[1].type != RMI_INT ||
        a[0].u.i < 0 || a[0].u.i > INT32_MAX ||
        a[1].u.i < 0 || a[1].u.i >= GPU_BATCH_MAX_CMDS)
        return RMI_ERR_INVAL;
    int id = (int)a[0].u.i;
    int index = (int)a[1].u.i;
    if (client_find(id, current_pid()) < 0) return RMI_ERR_NOENT;
    return result_bytes(ret, cap, id, index);
}

/* A directory of protocol metadata; it never promises device support. */
static int gpu_table_api(int64_t api) {
    return api == GPU_API_OPENGL || api == GPU_API_OPENGL_ES || api == GPU_API_VULKAN;
}
static int gpu_table_count(int api) {
    return api == GPU_API_VULKAN ? GPU_CMD_VK_COUNT : GPU_CMD_GL_COUNT;
}
static int gpu_table_slot(int api, int i, const char **name) {
    bool vk = api == GPU_API_VULKAN;
    *name = gpu_cmd_name((uint8_t)api, (uint16_t)((vk ? GPU_CMD_VK_FIRST : GPU_CMD_GL_FIRST) + i));
    if (!*name || strcmp(*name, "?") == 0) { *name = NULL; return 8; } /* reserved/retired */
    if (vk) {
        bool sig = mesa_vk_sigs[i].argc != 0;
        bool blocked = !sig || !vk_typed_available((uint16_t)(GPU_CMD_VK_FIRST + i));
        return 1 | (sig ? 2 : 0) | (blocked ? 8 : 0);
    }
    const char *effective = mesa_gl_sigs[i].name;
    if (!effective) return 1 | 8;
    int discrepancy = strcmp(*name, effective) != 0;
    *name = effective; /* actual wire name accepted by gl_find() */
    return 3 | (discrepancy ? 4 : 0);
}
static int gfn_command_at(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    if (!a || n != 2 || a[0].type != RMI_INT || a[1].type != RMI_INT ||
        !gpu_table_api(a[0].u.i) || a[1].u.i < 0) return RMI_ERR_INVAL;
    if (!ret || cap < 2) return RMI_ERR_TOOBIG;
    int api = (int)a[0].u.i;
    if (a[1].u.i >= gpu_table_count(api)) return RMI_ERR_NOENT;
    const char *name = NULL;
    int flags = gpu_table_slot(api, (int)a[1].u.i, &name);
    int r = ret_str(ret, cap, name ? name : "");
    if (r < 0) return r;
    ret_int(ret+1, cap-1, flags);
    return 2;
}
/* Existing list ABI is preserved. Size from actual names, not an arbitrary
 * truncation point. command_at can enumerate even slots lacking a signature. */
static int table_names(int api, rmi_value_t *ret, int cap) {
    if (!ret || cap < 1) return RMI_ERR_TOOBIG;
    size_t bytes = 0;
    int count = gpu_table_count(api);
    for (int i = 0; i < count; ++i) {
        const char *name = api == GPU_API_VULKAN
            ? gpu_cmd_name(GPU_API_VULKAN, (uint16_t)(GPU_CMD_VK_FIRST+i))
            : mesa_gl_sigs[i].name;
        if (!name) continue;
        size_t len = strlen(name) + 1;
        if (len > RMI_MAX_BYTES - bytes) return RMI_ERR_TOOBIG;
        bytes += len;
    }
    char *buf = kmalloc(bytes+1);
    if (!buf) return RMI_ERR_NOMEM;
    char *pos = buf;
    for (int i = 0; i < count; ++i) {
        const char *name = api == GPU_API_VULKAN
            ? gpu_cmd_name(GPU_API_VULKAN, (uint16_t)(GPU_CMD_VK_FIRST+i))
            : mesa_gl_sigs[i].name;
        if (!name) continue;
        size_t len = strlen(name); memcpy(pos,name,len); pos += len; *pos++ = '\n';
    }
    *pos = '\0';
    int r = ret_str(ret,cap,buf); kfree(buf); return r;
}
static int gfn_gl_commands(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx; (void)a; (void)n; return table_names(GPU_API_OPENGL,ret,cap);
}
static int gfn_vk_commands(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx; (void)a; (void)n; return table_names(GPU_API_VULKAN,ret,cap);
}

static int gfn_gl_sig(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    const char *name = NULL;
    if (n > 0 && a[0].type == RMI_STR) name = a[0].u.s;
    const struct mesa_gl_sig *sig = gl_find(name);
    if (!sig) return RMI_ERR_NOENT;
    char line[256];
    size_t o = 0;
    o += (size_t)snprintf(line + o, sizeof(line) - o, "argc=%u out=%u has_ret=%u types=", sig->argc, sig->out_kind,
                          sig->has_ret);
    for (int i = 0; i < sig->argc && o + 4 < sizeof(line); i++) {
        const char *t = sig->types[i] == M_T_I ? "i" : sig->types[i] == M_T_F ? "f" : sig->types[i] == M_T_D ? "d" : "p";
        o += (size_t)snprintf(line + o, sizeof(line) - o, "%s%s", i ? "," : "", t);
    }
    return ret_str(ret, cap, line);
}

static int gfn_vk_sig(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    const char *name = NULL;
    if (n > 0 && a[0].type == RMI_STR) name = a[0].u.s;
    uint8_t vki = 0;
    const struct mesa_vk_sig *sig = vk_find(name, &vki);
    if (!sig) return RMI_ERR_NOENT;
    char line[256];
    size_t o = 0;
    o += (size_t)snprintf(line + o, sizeof(line) - o, "argc=%u has_ret=%u kinds=", sig->argc, sig->has_ret);
    for (int i = 0; i < sig->argc && i < 12 && o + 8 < sizeof(line); i++)
        o += (size_t)snprintf(line + o, sizeof(line) - o, "%s%u", i ? "," : "", sig->a[i].kind);
    snprintf(line + o, sizeof(line) - o, " typed=%s", sig->argc && vk_typed_available((uint16_t)(GPU_CMD_VK_FIRST + vki)) ? "flat" : "noimpl");
    return ret_str(ret, cap, line);
}

static int gfn_api_info(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    (void)a;
    (void)n;
    struct gpu_api_info info;
    if (gpu_core_api_info(&info)) return RMI_ERR_IO;
    char line[512];
    snprintf(line, sizeof(line), "gl=%u vk=%u drm=%u batch=%u slots=%u protocol=%u drv=%s %s drm=%u.%u.%u",
             info.gl_commands, info.vk_commands, info.drm_commands, info.batch_bytes, info.ring_slots,
             info.protocol, info.drv_name, info.drv_desc, info.drm_version[0], info.drm_version[1],
             info.drm_version[2]);
    return ret_str(ret, cap, line);
}

/* Typed native entry points require exact integer arguments: never coerce a
 * float, truncate a 64-bit index, or accept a pointer or a GEM ID. */
static int scanout_err(int r) {
    switch (r) {
    case GPU_OK: return RMI_OK;
    case GPU_ERR_BUSY: return RMI_ERR_BUSY;
    case GPU_ERR_NOMEM: return RMI_ERR_NOMEM;
    case GPU_ERR_STATE: return RMI_ERR_NOENT;
    case GPU_ERR_PARAM: return RMI_ERR_INVAL;
    case GPU_ERR_UNSUPPORTED: return RMI_ERR_NOIMPL;
    default: return RMI_ERR_IO;
    }
}
static int scanout_open(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    struct process *p = rmi_caller();
    if (!p || p->exiting) return RMI_ERR_ACCESS;
    if (n != 4 || !a) return RMI_ERR_INVAL;
    if (cap < 4) return RMI_ERR_TOOBIG;
    for (int i = 0; i < 4; ++i) if (a[i].type != RMI_INT) return RMI_ERR_INVAL;
    if (a[0].u.i != 1 || a[3].u.i != 1 || a[1].u.i < 0 || a[1].u.i >= GPU_DEVICE_MAX ||
        a[2].u.i < 0 || a[2].u.i >= GPU_MON_MAX) return RMI_ERR_INVAL;
    int64_t h; int mode, w, height;
    int r = gpu_scanout_open(p->pid, (int)a[1].u.i, (int)a[2].u.i, &h, &mode, &w, &height);
    if (r) return scanout_err(r);
    if (p->exiting || p->done) { gpu_scanout_close(p->pid, h); return RMI_ERR_NOENT; }
    int64_t fields[4] = {h, mode, w, height};
    for (int i = 0; i < 4; ++i) ret_int(&ret[i], 1, fields[i]);
    return 4;
}
static int scanout_frame(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    int pid = current_pid();
    if (pid <= 0) return RMI_ERR_ACCESS;
    if (n != 3 || !a || a[0].type != RMI_INT || a[1].type != RMI_INT || a[2].type != RMI_BYTES ||
        a[0].u.i <= 0 || a[1].u.i < 0 || a[1].u.i > 0xffffff) return RMI_ERR_INVAL;
    if (cap < 1) return RMI_ERR_TOOBIG;
    int r = gpu_scanout_frame(pid, a[0].u.i, (uint32_t)a[1].u.i, a[2].u.b.data, a[2].u.b.len);
    return r ? scanout_err(r) : ret_int(ret, cap, 0);
}
static int rgba_target(void *ctx,const rmi_value_t *a,int n,rmi_value_t *ret,int cap) {
    (void)ctx;
    if(n!=1||!a||a[0].type!=RMI_INT||a[0].u.i< -1||a[0].u.i>=GPU_MON_MAX)return RMI_ERR_INVAL;
    if(cap<2)return RMI_ERR_TOOBIG;
    if(!gpu_stack_started())return RMI_ERR_NOENT;
    int selected=-1,dev=-1;
    /* Preserve legacy automatic selection: an existing managed monitor wins
     * over newly eligible console routes. Never silently choose between two
     * eligible monitors of the same class. Explicit selection stays exact. */
    for(int pass=0;pass<2&&selected<0;pass++) {
        for(int i=0;i<gpu_monitor_count();i++) {
            const gpu_monitor *m=gpu_monitor_get(i);
            if((a[0].u.i>=0&&a[0].u.i!=i)||!m||!!m->enabled!=(pass==0))continue;
            int candidate=gpu_monitor_lease_target(m->dev_idx,i);
            if(candidate==GPU_ERR_BUSY)return RMI_ERR_BUSY;
            if(candidate!=GPU_OK)continue;
            if(selected>=0)return RMI_ERR_BUSY;
            selected=i;dev=m->dev_idx;
        }
    }
    if(selected<0||dev<0)return RMI_ERR_NOENT;
    ret_int(ret,1,dev);ret_int(ret+1,1,selected);return 2;
}
/* A hint only: opening a surface still revalidates the actual DRM lease.
 * Do not probe a card, change PRIME, or initialize the GPU from a query. */
static int render_target(void *ctx,const rmi_value_t *a,int n,rmi_value_t *ret,int cap) {
    (void)ctx;
    if(n!=1||!a||a[0].type!=RMI_INT||a[0].u.i< -1||a[0].u.i>=GPU_MON_MAX)return RMI_ERR_INVAL;
    if(cap<3)return RMI_ERR_TOOBIG;
    uint32_t generation=0;
    int dev=mesa_prime_route(&generation), selected=-1;
    if(gpu_stack_started()&&dev>=0) {
        for(int i=0;i<gpu_monitor_count();i++) {
            const gpu_monitor *m=gpu_monitor_get(i);
            if(!m||m->dev_idx!=dev||(a[0].u.i>=0&&a[0].u.i!=i))continue;
            int candidate=gpu_monitor_lease_target(dev,i);
            if(candidate==GPU_ERR_BUSY)return RMI_ERR_BUSY;
            if(candidate!=GPU_OK)continue;
            if(selected>=0)return RMI_ERR_BUSY;
            selected=i;
        }
        /* An initialized render GPU is not necessarily a usable scanout. */
        if(selected<0)return RMI_ERR_NOENT;
    } else dev=-1;
    ret_int(ret,1,dev);ret_int(ret+1,1,selected);ret_int(ret+2,1,generation);return 3;
}
static int rgba_rows(void *ctx,const rmi_value_t *a,int n,rmi_value_t *ret,int cap) {
    (void)ctx;int pid=current_pid();
    if(pid<=0)return RMI_ERR_ACCESS;
    if(n!=5||!a||a[0].type!=RMI_INT||a[0].u.i<=0||a[1].type!=RMI_INT||a[1].u.i<1||a[1].u.i>2048||
       a[2].type!=RMI_INT||a[2].u.i<1||a[2].u.i>2048||a[3].type!=RMI_INT||a[3].u.i<0||a[3].u.i>=a[2].u.i||
       a[4].type!=RMI_BYTES||!a[4].u.b.data)return RMI_ERR_INVAL;
    if(cap<1)return RMI_ERR_TOOBIG;
    int r=gpu_scanout_rgba_rows(pid,a[0].u.i,(int)a[1].u.i,(int)a[2].u.i,(int)a[3].u.i,a[4].u.b.data,a[4].u.b.len);
    return r?scanout_err(r):ret_int(ret,cap,0);
}
static int rgba_show(void *ctx,const rmi_value_t *a,int n,rmi_value_t *ret,int cap) {
    (void)ctx;int pid=current_pid();
    if(pid<=0)return RMI_ERR_ACCESS;
    if(n!=1||!a||a[0].type!=RMI_INT||a[0].u.i<=0)return RMI_ERR_INVAL;
    if(cap<1)return RMI_ERR_TOOBIG;
    int r=gpu_scanout_rgba_show(pid,a[0].u.i);
    return r?scanout_err(r):ret_int(ret,cap,0);
}
static int scanout_close(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    int pid = current_pid();
    if (pid <= 0) return RMI_ERR_ACCESS;
    if (n != 1 || !a || a[0].type != RMI_INT || a[0].u.i <= 0) return RMI_ERR_INVAL;
    if (cap < 1) return RMI_ERR_TOOBIG;
    int r = gpu_scanout_close(pid, a[0].u.i);
    return r ? scanout_err(r) : ret_int(ret, cap, 0);
}

#include "gpu_gl_surface_validate.h"

static int gl_surface_open(void *ctx,const rmi_value_t *a,int n,rmi_value_t *ret,int cap) {
    (void)ctx;
    struct process *p=rmi_caller();
    if (!p || p->exiting || p->done) return RMI_ERR_ACCESS;
    if (!a || n!=4) return RMI_ERR_INVAL;
    if (cap<4) return RMI_ERR_TOOBIG;
    for (int i=0;i<4;i++) if (a[i].type!=RMI_INT) return RMI_ERR_INVAL;
    if ((a[0].u.i!=1 && a[0].u.i!=2) || a[3].u.i!=1 ||
        !((a[1].u.i==-1 && a[2].u.i==-1) ||
        (a[1].u.i>=0 && a[1].u.i<GPU_DEVICE_MAX && a[2].u.i>=0 && a[2].u.i<GPU_MON_MAX)))
        return RMI_ERR_INVAL;
    int64_t h;int path,w,height;
    int r=gpu_gl_surface_open_profile(p->pid,(int)a[1].u.i,(int)a[2].u.i,a[0].u.i==2,&h,&path,&w,&height);
    if (r) return scanout_err(r);
    if (p->exiting || p->done) {gpu_scanout_close(p->pid,h);return RMI_ERR_NOENT;}
    ret_int(ret,cap,h);ret_int(ret+1,cap-1,path);ret_int(ret+2,cap-2,w);ret_int(ret+3,cap-3,height);
    return 4;
}
static int gl_surface_step(const rmi_value_t *a,int n,rmi_value_t *ret,int cap,bool present) {
    int pid=current_pid();
    if (pid<=0) return RMI_ERR_ACCESS;
    if (!a || n!=1 || a[0].type!=RMI_INT || a[0].u.i<=0) return RMI_ERR_INVAL;
    if (cap<1) return RMI_ERR_TOOBIG;
    int r=present?gpu_gl_surface_present(pid,a[0].u.i):gpu_gl_surface_acquire(pid,a[0].u.i);
    return r?scanout_err(r):ret_int(ret,cap,0);
}
static int gl_surface_acquire(void *ctx,const rmi_value_t *a,int n,rmi_value_t *ret,int cap) {
    (void)ctx;return gl_surface_step(a,n,ret,cap,false);
}
static int gl_surface_present(void *ctx,const rmi_value_t *a,int n,rmi_value_t *ret,int cap) {
    (void)ctx;return gl_surface_step(a,n,ret,cap,true);
}
static int gl_surface_call(void *ctx,const rmi_value_t *a,int n,rmi_value_t *ret,int cap) {
    (void)ctx;int pid=current_pid();
    if (pid<=0) return RMI_ERR_ACCESS;
    if (!a || n!=3 || a[0].type!=RMI_INT || a[0].u.i<=0 || a[1].type!=RMI_STR ||
        !a[1].u.s || a[2].type!=RMI_BYTES) return RMI_ERR_INVAL;
    if (cap<1) return RMI_ERR_TOOBIG;
    const struct mesa_gl_sig *sig=gl_find(a[1].u.s);
    if (!sig) return RMI_ERR_NOIMPL;
    uint16_t op=(uint16_t)(GPU_CMD_GL_FIRST+(sig-mesa_gl_sigs));
    int r=surf_validate(op,sig,a[2].u.b.data,a[2].u.b.len);
    if (r) return r;
    uint64_t args[16]={0};
    uint8_t *payload=kmalloc(GPU_BATCH_PAYLOAD),*out=kmalloc(4096);
    if (!payload || !out) {if(payload)kfree(payload);if(out)kfree(out);return RMI_ERR_NOMEM;}
    uint32_t plen=0;uint16_t rcap=0,len=0;
    r=gl_build(sig,a[2].u.b.data,a[2].u.b.len,args,payload,&plen,&rcap);
    if (!r) {
        memset(out,0,4096);
        int q=gpu_gl_surface_command(pid,a[0].u.i,op,sig->argc,args,payload,(uint16_t)plen,rcap,out,&len);
        r=q?scanout_err(q):rmi_value_set_bytes(ret,out,len);
        if (!r) r=1;
    }
    kfree(payload);kfree(out);return r;
}


#include "rmi_gpu_vk_surface.inc"

static const struct rmi_sym_def gpu_syms[] = {
    VK_SURFACE_RMI_SYMS
    RMI_FUNC_DEF("gl_surface_open",RMI_ACCESS_PUBLIC_RW,gl_surface_open,NULL,
        "(version:int,dev:int,monitor:int,fullscreen:int)->(handle:int,path:int,width:int,height:int)"),
    RMI_FUNC_DEF("gl_surface_acquire",RMI_ACCESS_PUBLIC_RW,gl_surface_acquire,NULL,"(handle:int)->int"),
    RMI_FUNC_DEF("gl_surface_call",RMI_ACCESS_PUBLIC_RW,gl_surface_call,NULL,"(handle:int,name:str,args:bytes)->bytes"),
    RMI_FUNC_DEF("gl_surface_present",RMI_ACCESS_PUBLIC_RW,gl_surface_present,NULL,"(handle:int)->int"),
    RMI_FUNC_DEF("gl_surface_close",RMI_ACCESS_PUBLIC_RW,scanout_close,NULL,"(handle:int)->int"),

    RMI_FUNC_DEF("render_target", RMI_ACCESS_PUBLIC_READ, render_target, NULL, "(monitor:int) -> (dev:int, monitor:int, generation:int)"),
    RMI_FUNC_DEF("scanout_rgba_target", RMI_ACCESS_PUBLIC_READ, rgba_target,NULL, "(monitor:int)->(dev:int,monitor:int)"),
    RMI_FUNC_DEF("scanout_rgba_rows", RMI_ACCESS_PUBLIC_RW, rgba_rows,NULL, "(handle:int,width:int,height:int,y:int,rgba:bytes)->int"),
    RMI_FUNC_DEF("scanout_rgba_show", RMI_ACCESS_PUBLIC_RW, rgba_show,NULL, "(handle:int)->int"),
    RMI_FUNC_DEF("scanout_open", RMI_ACCESS_PUBLIC_RW, scanout_open, NULL,
                 "(version:int,dev:int,monitor:int,fullscreen:int)->(handle:int,path:int,width:int,height:int)"),
    RMI_FUNC_DEF("scanout_frame", RMI_ACCESS_PUBLIC_RW, scanout_frame, NULL,
                 "(handle:int,rgb:int,triangles:bytes)->int"),
    RMI_FUNC_DEF("scanout_close", RMI_ACCESS_PUBLIC_RW, scanout_close, NULL, "(handle:int)->int"),
    RMI_VAR_GETTER("device_count", RMI_INT, RMI_ACCESS_PUBLIC_READ, gget_device_count, NULL),
    RMI_VAR_GETTER("monitor_count", RMI_INT, RMI_ACCESS_PUBLIC_READ, gget_monitor_count, NULL),
    RMI_VAR_GETTER("stack_started", RMI_INT, RMI_ACCESS_PUBLIC_READ, gget_stack_started, NULL),
    RMI_VAR_GETTER("desktop_width", RMI_INT, RMI_ACCESS_PUBLIC_READ, gget_desktop_width, NULL),
    RMI_VAR_GETTER("desktop_height", RMI_INT, RMI_ACCESS_PUBLIC_READ, gget_desktop_height, NULL),
    RMI_FUNC_DEF("devices", RMI_ACCESS_PUBLIC_READ, gfn_devices, NULL, "() -> str"),
    RMI_FUNC_DEF("device", RMI_ACCESS_PUBLIC_READ, gfn_device, NULL, "(index:int) -> str"),
    RMI_FUNC_DEF("monitors", RMI_ACCESS_PUBLIC_READ, gfn_monitors, NULL, "() -> str"),
    RMI_FUNC_DEF("monitor", RMI_ACCESS_PUBLIC_READ, gfn_monitor, NULL, "(index:int) -> str"),
    RMI_FUNC_DEF("modes", RMI_ACCESS_PUBLIC_READ, gfn_modes, NULL, "(index:int) -> str"),
    RMI_FUNC_DEF("set_mode", RMI_ACCESS_PUBLIC_RW, gfn_set_mode, NULL, "(index:int, mode:int) -> int"),
    RMI_FUNC_DEF("set_mode_wh", RMI_ACCESS_PUBLIC_RW, gfn_set_mode_wh, NULL,
                 "(index:int, width:int, height:int, hz:int) -> int"),
    RMI_FUNC_DEF("enable", RMI_ACCESS_PUBLIC_RW, gfn_enable, NULL, "(index:int, mode:int) -> int"),
    RMI_FUNC_DEF("disable", RMI_ACCESS_PUBLIC_RW, gfn_disable, NULL, "(index:int) -> int"),
    RMI_FUNC_DEF("brightness", RMI_ACCESS_PUBLIC_RW, gfn_brightness, NULL, "(index:int, percent:int) -> int"),
    RMI_FUNC_DEF("move", RMI_ACCESS_PUBLIC_RW, gfn_move, NULL, "(index:int, x:int, y:int) -> int"),
    RMI_FUNC_DEF("layout_auto", RMI_ACCESS_PUBLIC_RW, gfn_layout_auto, NULL, "() -> int"),
    RMI_FUNC_DEF("clone", RMI_ACCESS_PUBLIC_RW, gfn_clone, NULL, "(dst:int, src:int) -> int"),
    RMI_FUNC_DEF("start_stack", RMI_ACCESS_PRIVATE, gfn_start_stack, NULL, "() -> int"),
    RMI_FUNC_DEF("init", RMI_ACCESS_PRIVATE, gfn_init, NULL, "(path:str) -> (int,int)"),
    RMI_FUNC_DEF("stack_status", RMI_ACCESS_PUBLIC_READ, gfn_stack_status, NULL, "() -> str"),
    RMI_FUNC_DEF("drivers", RMI_ACCESS_PUBLIC_READ, gfn_drivers, NULL, "() -> str"),
    RMI_FUNC_DEF("client_open", RMI_ACCESS_PUBLIC_RW, gfn_client_open, NULL, "(dev:int, api:int) -> int"),
    RMI_FUNC_DEF("client_close", RMI_ACCESS_PUBLIC_RW, gfn_client_close, NULL, "(client:int) -> int"),
    RMI_FUNC_DEF("call_gl", RMI_ACCESS_PUBLIC_RW, gfn_call_gl, NULL, "(client:int, name:str, args:bytes) -> bytes"),
    RMI_FUNC_DEF("call_opengl_func", RMI_ACCESS_PUBLIC_RW, gfn_call_gl, NULL, "(client:int, name:str, args:bytes) -> bytes"),
    RMI_FUNC_DEF("call_gl_int", RMI_ACCESS_PUBLIC_RW, gfn_call_gl_int, NULL, "(client:int, name:str, args:bytes) -> int"),
    RMI_FUNC_DEF("read_pixels", RMI_ACCESS_PUBLIC_RW, gfn_read_pixels, NULL,
                 "(client:int, x:int, y:int, width:int, height:int) -> bytes"),
    RMI_FUNC_DEF("call_opengl_func_int", RMI_ACCESS_PUBLIC_RW, gfn_call_gl_int, NULL,
                 "(client:int, name:str, args:bytes) -> int"),
    RMI_FUNC_DEF("call_vk", RMI_ACCESS_PUBLIC_RW, gfn_call_vk, NULL, "(client:int, name:str, args:bytes) -> bytes"),
    RMI_FUNC_DEF("call_vulkan_func", RMI_ACCESS_PUBLIC_RW, gfn_call_vk, NULL, "(client:int, name:str, args:bytes) -> bytes"),
    RMI_FUNC_DEF("call_vk_graph", RMI_ACCESS_PRIVATE, gfn_call_vk_graph, NULL,
                 "(client:int, name:str, args:bytes, graph:bytes) -> bytes"),
    RMI_FUNC_DEF("call_vk_raw", RMI_ACCESS_PUBLIC_RW, gfn_call_vk_raw, NULL,
                 "(client:int, name:str, args:bytes, payload:bytes, result_cap:int) -> bytes"),
    RMI_FUNC_DEF("call_vulkan_func_raw", RMI_ACCESS_PUBLIC_RW, gfn_call_vk_raw, NULL,
                 "(client:int, name:str, args:bytes, payload:bytes, result_cap:int) -> bytes"),
    RMI_FUNC_DEF("batch_begin", RMI_ACCESS_PUBLIC_RW, gfn_batch_begin, NULL, "(client:int) -> int"),
    RMI_FUNC_DEF("batch_gl", RMI_ACCESS_PUBLIC_RW, gfn_batch_gl, NULL, "(client:int, name:str, args:bytes) -> int"),
    RMI_FUNC_DEF("batch_vk", RMI_ACCESS_PUBLIC_RW, gfn_batch_vk, NULL, "(client:int, name:str, args:bytes) -> int"),
    RMI_FUNC_DEF("batch_flush", RMI_ACCESS_PUBLIC_RW, gfn_batch_flush, NULL, "(client:int, timeout:int) -> int"),
    RMI_FUNC_DEF("batch_result", RMI_ACCESS_PUBLIC_RW, gfn_batch_result, NULL, "(client:int, index:int) -> bytes"),
    RMI_FUNC_DEF("command_at", RMI_ACCESS_PUBLIC_READ, gfn_command_at, NULL, "(api:int, index:int) -> (str, int)"),
    RMI_FUNC_DEF("gl_commands", RMI_ACCESS_PUBLIC_READ, gfn_gl_commands, NULL, "() -> str"),
    RMI_FUNC_DEF("vk_commands", RMI_ACCESS_PUBLIC_READ, gfn_vk_commands, NULL, "() -> str"),
    RMI_FUNC_DEF("gl_sig", RMI_ACCESS_PUBLIC_READ, gfn_gl_sig, NULL, "(name:str) -> str"),
    RMI_FUNC_DEF("vk_sig", RMI_ACCESS_PUBLIC_READ, gfn_vk_sig, NULL, "(name:str) -> str"),
    RMI_FUNC_DEF("api_info", RMI_ACCESS_PUBLIC_READ, gfn_api_info, NULL, "() -> str"),
    RMI_SYM_LAST,
};

RMI_SPACE_REGISTER(gpu, "GPU adapters, monitors and modes", RMI_ACCESS_PUBLIC_READ, gpu_syms);
