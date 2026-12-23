// SPDX-License-Identifier: MIT
// Copyright (c) 2026 korbolajnennikolaj

#include "components/RMI/rmi_spaces.h"
#include "components/Memory/heap.h"
#include "drivers/Audio/audio_core.h"
#include "kernel/proc/process.h"
#include "kernel/scheduler/scheduler.h"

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

static struct audio_core_driver *core(void) {
    return return_audio_core_driver();
}

static int dev_index(int64_t index) {
    if (index >= 0) return (int)index;
    uint32_t mask = audio_route_mask_get();
    if (mask) {
        for (int i = 0; i < AUDIO_ROUTE_MAX_DEVICES; i++)
            if (mask & (1u << i)) return i;
    }
    return 0;
}

static int aget_count(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    (void)a;
    (void)n;
    return ret_int(ret, cap, (int64_t)audio_get_device_count());
}

static int aget_default(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    (void)a;
    (void)n;
    return ret_int(ret, cap, (int64_t)dev_index(-1));
}

static int aget_route_mask(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    (void)a;
    (void)n;
    return ret_int(ret, cap, (int64_t)audio_route_mask_get());
}

static void format_device(int index, struct audio_device *d, char *out, size_t cap) {
    snprintf(out, cap,
             "index=%d type=%s name=\"%s\" playback=%d capture=%d rate=%u channels=%u codec=\"%s\" flags=0x%x",
             index, audio_type_name(d->type), d->name, d->has_direction[AUDIO_DIR_PLAYBACK] ? 1 : 0,
             d->has_direction[AUDIO_DIR_CAPTURE] ? 1 : 0, d->fixed_rate ? d->fixed_rate : AUDIO_DEFAULT_RATE,
             d->max_channels[AUDIO_DIR_PLAYBACK], d->codec_name, d->flags);
}

static int afn_devices(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    (void)a;
    (void)n;
    char buf[8192];
    size_t o = 0;
    buf[0] = '\0';
    int count = audio_get_device_count();
    for (int i = 0; i < count && o + 512 < sizeof(buf); i++) {
        struct audio_device *d = audio_get_device(i);
        if (!d) continue;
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

static int afn_device(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    struct audio_device *d = audio_get_device((int)arg_int(a, n, 0, -1));
    if (!d) return RMI_ERR_NOENT;
    char line[512];
    format_device(d->index, d, line, sizeof(line));
    return ret_str(ret, cap, line);
}

static int afn_volume(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    struct audio_core_driver *c = core();
    if (!c || !c->get_volume) return RMI_ERR_NOIMPL;
    int dev = dev_index(arg_int(a, n, 0, -1));
    int dir = (int)arg_int(a, n, 1, AUDIO_DIR_PLAYBACK);
    if (dir != AUDIO_DIR_PLAYBACK && dir != AUDIO_DIR_CAPTURE) return RMI_ERR_INVAL;
    int v = c->get_volume(dev, (uint8_t)dir);
    return v < 0 ? RMI_ERR_IO : ret_int(ret, cap, v);
}

static int afn_set_volume(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    struct audio_core_driver *c = core();
    if (!c || !c->set_volume) return RMI_ERR_NOIMPL;
    int dev = dev_index(arg_int(a, n, 0, -1));
    int dir = (int)arg_int(a, n, 1, AUDIO_DIR_PLAYBACK);
    int value = (int)arg_int(a, n, 2, AUDIO_VOLUME_DEFAULT);
    if (dir != AUDIO_DIR_PLAYBACK && dir != AUDIO_DIR_CAPTURE) return RMI_ERR_INVAL;
    if (value < 0) value = 0;
    if (value > AUDIO_VOLUME_MAX) value = AUDIO_VOLUME_MAX;
    return c->set_volume(dev, (uint8_t)dir, (uint8_t)value) ? RMI_ERR_IO : ret_int(ret, cap, 0);
}

static int afn_mute(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    struct audio_core_driver *c = core();
    if (!c || !c->get_mute) return RMI_ERR_NOIMPL;
    int dev = dev_index(arg_int(a, n, 0, -1));
    int dir = (int)arg_int(a, n, 1, AUDIO_DIR_PLAYBACK);
    if (dir != AUDIO_DIR_PLAYBACK && dir != AUDIO_DIR_CAPTURE) return RMI_ERR_INVAL;
    int v = c->get_mute(dev, (uint8_t)dir);
    return v < 0 ? RMI_ERR_IO : ret_int(ret, cap, v ? 1 : 0);
}

static int afn_set_mute(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    struct audio_core_driver *c = core();
    if (!c || !c->set_mute) return RMI_ERR_NOIMPL;
    int dev = dev_index(arg_int(a, n, 0, -1));
    int dir = (int)arg_int(a, n, 1, AUDIO_DIR_PLAYBACK);
    int value = (int)arg_int(a, n, 2, 1);
    if (dir != AUDIO_DIR_PLAYBACK && dir != AUDIO_DIR_CAPTURE) return RMI_ERR_INVAL;
    return c->set_mute(dev, (uint8_t)dir, value != 0) ? RMI_ERR_IO : ret_int(ret, cap, 0);
}

static int afn_tone(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    int dev = dev_index(arg_int(a, n, 0, -1));
    uint32_t freq = (uint32_t)arg_int(a, n, 1, 440);
    uint32_t ms = (uint32_t)arg_int(a, n, 2, 200);
    uint8_t amp = (uint8_t)arg_int(a, n, 3, 60);
    if (freq < 20 || freq > 20000 || ms == 0 || ms > 60000 || amp > 100) return RMI_ERR_INVAL;
    int r = audio_generate_tone(dev, freq, ms, amp);
    return r ? RMI_ERR_IO : ret_int(ret, cap, 0);
}

static int afn_route_add(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    int dev = (int)arg_int(a, n, 0, -1);
    if (dev < 0 || dev >= audio_get_device_count()) return RMI_ERR_INVAL;
    return audio_route_add_device(dev) ? RMI_ERR_IO : ret_int(ret, cap, 0);
}

static int afn_route_remove(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    int dev = (int)arg_int(a, n, 0, -1);
    if (dev < 0) return RMI_ERR_INVAL;
    return audio_route_remove_device(dev) ? RMI_ERR_IO : ret_int(ret, cap, 0);
}

static int afn_route_reset(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    (void)a;
    (void)n;
    audio_route_reset();
    return ret_int(ret, cap, 0);
}

static int afn_set_output_mode(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    int dev = dev_index(arg_int(a, n, 0, -1));
    int mode = (int)arg_int(a, n, 1, AUDIO_OUT_MODE_AUTO);
    return audio_set_output_mode(dev, mode) ? RMI_ERR_IO : ret_int(ret, cap, 0);
}

/* Managed default playback: exclusive, process-owned stream with an opaque
 * token. The resolved device is pinned for writes/close, rather than looking
 * up -1 separately for each operation. A route change returns AGAIN so the
 * caller can reopen without writing into somebody else's new device. */
static unsigned pcm_gate;
static uint64_t pcm_sequence;
static struct {
    int owner, dev;
    uint32_t generation, frame_bytes;
    uint64_t token;
} pcm;
static int pcm_try(void) { return !__atomic_exchange_n(&pcm_gate,1,__ATOMIC_ACQUIRE); }
static void pcm_leave(void) { __atomic_store_n(&pcm_gate,0,__ATOMIC_RELEASE); }
static int pcm_pid(void) { struct process *p=rmi_caller(); return p?p->pid:0; }
static uint32_t pcm_generation(int dev) {
    return audio_device_generation(dev);
}
static int pcm_default(void) {
    int dev=dev_index(-1);
    struct audio_device *d=audio_get_device(dev);
    return d&&d->has_direction[AUDIO_DIR_PLAYBACK]?dev:-1;
}
static void pcm_drop_locked(void) {
    struct audio_core_driver *c=core();
    if(pcm.token&&c&&c->close&&pcm_generation(pcm.dev)==pcm.generation&&audio_get_device(pcm.dev))
        c->close(pcm.dev,AUDIO_DIR_PLAYBACK);
    memset(&pcm,0,sizeof(pcm));
}
void rmi_space_audio_on_exit(struct process *p) {
    if(!p)return;
    while(!pcm_try())scheduler_yield();
    if(pcm.token&&pcm.owner==p->pid)pcm_drop_locked();
    pcm_leave();
}
static int afn_pcm_open(void *ctx,const rmi_value_t *a,int n,rmi_value_t *ret,int cap) {
    (void)ctx;int pid=pcm_pid();
    if(pid<=0)return RMI_ERR_ACCESS;
    if(n!=3||!a||a[0].type!=RMI_INT||a[0].u.i!=-1||a[1].type!=RMI_INT||a[2].type!=RMI_INT||
       a[1].u.i<AUDIO_RATE_MIN||a[1].u.i>AUDIO_RATE_MAX||a[2].u.i<1||a[2].u.i>AUDIO_MAX_CHANNELS)return RMI_ERR_INVAL;
    if(cap<2)return RMI_ERR_TOOBIG;
    if(!pcm_try())return RMI_ERR_BUSY;
    int r=RMI_ERR_IO,dev=pcm_default();
    struct audio_core_driver *c=core();
    if(pcm.token)r=RMI_ERR_BUSY;
    else if(dev<0)r=RMI_ERR_NOENT;
    else if(!c||!c->open||!c->start||!c->close||!c->write)r=RMI_ERR_NOIMPL;
    else if(pcm_sequence>=0x7fffffffffffffffULL)r=RMI_ERR_NOSPACE;
    else {
        uint32_t generation=pcm_generation(dev);
        struct audio_format fmt={.sample_rate=(uint32_t)a[1].u.i,.channels=(uint8_t)a[2].u.i,
                                 .bits_per_sample=16,.format=AUDIO_FMT_S16_LE};
        int e=c->open(dev,AUDIO_DIR_PLAYBACK,&fmt);
        if(e==AUDIO_ERR_BUSY)r=RMI_ERR_BUSY;
        else if(e==AUDIO_OK) {
            pcm.owner=pid;pcm.dev=dev;pcm.generation=generation;
            pcm.frame_bytes=(uint32_t)fmt.channels*2u;pcm.token=++pcm_sequence;
            if(pcm_default()!=dev||pcm_generation(dev)!=generation)r=RMI_ERR_AGAIN;
            else if(!c->start(dev,AUDIO_DIR_PLAYBACK)) {
                ret_int(ret,1,pcm.token);ret_int(ret+1,1,dev);r=2;
            }
            if(r!=2)pcm_drop_locked();
        }
    }
    pcm_leave();return r;
}
static int afn_pcm_write(void *ctx,const rmi_value_t *a,int n,rmi_value_t *ret,int cap) {
    (void)ctx;int pid=pcm_pid();
    if(pid<=0)return RMI_ERR_ACCESS;
    if(n!=2||!a||a[0].type!=RMI_INT||a[0].u.i<=0||a[1].type!=RMI_BYTES||
       !a[1].u.b.data||!a[1].u.b.len||a[1].u.b.len>AUDIO_RING_SIZE)return RMI_ERR_INVAL;
    if(cap<1)return RMI_ERR_TOOBIG;
    if(!pcm_try())return RMI_ERR_BUSY;
    int r=RMI_ERR_ACCESS;
    if(pcm.token==(uint64_t)a[0].u.i&&pcm.owner==pid) {
        if(pcm_default()!=pcm.dev||pcm_generation(pcm.dev)!=pcm.generation)r=RMI_ERR_AGAIN;
        else if(a[1].u.b.len%pcm.frame_bytes)r=RMI_ERR_INVAL;
        else {
            int k=core()->write(pcm.dev,a[1].u.b.data,a[1].u.b.len);
            r=k<0?RMI_ERR_IO:ret_int(ret,cap,k);
        }
    }
    pcm_leave();return r;
}
static int afn_pcm_close(void *ctx,const rmi_value_t *a,int n,rmi_value_t *ret,int cap) {
    (void)ctx;int pid=pcm_pid();
    if(pid<=0)return RMI_ERR_ACCESS;
    if(n!=1||!a||a[0].type!=RMI_INT||a[0].u.i<=0)return RMI_ERR_INVAL;
    if(cap<1)return RMI_ERR_TOOBIG;
    if(!pcm_try())return RMI_ERR_BUSY;
    int r=RMI_ERR_ACCESS;
    if(pcm.token==(uint64_t)a[0].u.i&&pcm.owner==pid) {pcm_drop_locked();r=ret_int(ret,cap,0);}
    pcm_leave();return r;
}
/* Legacy playback calls are serialized with the managed lease and cannot
 * manipulate its stream. Keep legacy capture and unleased devices intact. */
static int pcm_legacy_enter(int dev,int dir) {
    if(!pcm_try())return RMI_ERR_BUSY;
    if(dir==AUDIO_DIR_PLAYBACK&&pcm.token&&pcm.dev==dev){pcm_leave();return RMI_ERR_BUSY;}
    return RMI_OK;
}
static int afn_open(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    struct audio_core_driver *c = core();
    if (!c || !c->open) return RMI_ERR_NOIMPL;
    int dev = dev_index(arg_int(a, n, 0, -1));
    int dir = (int)arg_int(a, n, 1, AUDIO_DIR_PLAYBACK);
    struct audio_format fmt;
    memset(&fmt, 0, sizeof(fmt));
    fmt.sample_rate = (uint32_t)arg_int(a, n, 2, AUDIO_DEFAULT_RATE);
    fmt.channels = (uint8_t)arg_int(a, n, 3, AUDIO_DEFAULT_CHANNELS);
    fmt.bits_per_sample = 16;
    fmt.format = AUDIO_FMT_S16_LE;
    if (dir != AUDIO_DIR_PLAYBACK && dir != AUDIO_DIR_CAPTURE) return RMI_ERR_INVAL;
    if (fmt.sample_rate < AUDIO_RATE_MIN || fmt.sample_rate > AUDIO_RATE_MAX) return RMI_ERR_INVAL;
    if (!fmt.channels || fmt.channels > AUDIO_MAX_CHANNELS) return RMI_ERR_INVAL;
    int gate=pcm_legacy_enter(dev,dir);if(gate)return gate;
    int e=c->open(dev,(uint8_t)dir,&fmt);pcm_leave();
    return e?RMI_ERR_IO:ret_int(ret,cap,0);
}

static int afn_write(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    struct audio_core_driver *c = core();
    if (!c || !c->write) return RMI_ERR_NOIMPL;
    int dev = dev_index(arg_int(a, n, 0, -1));
    if (n < 2 || a[1].type != RMI_BYTES || !a[1].u.b.len) return RMI_ERR_INVAL;
    int gate=pcm_legacy_enter(dev,AUDIO_DIR_PLAYBACK);if(gate)return gate;
    int r = c->write(dev, a[1].u.b.data, a[1].u.b.len);pcm_leave();
    return r < 0 ? RMI_ERR_IO : ret_int(ret, cap, r);
}

static int afn_start(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    struct audio_core_driver *c = core();
    if (!c || !c->start) return RMI_ERR_NOIMPL;
    int dev = dev_index(arg_int(a, n, 0, -1));
    int dir = (int)arg_int(a, n, 1, AUDIO_DIR_PLAYBACK);
    if(dir!=AUDIO_DIR_PLAYBACK&&dir!=AUDIO_DIR_CAPTURE)return RMI_ERR_INVAL;
    int gate=pcm_legacy_enter(dev,dir);if(gate)return gate;
    int e=c->start(dev,(uint8_t)dir);pcm_leave();
    return e?RMI_ERR_IO:ret_int(ret,cap,0);
}

static int afn_stop(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    struct audio_core_driver *c = core();
    if (!c || !c->stop) return RMI_ERR_NOIMPL;
    int dev = dev_index(arg_int(a, n, 0, -1));
    int dir = (int)arg_int(a, n, 1, AUDIO_DIR_PLAYBACK);
    if(dir!=AUDIO_DIR_PLAYBACK&&dir!=AUDIO_DIR_CAPTURE)return RMI_ERR_INVAL;
    int gate=pcm_legacy_enter(dev,dir);if(gate)return gate;
    int e=c->stop(dev,(uint8_t)dir);pcm_leave();
    return e?RMI_ERR_IO:ret_int(ret,cap,0);
}

static int afn_drain(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    struct audio_core_driver *c = core();
    if (!c || !c->drain) return RMI_ERR_NOIMPL;
    int dev = dev_index(arg_int(a, n, 0, -1));
    uint32_t timeout = (uint32_t)arg_int(a, n, 1, 1000);
    int gate=pcm_legacy_enter(dev,AUDIO_DIR_PLAYBACK);if(gate)return gate;
    int e=c->drain(dev,timeout);pcm_leave();
    return e?RMI_ERR_IO:ret_int(ret,cap,0);
}

static rmi_space_t self_space(void) {
    return rmi_import(RMI_NAMED, "audio");
}

static void audio_listener(int added, struct audio_device *dev) {
    rmi_space_t sp = self_space();
    if (!sp || !dev) return;
    rmi_value_t v[3];
    memset(v, 0, sizeof(v));
    v[0].type = RMI_INT;
    v[0].u.i = dev->index;
    v[1].type = RMI_INT;
    v[1].u.i = dev->type;
    v[2].type = RMI_STR;
    v[2].u.s = dev->name;
    rmi_publish_kernel(sp, added ? "device_added" : "device_removed", v, 3);
}

void rmi_space_audio_init(void) {
    audio_add_device_listener(audio_listener);
}

static const struct rmi_sym_def audio_syms[] = {
    RMI_VAR_GETTER("device_count", RMI_INT, RMI_ACCESS_PUBLIC_READ, aget_count, NULL),
    RMI_VAR_GETTER("default_device", RMI_INT, RMI_ACCESS_PUBLIC_READ, aget_default, NULL),
    RMI_VAR_GETTER("route_mask", RMI_INT, RMI_ACCESS_PUBLIC_READ, aget_route_mask, NULL),
    RMI_FUNC_DEF("devices", RMI_ACCESS_PUBLIC_READ, afn_devices, NULL, "() -> str"),
    RMI_FUNC_DEF("device", RMI_ACCESS_PUBLIC_READ, afn_device, NULL, "(index:int) -> str"),
    RMI_FUNC_DEF("volume", RMI_ACCESS_PUBLIC_READ, afn_volume, NULL, "(dev:int, dir:int) -> int"),
    RMI_FUNC_DEF("set_volume", RMI_ACCESS_PUBLIC_RW, afn_set_volume, NULL, "(dev:int, dir:int, value:int) -> int"),
    RMI_FUNC_DEF("mute", RMI_ACCESS_PUBLIC_READ, afn_mute, NULL, "(dev:int, dir:int) -> int"),
    RMI_FUNC_DEF("set_mute", RMI_ACCESS_PUBLIC_RW, afn_set_mute, NULL, "(dev:int, dir:int, value:int) -> int"),
    RMI_FUNC_DEF("tone", RMI_ACCESS_PUBLIC_RW, afn_tone, NULL, "(dev:int, freq:int, ms:int, amp:int) -> int"),
    RMI_FUNC_DEF("route_add", RMI_ACCESS_PUBLIC_RW, afn_route_add, NULL, "(dev:int) -> int"),
    RMI_FUNC_DEF("route_remove", RMI_ACCESS_PUBLIC_RW, afn_route_remove, NULL, "(dev:int) -> int"),
    RMI_FUNC_DEF("route_reset", RMI_ACCESS_PUBLIC_RW, afn_route_reset, NULL, "() -> int"),
    RMI_FUNC_DEF("set_output_mode", RMI_ACCESS_PUBLIC_RW, afn_set_output_mode, NULL, "(dev:int, mode:int) -> int"),
    RMI_FUNC_DEF("pcm_open",RMI_ACCESS_PUBLIC_RW,afn_pcm_open,NULL,"(dev:int, rate:int, channels:int) -> (token:int, device:int)"),
    RMI_FUNC_DEF("pcm_write",RMI_ACCESS_PUBLIC_RW,afn_pcm_write,NULL,"(token:int, data:bytes) -> int"),
    RMI_FUNC_DEF("pcm_close",RMI_ACCESS_PUBLIC_RW,afn_pcm_close,NULL,"(token:int) -> int"),
    RMI_FUNC_DEF("open", RMI_ACCESS_PUBLIC_RW, afn_open, NULL, "(dev:int, dir:int, rate:int, channels:int) -> int"),
    RMI_FUNC_DEF("write", RMI_ACCESS_PUBLIC_RW, afn_write, NULL, "(dev:int, data:bytes) -> int"),
    RMI_FUNC_DEF("start", RMI_ACCESS_PUBLIC_RW, afn_start, NULL, "(dev:int, dir:int) -> int"),
    RMI_FUNC_DEF("stop", RMI_ACCESS_PUBLIC_RW, afn_stop, NULL, "(dev:int, dir:int) -> int"),
    RMI_FUNC_DEF("drain", RMI_ACCESS_PUBLIC_RW, afn_drain, NULL, "(dev:int, timeout:int) -> int"),
    RMI_EVENT_DEF("device_added", "(index:int, type:int, name:str)"),
    RMI_EVENT_DEF("device_removed", "(index:int, type:int, name:str)"),
    RMI_SYM_LAST,
};

RMI_SPACE_REGISTER(audio, "audio devices, routing and playback", RMI_ACCESS_PUBLIC_READ, audio_syms);
