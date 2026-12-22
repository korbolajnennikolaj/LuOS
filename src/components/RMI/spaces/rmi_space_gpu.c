// SPDX-License-Identifier: MIT
// Copyright (c) 2026 korbolajnennikolaj

#include "components/RMI/rmi_spaces.h"
#include "components/Memory/heap.h"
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

static int gfn_start_stack(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    (void)a;
    (void)n;
    int r = gpu_start_stack();
    return r ? RMI_ERR_IO : ret_int(ret, cap, 0);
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
    if (sig->out_kind == M_OUT_CSTR && out_len < 256) out_len = 256;
    if (sig->out_kind != M_OUT_NONE && out_len == 0) out_len = 4;
    uint32_t rc = out_len + 4 + (sig->has_ret ? 8 : 0);
    if (rc > 4096) return RMI_ERR_TOOBIG;
    *rcap = (uint16_t)rc;
    *plen = data_off + used;
    return RMI_OK;
}

static int vk_build(const struct mesa_vk_sig *sig, const uint8_t *args, uint32_t alen, uint64_t *cargs,
                    uint8_t *payload, uint32_t *plen, uint16_t *rcap) {
    memset(payload, 0, 8);
    uint32_t used = 0;
    uint32_t out_len = 0;
    struct rmi_argbuf b = { args, alen, 0 };
    for (int i = 0; i < sig->argc && i < 12; i++) {
        uint8_t type;
        uint64_t scalar = 0;
        const uint8_t *data = NULL;
        uint32_t len = 0;
        int rr = arg_next(&b, &type, &scalar, &data, &len);
        if (rr) return rr;
        uint8_t kind = sig->a[i].kind & 0xF;
        bool is_out = kind == M_VA_POUT_STRUCT || kind == M_VA_POUT_HANDLE || kind == M_VA_PSCALAR_OUT;
        bool is_ptr = kind == M_VA_PSTRUCT || kind == M_VA_PSTRUCT_ARR || kind == M_VA_PSCALAR_IN ||
                      kind == M_VA_PSTR || kind == M_VA_POPEN;
        if (is_out || (type == RMI_GPU_ARG_OUT && is_ptr)) {
            cargs[i] = 0xFFFF;
            uint32_t want = len ? len : 8;
            if (kind == M_VA_POUT_STRUCT && sig->a[i].strct)
                want = mesa_vk_structs[sig->a[i].strct].size;
            else if (kind == M_VA_POUT_HANDLE) {
                uint64_t cnt = 1;
                if (sig->a[i].count_arg != MESA_SIG_NONE && sig->a[i].count_arg < sig->argc)
                    cnt = cargs[sig->a[i].count_arg];
                want = (uint32_t)(cnt ? cnt : 1) * 8;
            } else if (kind == M_VA_PSCALAR_OUT) {
                want = 4;
            }
            if (want > out_len) out_len = want;
        } else if (is_ptr) {
            if (type == RMI_GPU_ARG_BYTES) {
                if (8u + (uint64_t)used + len > GPU_BATCH_PAYLOAD) return RMI_ERR_TOOBIG;
                if (len) memcpy(payload + 8 + used, data, len);
                cargs[i] = used;
                used += len;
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
        } else {
            cargs[i] = 0;
        }
    }
    if (out_len == 0) out_len = 8;
    uint32_t rc = out_len + 4 + (sig->has_ret ? 8 : 0);
    if (rc > 4096) return RMI_ERR_TOOBIG;
    *rcap = (uint16_t)rc;
    *plen = 8 + used;
    return RMI_OK;
}

static int result_bytes(rmi_value_t *ret, int cap, int client, int index) {
    uint16_t len = 0;
    uint8_t *out = kmalloc(4096);
    if (!out) return RMI_ERR_NOMEM;
    int r = gpu_result(client, (uint16_t)index, out, 4096, &len);
    if (r != GPU_OK && r != GPU_ERR_PARAM && r != GPU_ERR_STATE) {
        kfree(out);
        return RMI_ERR_IO;
    }
    if (len > 4096) len = 4096;
    int rr = ret && cap > 0 ? rmi_value_set_bytes(&ret[0], out, len) : RMI_ERR_TOOBIG;
    kfree(out);
    return rr == RMI_OK ? 1 : rr;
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
    uint8_t vki = 0;
    const struct mesa_vk_sig *sig = vk_find(name, &vki);
    if (!sig) return RMI_ERR_NOENT;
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
    uint16_t op = (uint16_t)(GPU_CMD_VK_FIRST + vki);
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

static int gfn_call_vk_raw(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    return call_vk_common(a, n, ret, cap, 1, 1);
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
    int id = (int)arg_int(a, n, 0, -1);
    int index = (int)arg_int(a, n, 1, 0);
    if (client_find(id, current_pid()) < 0) return RMI_ERR_NOENT;
    return result_bytes(ret, cap, id, index);
}

static int gfn_gl_commands(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    (void)a;
    (void)n;
    char *buf = kmalloc(16384);
    if (!buf) return RMI_ERR_NOMEM;
    size_t o = 0;
    buf[0] = '\0';
    for (int i = 0; i < GPU_CMD_GL_COUNT && o + 96 < 16384; i++) {
        const char *name = mesa_gl_sigs[i].name;
        if (!name) continue;
        int w = snprintf(buf + o, 16384 - o, "%s\n", name);
        if (w > 0) o += (size_t)w;
    }
    int r = ret_str(ret, cap, buf);
    kfree(buf);
    return r;
}

static int gfn_vk_commands(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    (void)a;
    (void)n;
    char *buf = kmalloc(16384);
    if (!buf) return RMI_ERR_NOMEM;
    size_t o = 0;
    buf[0] = '\0';
    for (int i = 0; i < GPU_CMD_VK_COUNT && o + 96 < 16384; i++) {
        const char *name = gpu_cmd_name(GPU_API_VULKAN, (uint16_t)(GPU_CMD_VK_FIRST + i));
        if (!name) continue;
        int w = snprintf(buf + o, 16384 - o, "%s\n", name);
        if (w > 0) o += (size_t)w;
    }
    int r = ret_str(ret, cap, buf);
    kfree(buf);
    return r;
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

/* Typed native entry points. Unlike legacy GL calls, never coerce a float or
 * truncate a 64-bit value to an index; never accept a pointer or a GEM ID. */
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
static int scanout_close(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    int pid = current_pid();
    if (pid <= 0) return RMI_ERR_ACCESS;
    if (n != 1 || !a || a[0].type != RMI_INT || a[0].u.i <= 0) return RMI_ERR_INVAL;
    if (cap < 1) return RMI_ERR_TOOBIG;
    int r = gpu_scanout_close(pid, a[0].u.i);
    return r ? scanout_err(r) : ret_int(ret, cap, 0);
}

static const struct rmi_sym_def gpu_syms[] = {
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
    RMI_FUNC_DEF("start_stack", RMI_ACCESS_PUBLIC_RW, gfn_start_stack, NULL, "() -> int"),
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
    RMI_FUNC_DEF("call_vk_raw", RMI_ACCESS_PUBLIC_RW, gfn_call_vk_raw, NULL,
                 "(client:int, name:str, args:bytes, payload:bytes, result_cap:int) -> bytes"),
    RMI_FUNC_DEF("call_vulkan_func_raw", RMI_ACCESS_PUBLIC_RW, gfn_call_vk_raw, NULL,
                 "(client:int, name:str, args:bytes, payload:bytes, result_cap:int) -> bytes"),
    RMI_FUNC_DEF("batch_begin", RMI_ACCESS_PUBLIC_RW, gfn_batch_begin, NULL, "(client:int) -> int"),
    RMI_FUNC_DEF("batch_gl", RMI_ACCESS_PUBLIC_RW, gfn_batch_gl, NULL, "(client:int, name:str, args:bytes) -> int"),
    RMI_FUNC_DEF("batch_vk", RMI_ACCESS_PUBLIC_RW, gfn_batch_vk, NULL, "(client:int, name:str, args:bytes) -> int"),
    RMI_FUNC_DEF("batch_flush", RMI_ACCESS_PUBLIC_RW, gfn_batch_flush, NULL, "(client:int, timeout:int) -> int"),
    RMI_FUNC_DEF("batch_result", RMI_ACCESS_PUBLIC_RW, gfn_batch_result, NULL, "(client:int, index:int) -> bytes"),
    RMI_FUNC_DEF("gl_commands", RMI_ACCESS_PUBLIC_READ, gfn_gl_commands, NULL, "() -> str"),
    RMI_FUNC_DEF("vk_commands", RMI_ACCESS_PUBLIC_READ, gfn_vk_commands, NULL, "() -> str"),
    RMI_FUNC_DEF("gl_sig", RMI_ACCESS_PUBLIC_READ, gfn_gl_sig, NULL, "(name:str) -> str"),
    RMI_FUNC_DEF("vk_sig", RMI_ACCESS_PUBLIC_READ, gfn_vk_sig, NULL, "(name:str) -> str"),
    RMI_FUNC_DEF("api_info", RMI_ACCESS_PUBLIC_READ, gfn_api_info, NULL, "() -> str"),
    RMI_SYM_LAST,
};

RMI_SPACE_REGISTER(gpu, "GPU adapters, monitors and modes", RMI_ACCESS_PUBLIC_READ, gpu_syms);
