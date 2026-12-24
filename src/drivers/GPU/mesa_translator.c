// SPDX-License-Identifier: MIT
// Copyright (c) 2026 korbolajnennikolaj

#include "drivers/GPU/mesa.h"
#include "drivers/GPU/mesa_sigs.h"
#include "drivers/GPU/mesa_vk_pack.h"
#include "drivers/GPU/mesa_gl_defs.h"
#include "drivers/GPU/gpu_core.h"

int gpu_slot_publish(int dev_idx, uint32_t seq, uint32_t status);
struct gpu_ring_slot *gpu_slot_by_seq(int dev_idx, uint32_t seq);

#include "components/logger.h"
#include "components/Memory/heap.h"
#include "drivers/Timer/timer.h"
#include "drivers/Timer/tsc_driver.h"
#include "kernel/proc/linux_abi.h"
#include "kernel/proc/process.h"
#include "kernel/proc/syscall.h"
#include "kernel/proc/vfs.h"
#include "kernel/scheduler/scheduler.h"
#include "drivers/GPU/gpu_completion.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define MESA_VK_MAP_MAX 64
#define MESA_VK_DEPTH 6
#define MESA_BLOB_MAX (52 * 1024)
#define MESA_FIX_MAX 512
#define MESA_OUT_MAX 192
#define MESA_OUT_AREA_MAX 4096
#define MESA_FMASK_ARGS 16
#define MESA_BLOB_ALIGN 16

struct mesa_outslot {
    uint16_t cmd_index;
    uint16_t result_off;
    uint8_t has_ret;
    uint8_t nout;
    uint16_t out_len[2];
    uint16_t out_at[2];
};

struct mesa_frame {
    bool used;
    bool ready;
    bool sent;
    uint32_t direct_epoch;
    uint32_t seq;
    uint32_t slot_seq;
    int dev_idx;
    uint32_t api;
    uint32_t first_cmd;
    uint32_t cmd_count;
    uint16_t nout_total;
    uint16_t out_len[MESA_OUT_MAX];
    struct mesa_outslot slots[MESA_MAX_CALLS];
    uint8_t *data;
    uint32_t len;
};

static struct mesa_frame mesa_frames[MESA_MAX_FRAMES];
static spinlock_t mesa_lock = SPINLOCK_INIT;

static uint8_t *mesa_pix;
static volatile uint32_t mesa_pix_seq_v;
static volatile uint32_t mesa_pix_len_v;
static volatile uint32_t mesa_pix_done;

static volatile int mesa_host_pid;
static struct process *mesa_host_proc;
static spinlock_t mesa_host_proc_lock = SPINLOCK_INIT;
static volatile int mesa_host_starting;
static volatile bool mesa_attached;
static volatile bool mesa_boot_done;
static int mesa_walk_trace;

static volatile bool mesa_failed_v;
static volatile int mesa_prime_sel = MESA_PRIME_AUTO;
/* Low word is the resolved PRIME slot (0 == LLVM); high word is the
 * selection generation. Publish only a fully resolved route, in one store. */
static uint64_t mesa_prime_state;
/* Policy mutation and publication share mesa_host_proc_lock. Resolve outside
 * the spinlock: enumeration may sleep. A stale policy calculation is discarded. */
static uint64_t mesa_policy_revision, mesa_policy_applied, mesa_policy_reprobe;
static volatile uint32_t mesa_host_gen;
static uint64_t mesa_host_serial,mesa_host_policy_revision;
static bool mesa_host_retiring;

static uint64_t mesa_prime_snapshot(void) {
    return __atomic_load_n(&mesa_prime_state, __ATOMIC_ACQUIRE);
}
static int mesa_prime_snapshot_card(uint64_t state) { return (int)(uint32_t)state; }
static uint32_t mesa_prime_snapshot_gen(uint64_t state) { return (uint32_t)(state >> 32); }
/* Caller holds mesa_host_proc_lock. Never publish an intermediate candidate. */
static uint64_t mesa_prime_publish_locked(int resolved, bool force_generation) {
    uint64_t state=mesa_prime_snapshot();
    if (force_generation || mesa_prime_snapshot_card(state)!=resolved) {
        state=((uint64_t)(mesa_prime_snapshot_gen(state)+1u)<<32)|(uint32_t)resolved;
        __atomic_store_n(&mesa_prime_state,state,__ATOMIC_RELEASE);
    }
    return state;
}
static volatile int mesa_prime_boot_fails;
static int mesa_rejected_card;
/* Called under the host/policy lock. A stale launch is not a failure of the
 * newly requested policy, even if it happens to select the same card. */
static int mesa_prime_note_exit_locked(int card, uint32_t gen, uint64_t revision, bool booted) {
    uint64_t selected=mesa_prime_snapshot();
    int fails=0;
    if (mesa_prime_snapshot_card(selected)==card && mesa_prime_snapshot_gen(selected)==gen &&
        mesa_policy_revision==mesa_policy_applied && mesa_policy_revision==revision) {
        if (!booted && card>0) {
            fails=++mesa_prime_boot_fails;
            if (fails>=2) {
                mesa_rejected_card=card;
                ++mesa_policy_revision;
                mesa_prime_publish_locked(MESA_PRIME_LLVM,false);
                mesa_policy_applied=mesa_policy_revision;
                mesa_prime_boot_fails=0;
            }
        } else if (booted) mesa_prime_boot_fails=0;
    }
    return fails;
}
static volatile uint32_t mesa_epoch;
static char mesa_env[MESA_HOST_ENV_MAX];
static struct mesa_host_info mesa_info_v;
static uint32_t mesa_frame_seq;
static uint32_t mesa_next_frame_seq(void) {
    uint32_t seq;
    do seq = __atomic_add_fetch(&mesa_frame_seq, 1, __ATOMIC_RELAXED); while (!seq);
    return seq;
}
static volatile int mesa_host_card;
static char mesa_host_drm_node[16],mesa_host_driver[24];
static int host_pinned;
static uint64_t mesa_boot_rets[MESA_MAX_CALLS];
static volatile uint32_t mesa_boot_nrets;

static struct {
    volatile int busy;
    volatile int done;
    uint32_t seq, epoch;
    uint32_t status;
    uint32_t nrets;
    uint64_t rets[MESA_MAX_CALLS];
    uint32_t outs_len;
    uint8_t outs[MESA_DC_OUTS_MAX];
} mesa_dcr;

/* A reply may still arrive after a timed-out caller gives up its slot. Protect
 * checking its identity and publishing the entire payload as one operation. */
static spinlock_t mesa_dcr_lock = SPINLOCK_INIT;

static void mesa_dcr_begin(uint32_t seq, uint32_t epoch) {
    uint64_t flags = spin_lock_irqsave(&mesa_dcr_lock);
    mesa_dcr.seq = seq;
    mesa_dcr.epoch = epoch;
    mesa_dcr.status = mesa_dcr.nrets = mesa_dcr.outs_len = 0;
    __atomic_store_n(&mesa_dcr.done, 0, __ATOMIC_RELEASE);
    spin_unlock_irqrestore(&mesa_dcr_lock, flags);
}

static bool mesa_dcr_publish(uint32_t seq, uint32_t epoch, uint32_t status,
                             const void *rets, uint32_t n, const void *outs, uint32_t len) {
    uint64_t flags = spin_lock_irqsave(&mesa_dcr_lock);
    /* seq == 0 is reserved for the dead host's epoch-wide failure. */
    bool active = mesa_dcr.seq && (!seq || seq == mesa_dcr.seq) &&
                  epoch == mesa_dcr.epoch && !mesa_dcr.done;
    if (active) {
        if (n > MESA_MAX_CALLS) n = MESA_MAX_CALLS;
        if (len > MESA_DC_OUTS_MAX) len = MESA_DC_OUTS_MAX;
        if (n) memcpy(mesa_dcr.rets, rets, (size_t)n * 8);
        if (len) memcpy(mesa_dcr.outs, outs, len);
        mesa_dcr.nrets = n;
        mesa_dcr.outs_len = len;
        mesa_dcr.status = status;
        __atomic_store_n(&mesa_dcr.done, 1, __ATOMIC_RELEASE);
    }
    spin_unlock_irqrestore(&mesa_dcr_lock, flags);
    if (active) scheduler_wake_all((void *)&mesa_dcr.done);
    return active;
}

static int mesa_dcr_finish(uint32_t seq, int wait_result, uint64_t *rets, int max_rets,
                           void *outs, uint32_t outs_cap) {
    int r = GPU_ERR_TIMEOUT;
    uint64_t flags = spin_lock_irqsave(&mesa_dcr_lock);
    if (seq == mesa_dcr.seq) {
        if (!wait_result && mesa_dcr.done) {
            if (rets && max_rets > 0) {
                int n = (int)mesa_dcr.nrets < max_rets ? (int)mesa_dcr.nrets : max_rets;
                memcpy(rets, mesa_dcr.rets, (size_t)n * 8);
                if (n < max_rets) memset(rets + n, 0, (size_t)(max_rets - n) * 8);
            }
            if (outs && outs_cap) {
                uint32_t n = mesa_dcr.outs_len < outs_cap ? mesa_dcr.outs_len : outs_cap;
                memcpy(outs, mesa_dcr.outs, n);
            }
            r = mesa_dcr.status ? GPU_ERR_STATE : GPU_OK;
        }
        mesa_dcr.seq = 0;
    }
    spin_unlock_irqrestore(&mesa_dcr_lock, flags);
    return r;
}


struct mesa_build {
    struct mesa_call calls[MESA_MAX_CALLS];
    struct mesa_call *cur;
    uint16_t calls_n;
    struct mesa_fixup fix[MESA_FIX_MAX];
    uint16_t fix_n;
    struct mesa_out outs[MESA_OUT_MAX];
    uint16_t out_n;
    uint8_t blob[MESA_BLOB_MAX];
    uint32_t blob_len;
    struct mesa_outslot *slots;
    bool overflow;
};

static uint32_t mb_align(struct mesa_build *b, uint32_t a) {
    uint32_t pad = (a - (b->blob_len % a)) % a;
    if (pad > MESA_BLOB_MAX - b->blob_len) {
        b->overflow = true;
        return 0;
    }
    memset(b->blob + b->blob_len, 0, pad);
    b->blob_len += pad;
    return b->blob_len;
}

static uint32_t mb_put(struct mesa_build *b, const void *data, uint32_t n) {
    if (n > MESA_BLOB_MAX - b->blob_len) {
        b->overflow = true;
        return 0;
    }
    uint32_t off = b->blob_len;
    if (data)
        memcpy(b->blob + off, data, n);
    else
        memset(b->blob + off, 0, n);
    b->blob_len += n;
    return off;
}

static uint32_t mb_blob8(struct mesa_build *b, const void *data, uint32_t n) {
    mb_align(b, 8);
    return mb_put(b, data, n);
}

static struct mesa_call *mb_call(struct mesa_build *b) {
    if (b->calls_n >= MESA_MAX_CALLS) {
        b->overflow = true;
        return NULL;
    }
    struct mesa_call *c = &b->calls[b->calls_n++];
    memset(c, 0, sizeof(*c));
    c->kind = MESA_CALL_FN;
    b->cur = c;
    return c;
}

static bool mb_fix(struct mesa_build *b, uint32_t where, uint32_t target, uint8_t kind) {
    if (b->fix_n >= MESA_FIX_MAX) {
        b->overflow = true;
        return false;
    }
    struct mesa_fixup *f = &b->fix[b->fix_n++];
    f->where = where;
    f->target = (target & 0x7FFFFFFFu) | ((uint32_t)(kind & 1) << 31);
    return true;
}

static uint16_t mb_out(struct mesa_build *b, uint32_t off, uint32_t len, uint16_t track) {
    if (b->out_n >= MESA_OUT_MAX) {
        b->overflow = true;
        return 0;
    }
    struct mesa_out *o = &b->outs[b->out_n];
    o->off = off;
    o->len = len;
    o->track = track;
    o->rsv = 0;
    if (b->cur) b->cur->nout++;
    return b->out_n++;
}

static bool mesa_frame_alloc(struct mesa_frame **out) {
    for (int i = 0; i < MESA_MAX_FRAMES; i++) {
        if (mesa_frames[i].used) continue;
        if (!mesa_frames[i].data) {
            mesa_frames[i].data = kmalloc(MESA_FRAME_MAX);
            if (!mesa_frames[i].data) return false;
        }
        uint8_t *data = mesa_frames[i].data;
        memset(&mesa_frames[i], 0, sizeof(mesa_frames[i]));
        mesa_frames[i].used = true;
        mesa_frames[i].data = data;
        *out = &mesa_frames[i];
        return true;
    }
    return false;
}

static void mesa_frame_free(struct mesa_frame *f) {
    f->ready = false;
    f->used = false;
}

static void mesa_frame_publish(struct mesa_frame *f) {
    uint64_t flags = spin_lock_irqsave(&mesa_lock);
    f->ready = true;
    spin_unlock_irqrestore(&mesa_lock, flags);
    vfs_poll_wake();
}

static bool mesa_compile_gl(struct mesa_build *b, uint16_t cmd_index, gpu_cmd_rec *rec,
                            const uint8_t *payload, uint32_t payload_len, uint16_t result_cap) {
    const struct mesa_gl_sig *sig = &mesa_gl_sigs[rec->opcode - GPU_CMD_GL_FIRST];
    if (rec->opcode == GPU_CMD_MESA_PIX) {
        struct mesa_call *c = mb_call(b);
        if (!c) return false;
        c->kind = MESA_CALL_PIX;
        c->argc = 1;
        c->args[0] = rec->args[0];
        b->slots[cmd_index].cmd_index = cmd_index;
        b->slots[cmd_index].result_off = 0;
        return true;
    }
    if (rec->opcode == GPU_CMD_MESA_TRACK_PIX) {
        struct mesa_call *c = mb_call(b);
        if (!c) return false;
        c->kind = MESA_CALL_TRACK_PIX;
        c->argc = 3;
        c->args[0] = rec->args[0];
        c->args[1] = rec->args[1];
        c->args[2] = rec->args[2];
        b->slots[cmd_index].cmd_index = cmd_index;
        b->slots[cmd_index].result_off = 0;
        return true;
    }
    if (rec->opcode == GPU_CMD_MESA_TRACK_POKE) {
        struct mesa_call *c = mb_call(b);
        if (!c) return false;
        uint32_t data_len = rec->payload_len;
        uint32_t blob_at = data_len ? mb_blob8(b, payload, data_len) : 0;
        c->kind = MESA_CALL_TRACK_POKE;
        c->argc = 4;
        c->args[0] = rec->args[0];
        c->args[1] = rec->args[1];
        c->args[2] = rec->args[2];
        c->args[3] = blob_at;
        c->fmask |= MESA_ACLS_PTR << 6;
        b->slots[cmd_index].cmd_index = cmd_index;
        b->slots[cmd_index].result_off = 0;
        return true;
    }
    if (!sig->name || sig->argc > MESA_FMASK_ARGS) return false;

    uint32_t n_extra = sig->argc > 6 ? (uint32_t)sig->argc - 6 : 0;
    uint32_t data_off = 8 * n_extra;
    if (data_off > payload_len) return false;

    uint32_t name_off = mb_put(b, sig->name, (uint32_t)strlen(sig->name) + 1);
    uint32_t blob_payload = 0;
    if (payload_len > data_off)
        blob_payload = mb_blob8(b, payload + data_off, payload_len - data_off);
    else
        blob_payload = mb_align(b, 8);

    struct mesa_call *c = mb_call(b);
    if (!c) return false;
    c->name_off = name_off;
    c->argc = sig->argc;
    uint16_t fix0 = b->fix_n;

    struct mesa_outslot *os = &b->slots[cmd_index];
    os->cmd_index = cmd_index;
    os->result_off = rec->result_off;
    os->has_ret = sig->has_ret;
    os->nout = 0;

    /* Program reflection has four separate OUT pointers in GL. Allocate
     * those fields together in host-frame storage; no process pointer or
     * client-chosen offset is ever forwarded to the driver. */
    if (sig->out_kind == M_OUT_ATTACHED_SHADERS) {
        uint64_t count=rec->args[1];
        if(sig->argc!=4 || count>1019 || result_cap!=GPU_RESULT_HDR+4+4*count)return false;
        uint32_t bytes=4+4*(uint32_t)count;
        mb_align(b,4);
        uint32_t base=mb_put(b,NULL,bytes);if(b->overflow)return false;
        c->args[0]=rec->args[0];c->args[1]=count;c->args[2]=base;
        c->args[3]=count?base+4:0xFFFE;
        c->fmask|=(uint32_t)MESA_ACLS_PTR<<4|(uint32_t)MESA_ACLS_PTR<<6;
        os->out_len[0]=(uint16_t)bytes;os->out_at[0]=mb_out(b,base,bytes,0);os->nout=1;
        return !b->overflow;
    }
    if (sig->out_kind == M_OUT_ACTIVE_DECL) {
        uint64_t capacity = rec->args[2];
        if (sig->argc != 7 || capacity > 4064 ||
            result_cap != GPU_RESULT_HDR + 12 + capacity) return false;
        uint32_t total = 12 + (uint32_t)capacity;
        mb_align(b, 4);
        uint32_t base = mb_put(b, NULL, total);
        if (b->overflow) return false;
        for (int i = 0; i < 3; ++i) c->args[i] = rec->args[i];
        for (int i = 3; i < 7; ++i) {
            c->args[i] = (i == 6 && !capacity) ? 0xFFFE : base + 4*(i - 3);
            c->fmask |= (uint32_t)MESA_ACLS_PTR << (2*i);
        }
        os->out_len[0] = (uint16_t)total;
        os->out_at[0] = mb_out(b, base, total, 0);
        os->nout = 1;
        return !b->overflow;
    }

    for (int i = 0; i < sig->argc; i++) {
        uint64_t val = i < 6 ? rec->args[i] : 0;
        if (i >= 6) {
            uint32_t head_off = 8 * (uint32_t)(i - 6);
            if (head_off + 8 > payload_len) return false;
            memcpy(&val, payload + head_off, 8);
        }
        if (sig->types[i] == M_T_P) {
            if (val == 0xFFFF || val == 0xFFFE) {
                c->args[i] = val;
            } else {
                if (i != sig->out_arg && i != sig->out2_arg && val >= payload_len - data_off)
                    return false;
                if (val > 0xFFFD) return false;
                c->args[i] = blob_payload + (uint32_t)val;
            }
            c->fmask |= MESA_ACLS_PTR << (2 * i);
        } else {
            c->args[i] = val;
            c->fmask |= (uint32_t)sig->types[i] << (2 * i);
        }
    }

    if (sig->out_kind == M_OUT_SRCS) {
        uint32_t count = (uint32_t)(sig->out_len_arg < 6 ? rec->args[sig->out_len_arg] : 0);
        if (count > 512) return false;
        uint32_t array_off = (uint32_t)c->args[sig->out_arg];
        mb_fix(b, array_off, count, MESA_FIX_STROFF);
    } else if (sig->out_kind != M_OUT_NONE && sig->out_kind != M_OUT_CSTR && sig->out_arg != MESA_SIG_NONE) {
        uint64_t oval = c->args[sig->out_arg];
        if (oval == 0xFFFF || oval == 0xFFFE) {
        } else {
            uint32_t out_len = 0;
            if (sig->out_kind == M_OUT_EXACT) {
                uint64_t cnt = sig->out_len_arg != MESA_SIG_NONE ? rec->args[sig->out_len_arg] : 1;
                out_len = (uint32_t)(cnt * sig->out_mul);
                if (!out_len) out_len = sig->out_mul;
            } else {
                out_len = result_cap > GPU_RESULT_HDR ? result_cap - GPU_RESULT_HDR : 4;
            }
            if (out_len > MESA_OUT_AREA_MAX) {
                LOG_WARNING("mesa: %s wants a %u-byte result, the frame carries at most %u", sig->name, out_len,
                            MESA_OUT_AREA_MAX);
                return false;
            }
            mb_align(b, 8);
            uint32_t area = mb_put(b, NULL, out_len);
            c->args[sig->out_arg] = area;
            uint16_t at = mb_out(b, area, out_len, 0);
            if (os->nout < 2) {
                os->out_len[os->nout] = (uint16_t)out_len;
                os->out_at[os->nout] = at;
                os->nout++;
            }
            if (sig->out2_arg != MESA_SIG_NONE && sig->out2_mul) {
                mb_align(b, 8);
                uint32_t area2 = mb_put(b, NULL, sig->out2_mul);
                c->args[sig->out2_arg] = area2;
                uint16_t at2 = mb_out(b, area2, sig->out2_mul, 0);
                if (os->nout < 2) {
                    os->out_len[os->nout] = sig->out2_mul;
                    os->out_at[os->nout] = at2;
                    os->nout++;
                }
            }
        }
    } else if (sig->out_kind == M_OUT_CSTR) {
        mb_align(b, 8);
        uint32_t area = mb_put(b, NULL, 256);
        c->rsv = area | 0x80000000u;
        uint16_t at = mb_out(b, area, 256, 0);
        os->out_len[os->nout] = 255;
        os->out_at[os->nout] = at;
        os->nout++;
    }
    c->nfix = (uint16_t)(b->fix_n - fix0);
    if (0) {
        os->has_ret = 0;
    }
    return true;
}

static int mesa_vk_map_find(const uint8_t *payload, uint32_t payload_len, uint32_t nmap,
                            uint32_t data_off, uint32_t val) {
    for (uint32_t i = 0; i < nmap && i < MESA_VK_MAP_MAX; i++) {
        uint32_t p = 8 + i * 8;
        if (p + 8 > payload_len) break;
        uint32_t off;
        memcpy(&off, payload + p, 4);
        if (off == val) return (int)payload[p + 4] | ((int)payload[p + 5] << 8);
    }
    (void)data_off;
    return -1;
}

static bool mesa_vk_walk(struct mesa_build *b, const uint8_t *payload, uint32_t payload_len,
                         uint32_t nmap, uint32_t base, uint32_t struct_off, uint16_t id,
                         int depth) {
    if (depth > MESA_VK_DEPTH || id == 0 || id >= VK_S_COUNT) return true;
    uint32_t data_len = payload_len > 8 + nmap * 8 ? payload_len - (8 + nmap * 8) : 0;
    const struct mesa_vk_struct *st = &mesa_vk_structs[id];
    for (uint16_t i = 0; i < st->nfld; i++) {
        const struct mesa_vk_fld *f = &st->flds[i];
        if (f->kind == M_VF_SCALAR) continue;
        if (f->kind == M_VF_INLINE) {
            if (!mesa_vk_walk(b, payload, payload_len, nmap, base, struct_off + f->off,
                              f->strct, depth + 1))
                return false;
            continue;
        }
        uint32_t src = base + struct_off + f->off;
        if (src + 8 > b->blob_len) continue;
        uint64_t val = 0;
        memcpy(&val, b->blob + src, 8);
        if (!val || val > 0xFFFF) continue;
        if (val >= data_len) return false;
        mb_fix(b, base + struct_off + f->off, base + (uint32_t)val, MESA_FIX_BLOB);
        int sub = mesa_vk_map_find(payload, payload_len, nmap, 0, (uint32_t)val);
        if (sub == VKP_STRV) {
            for (uint32_t at = base + (uint32_t)val; at + 8 <= b->blob_len; at += 8) {
                uint64_t s = 0;
                memcpy(&s, b->blob + at, 8);
                if (!s || s > 0xFFFF) break;
                mb_fix(b, at, base + (uint32_t)s, MESA_FIX_BLOB);
            }
            continue;
        }
        uint32_t elem = (uint32_t)val;
        while (sub > 0) {
            if (!mesa_vk_walk(b, payload, payload_len, nmap, base, elem,
                              (uint16_t)sub, depth + 1))
                return false;
            uint32_t step = mesa_vk_structs[sub].size;
            if (step == 0 || step > 4096) break;
            uint32_t next = elem + step;
            if (next > 0xFFFF) break;
            int nsub = mesa_vk_map_find(payload, payload_len, nmap, 0, next);
            if (nsub != sub) break;
            elem = next;
        }
    }
    return true;
}

/* Graph v1 is a separate, validated ABI. The old raw and typed batch formats
 * retain their existing layouts and behavior. */
#include "../../../userspace/rmi/libc/include/rmi/vk_graph_wire.h"
static bool mesa_compile_vk_graph(struct mesa_build *b, uint16_t ci, gpu_cmd_rec *rec,
                                  const uint8_t *payload, uint32_t plen, uint16_t result_cap) {
    const char *name=gpu_cmd_name(GPU_API_VULKAN,rec->opcode);
    const struct vg_command *cmd=name?vg_command_find(name):NULL;
    struct vg_plan plan;
    if(!vg_validate(cmd,rec->args,rec->argc,payload,plen,&plan))return false;
    uint32_t data_len=plen-8;
    if(data_len+GPU_RESULT_HDR+(cmd->has_ret?8u:0u)>result_cap)return false;
    uint32_t name_off=mb_put(b,name,(uint32_t)strlen(name)+1);
    uint32_t base=mb_blob8(b,payload+8,data_len);
    struct mesa_call *c=mb_call(b);if(!c || b->overflow)return false;
    c->name_off=name_off;c->argc=cmd->argc;c->rsv=VG_GRAPH_FLAG;
    uint16_t f0=b->fix_n;
    for(unsigned i=0;i<cmd->argc;++i){
        uint64_t a=rec->args[i];
        if(cmd->a[i].kind==VG_SCALAR)c->args[i]=a;
        else{c->args[i]=a?base+(uint32_t)a:0xfffe;c->fmask|=MESA_ACLS_PTR<<(2*i);}
    }
    for(unsigned i=0;i<plan.nf;++i){const struct vg_fix *f=plan.f+i;
        if(!mb_fix(b,base+f->where,f->target?base+f->target:VG_NULL_FIX,MESA_FIX_BLOB))return false;
    }
    c->nfix=(uint16_t)(b->fix_n-f0);
    struct mesa_outslot *out=b->slots+ci;
    out->cmd_index=ci;out->result_off=rec->result_off;out->has_ret=cmd->has_ret;
    out->nout=1;out->out_len[0]=(uint16_t)data_len;out->out_at[0]=mb_out(b,base,data_len,0xffff);
    return !b->overflow;
}

static bool mesa_compile_vk(struct mesa_build *b, uint16_t cmd_index, gpu_cmd_rec *rec,
                            const uint8_t *payload, uint32_t payload_len, uint16_t result_cap) {
    if(payload_len>=8 && vg_get(payload,4)==VG_MAGIC)
        return mesa_compile_vk_graph(b,cmd_index,rec,payload,payload_len,result_cap);
    const struct mesa_vk_sig *sig = &mesa_vk_sigs[rec->opcode - GPU_CMD_VK_FIRST];
    if (!sig->argc || sig->argc > MESA_FMASK_ARGS) return false;


    uint32_t nmap = 0;
    if (payload_len >= 4) memcpy(&nmap, payload, 4);
    if (nmap > MESA_VK_MAP_MAX) return false;
    uint32_t data_off = 8 + nmap * 8;
    if (payload_len == 0) {
        data_off = 0;
    } else if (data_off > payload_len) {
        return false;
    }

    const char *fn = gpu_cmd_name(GPU_API_VULKAN, rec->opcode);
    if (!fn) return false;
    uint32_t name_off = mb_put(b, fn, (uint32_t)strlen(fn) + 1);
    uint32_t vk_data_base = 0;
    if (payload_len > data_off)
        vk_data_base = mb_blob8(b, payload + data_off, payload_len - data_off);
    else
        vk_data_base = mb_align(b, 8);

    struct mesa_call *c = mb_call(b);
    if (!c) return false;
    c->name_off = name_off;
    c->argc = sig->argc;
    uint16_t fix0 = b->fix_n;

    struct mesa_outslot *os = &b->slots[cmd_index];
    os->cmd_index = cmd_index;
    os->result_off = rec->result_off;
    os->has_ret = sig->has_ret;
    os->nout = 0;
    int count_area_arg = -1;
    uint32_t count_area = 0, typed_out_bytes = 0;
    if (rec->opcode == GPU_CMD_VK_WAIT_FOR_FENCES) {
        if (rec->argc != 5 || !rec->args[1] || rec->args[1] > GPU_BATCH_PAYLOAD / 8 ||
            rec->args[2] >= payload_len - data_off ||
            rec->args[1] * 8 > payload_len - data_off - rec->args[2] ||
            rec->args[3] > 1 || rec->args[4] > MESA_VK_FENCE_WAIT_MAX_NS) return false;
    }

    for (int i = 0; i < sig->argc && i < (int)(sizeof(sig->a) / sizeof(sig->a[0])); i++) {
        const struct mesa_vk_arg *a = &sig->a[i];
        uint64_t val = 0;
        if (i >= (int)rec->argc) {
            uint8_t bk = a->kind & 0xF;
            val = (bk == M_VA_SCALAR || bk == M_VA_HANDLE || bk == M_VA_POUT_STRUCT ||
                   bk == M_VA_POUT_HANDLE || bk == M_VA_PSCALAR_OUT)
                      ? 0
                      : 0xFFFE;
        } else {
            val = rec->args[i];
        }
        uint8_t base_kind = a->kind & 0xF;
        if (base_kind == M_VA_SCALAR) {
            c->args[i] = val;
            c->fmask |= (a->kind & 0x30) >> 4 << (2 * i);
        } else if (base_kind == M_VA_HANDLE) {
            c->args[i] = val;
        } else if (base_kind == M_VA_PSTRUCT || base_kind == M_VA_PSTRUCT_ARR ||
                   base_kind == M_VA_PSCALAR_IN || base_kind == M_VA_PSTR ||
                   base_kind == M_VA_POPEN) {
            if (val == 0xFFFE || val == 0xFFFF) {
                c->args[i] = val;
                c->fmask |= MESA_ACLS_PTR << (2 * i);
            } else {
            if (val > 0xFFFF) return false;
            if (val >= payload_len - data_off || payload_len <= data_off) return false;
            if (base_kind == M_VA_PSCALAR_IN && a->fixed_len) {
                uint64_t n = a->count_arg == MESA_SIG_NONE ? 1 : rec->args[a->count_arg];
                if (n > (payload_len - data_off - val) / a->fixed_len) return false;
            }
            c->args[i] = vk_data_base + (uint32_t)val;
            c->fmask |= MESA_ACLS_PTR << (2 * i);
            }
        } else if (base_kind == M_VA_POUT_HANDLE || base_kind == M_VA_POUT_STRUCT ||
                   base_kind == M_VA_PSCALAR_OUT) {
            if (val & MESA_VK_TYPED_OUT) {
                uint32_t off = (uint32_t)val;
                uint32_t len = (uint32_t)((val & ~MESA_VK_TYPED_OUT) >> 32);
                uint32_t elem = base_kind == M_VA_POUT_STRUCT && a->strct ? mesa_vk_structs[a->strct].size :
                                base_kind == M_VA_PSCALAR_OUT ? (a->fixed_len ? a->fixed_len : 4) : 8;
                uint32_t data_len = payload_len - data_off;
                if (!elem || len < elem || len > MESA_OUT_AREA_MAX || off > data_len || len > data_len - off ||
                    os->nout >= 2 || typed_out_bytes + len + GPU_RESULT_HDR + (sig->has_ret ? 8 : 0) > result_cap)
                    return false;
                uint64_t count = 1;
                if (base_kind != M_VA_PSCALAR_OUT && a->count_arg != MESA_SIG_NONE) {
                    if (a->count_arg >= i) return false;
                    count = rec->args[a->count_arg];
                } else if (base_kind != M_VA_PSCALAR_OUT && count_area_arg == i - 1 && count_area_arg >= 0) {
                    uint32_t n = 0;
                    memcpy(&n, b->blob + count_area, 4);
                    count = n;
                } else if (base_kind == M_VA_POUT_HANDLE && i == 2 &&
                           (rec->opcode == GPU_CMD_VK_ALLOCATE_COMMAND_BUFFERS || rec->opcode == GPU_CMD_VK_ALLOCATE_DESCRIPTOR_SETS)) {
                    uint64_t info = rec->args[1];
                    uint32_t n = 0;
                    if (info > data_len || data_len - info < 32) return false;
                    memcpy(&n, payload + data_off + (uint32_t)info + (rec->opcode == GPU_CMD_VK_ALLOCATE_COMMAND_BUFFERS ? 28 : 24), 4);
                    count = n;
                }
                if (count > MESA_OUT_AREA_MAX / elem || len != elem * (uint32_t)(count ? count : 1)) return false;
                mb_align(b, 8);
                uint32_t area = mb_put(b, payload + data_off + off, len);
                if (b->overflow) return false;
                if (base_kind == M_VA_POUT_STRUCT && a->strct) {
                    const struct mesa_vk_struct *st = &mesa_vk_structs[a->strct];
                    for (uint32_t at = 0; at < len; at += elem) {
                        for (uint16_t j = 0; j < st->nfld; ++j) {
                            const struct mesa_vk_fld *f = &st->flds[j];
                            if (f->kind == M_VF_PTR) {
                                uint64_t ptr = 0;
                                if ((uint32_t)f->off + 8 > elem) return false;
                                memcpy(&ptr, b->blob + area + at + f->off, 8);
                                if (ptr) return false;
                            }
                        }
                    }
                }
                c->args[i] = area;
                c->fmask |= MESA_ACLS_PTR << (2 * i);
                if (base_kind == M_VA_PSCALAR_OUT) { count_area_arg = i; count_area = area; }
                os->out_len[os->nout] = len;
                os->out_at[os->nout++] = mb_out(b, area, len, 0xFFFF);
                typed_out_bytes += len;
                continue;
            }
            if (val == 0xFFFE || val == 0xFFFF) {
                c->args[i] = val;
                c->fmask |= MESA_ACLS_PTR << (2 * i);
                continue;
            }
            uint32_t out_len = 8;
            uint32_t elem = 0;
            if (base_kind == M_VA_POUT_STRUCT && a->strct)
                out_len = elem = mesa_vk_structs[a->strct].size;
            else if (base_kind == M_VA_POUT_HANDLE && a->count_arg != MESA_SIG_NONE) {
                uint64_t cnt = a->count_arg < rec->argc ? rec->args[a->count_arg] : 1;
                out_len = (uint32_t)(cnt ? cnt : 1) * 8;
            } else if (base_kind == M_VA_POUT_HANDLE) {
                elem = 8;
            } else if (base_kind == M_VA_PSCALAR_OUT) {
                out_len = a->fixed_len ? a->fixed_len : 4;
            }
            if (elem && a->count_arg == MESA_SIG_NONE && count_area_arg == i - 1) {
                uint32_t n = 0;
                memcpy(&n, b->blob + count_area, 4);
                uint32_t fit = MESA_OUT_AREA_MAX / elem;
                if (n > fit) {
                    n = fit;
                    memcpy(b->blob + count_area, &n, 4);
                }
                out_len = elem * (n ? n : 1);
            }
            if (out_len > MESA_OUT_AREA_MAX) {
                LOG_WARNING("mesa: %s wants a %u-byte result, the frame carries at most %u", fn, out_len,
                            MESA_OUT_AREA_MAX);
                return false;
            }
            mb_align(b, 8);
            uint32_t area = mb_put(b, NULL, out_len);
            if (val != 0xFFFF && val != 0xFFFE && payload_len > data_off + (uint32_t)val) {
                uint32_t seed = payload_len - data_off - (uint32_t)val;
                if (seed > out_len) seed = out_len;
                if (seed) memcpy(b->blob + area, payload + data_off + (uint32_t)val, seed);
            }
            c->args[i] = area;
            c->fmask |= MESA_ACLS_PTR << (2 * i);
            if (base_kind == M_VA_PSCALAR_OUT) {
                count_area_arg = i;
                count_area = area;
            }
            uint16_t track = 0xFFFF;
            if (rec->opcode == GPU_CMD_VK_MAP_MEMORY && i == 5) track = 0;
            uint16_t at = mb_out(b, area, out_len, track);
            if (os->nout < 2) {
                os->out_len[os->nout] = (uint16_t)out_len;
                os->out_at[os->nout] = at;
                os->nout++;
            }
            continue;
        }
        if (val == 0xFFFE || val == 0xFFFF) {
        } else if (base_kind == M_VA_PSTRUCT && a->strct) {
            if (!mesa_vk_walk(b, payload, payload_len, nmap, vk_data_base, (uint32_t)val,
                              a->strct, 0))
                return false;
        } else if (base_kind == M_VA_PSTRUCT_ARR && a->strct) {
            uint32_t count = 1;
            if (a->count_arg != MESA_SIG_NONE && a->count_arg < rec->argc)
                count = (uint32_t)rec->args[a->count_arg];
            if (count > 64) count = 64;
            uint32_t step = mesa_vk_structs[a->strct].size;
            for (uint32_t e = 0; e < count; e++) {
                if (!mesa_vk_walk(b, payload, payload_len, nmap, vk_data_base,
                                  (uint32_t)val + e * step, a->strct, 0))
                    return false;
            }
        }
    }
    if (rec->result_cap && os->nout == 0) {
    }
    c->nfix = (uint16_t)(b->fix_n - fix0);
    return true;
}

static uint32_t mesa_finalize(struct mesa_build *b, uint32_t seq, struct mesa_frame *f,
                              uint32_t slot_seq, int dev_idx, uint32_t api,
                              uint32_t first_cmd, uint32_t cmd_count) {
    uint32_t blob_at = sizeof(struct mesa_frame_hdr) + (uint32_t)b->calls_n * sizeof(struct mesa_call) +
                       (uint32_t)b->fix_n * sizeof(struct mesa_fixup) + (uint32_t)b->out_n * sizeof(struct mesa_out);
    blob_at = (blob_at + MESA_BLOB_ALIGN - 1) & ~(uint32_t)(MESA_BLOB_ALIGN - 1);
    uint32_t len = blob_at + b->blob_len;
    if (len > MESA_FRAME_MAX || b->overflow) return 0;
    uint8_t *buf = f->data;
    struct mesa_frame_hdr *hdr = (struct mesa_frame_hdr *)buf;
    memset(hdr, 0, sizeof(*hdr));
    hdr->magic = MESA_FRAME_MAGIC;
    hdr->seq = seq;
    hdr->calls = b->calls_n;
    uint32_t off = sizeof(struct mesa_frame_hdr);
    memcpy(buf + off, b->calls, (size_t)b->calls_n * sizeof(struct mesa_call));
    off += (uint32_t)b->calls_n * sizeof(struct mesa_call);
    hdr->fix_off = (uint16_t)off;
    memcpy(buf + off, b->fix, (size_t)b->fix_n * sizeof(struct mesa_fixup));
    off += (uint32_t)b->fix_n * sizeof(struct mesa_fixup);
    hdr->out_off = (uint16_t)off;
    memcpy(buf + off, b->outs, (size_t)b->out_n * sizeof(struct mesa_out));
    off += (uint32_t)b->out_n * sizeof(struct mesa_out);
    memset(buf + off, 0, blob_at - off);
    off = blob_at;
    hdr->blob_off = off;
    if (b->blob_len) memcpy(buf + off, b->blob, b->blob_len);
    hdr->frame_len = len;
    hdr->pix_seq = mesa_pix_seq_v;
    hdr->pix_len = mesa_pix_len_v;
    hdr->slot_seq = slot_seq;
    hdr->device = (uint32_t)dev_idx;
    hdr->api = api;
    hdr->first_cmd = first_cmd;
    hdr->cmd_count = cmd_count;
    f->len = len;
    f->slot_seq = slot_seq;
    f->dev_idx = dev_idx;
    f->api = api;
    f->first_cmd = first_cmd;
    f->cmd_count = cmd_count;
    f->seq = seq;
    f->nout_total = b->out_n;
    for (int i = 0; i < b->out_n && i < MESA_OUT_MAX; i++) f->out_len[i] = (uint16_t)b->outs[i].len;
    memcpy(f->slots, b->slots, sizeof(f->slots));
    return len;
}

static bool mesa_compile_slot(struct gpu_ring_slot *slot, int dev_idx) {
    struct mesa_build *b = kmalloc(sizeof(*b));
    if (!b) return false;
    memset(b, 0, sizeof(*b));
    b->slots = kmalloc(sizeof(struct mesa_outslot) * GPU_BATCH_MAX_CMDS);
    if (!b->slots) {
        kfree(b);
        return false;
    }
    memset(b->slots, 0, sizeof(struct mesa_outslot) * GPU_BATCH_MAX_CMDS);

    gpu_batch_hdr *hdr = (gpu_batch_hdr *)slot->data;
    bool ok = true;
    uint32_t compiled = 0;
    for (uint16_t i = 0; i < hdr->cmd_count && i < GPU_BATCH_MAX_CMDS; i++) {
        gpu_cmd_rec *rec = (gpu_cmd_rec *)&slot->data[GPU_BATCH_REC_OFF + (size_t)i * sizeof(gpu_cmd_rec)];
        if (rec->opcode >= GPU_CMD_GL_FIRST && rec->opcode <= GPU_CMD_GL_LAST) {
            const uint8_t *pl = rec->payload_len ? &slot->data[GPU_BATCH_PAYLOAD_OFF + rec->payload_off] : NULL;
            if (!mesa_compile_gl(b, i, rec, pl, rec->payload_len, rec->result_cap)) {
                const char *fname = (rec->opcode - GPU_CMD_GL_FIRST >= 0 &&
                                     rec->opcode - GPU_CMD_GL_FIRST < GPU_CMD_GL_COUNT) ?
                                    mesa_gl_sigs[rec->opcode - GPU_CMD_GL_FIRST].name : "?";
                LOG_WARNING("mesa: compile failed: op 0x%x (%s) argc=%u cap=%u plen=%u",
                            rec->opcode, fname ? fname : "?", rec->argc, rec->result_cap, rec->payload_len);
                ok = false;
                break;
            }
            compiled++;
        } else if (rec->opcode >= GPU_CMD_VK_FIRST && rec->opcode <= GPU_CMD_VK_LAST) {
            const uint8_t *pl = rec->payload_len ? &slot->data[GPU_BATCH_PAYLOAD_OFF + rec->payload_off] : NULL;
            if (!mesa_compile_vk(b, i, rec, pl, rec->payload_len, rec->result_cap)) {
                LOG_WARNING("mesa: vk compile failed: op 0x%x argc=%u cap=%u plen=%u",
                            rec->opcode, rec->argc, rec->result_cap, rec->payload_len);
                ok = false;
                break;
            }
            compiled++;
        }
    }
    bool made = false;
    if (!ok) {
        kfree(b->slots);
        kfree(b);
        gpu_slot_publish(dev_idx, slot->seq, GPU_ERR_PARAM);
        return false;
    }
    if (ok && compiled) {
        struct mesa_frame *f = NULL;
        uint64_t flags = spin_lock_irqsave(&mesa_lock);
        bool alloc = mesa_frame_alloc(&f);
        spin_unlock_irqrestore(&mesa_lock, flags);
        if (alloc) {
            uint32_t seq = mesa_next_frame_seq();
            bool wants_pix = false;
            uint32_t pix_len = 0;
            for (uint16_t i = 0; i < hdr->cmd_count && i < GPU_BATCH_MAX_CMDS; i++) {
                gpu_cmd_rec *rec = (gpu_cmd_rec *)&slot->data[GPU_BATCH_REC_OFF + (size_t)i * sizeof(gpu_cmd_rec)];
                if (rec->opcode == GPU_CMD_MESA_PIX || rec->opcode == GPU_CMD_MESA_TRACK_PIX) {
                    wants_pix = true;
                    pix_len = (uint32_t)rec->args[rec->opcode == GPU_CMD_MESA_PIX ? 0 : 2];
                }
            }
            if (wants_pix) {
                mesa_pix_seq_v++;
                mesa_pix_len_v = pix_len > MESA_PIX_MAX ? MESA_PIX_MAX : pix_len;
                mesa_pix_done = 0;
            }
            if (mesa_finalize(b, seq, f, slot->seq, dev_idx, slot->api, 0, compiled)) {
                mesa_frame_publish(f);
                made = true;
            } else {
                if (wants_pix) {
                    mesa_pix_seq_v--;
                    mesa_pix_len_v = 0;
                    mesa_pix_done = 0;
                }
                mesa_frame_free(f);
            }
        }
        if (!made) {
            LOG_WARNING("mesa: batch %u not sent (%s)", slot->seq, alloc ? "frame too large" : "all frames busy");
            gpu_slot_publish(dev_idx, slot->seq, alloc ? GPU_ERR_OVERFLOW : GPU_ERR_BUSY);
        }
    }
    kfree(b->slots);
    kfree(b);
    return made;
}

struct mesa_boot_ctx {
    struct mesa_build b;
    struct mesa_outslot slots[MESA_MAX_CALLS];
};

static bool mesa_bcall(struct mesa_build *b, const char *name, uint8_t argc, const uint64_t *args,
                       const uint8_t *classes, uint32_t rsv) {
    uint32_t name_off = mb_put(b, name, (uint32_t)strlen(name) + 1);
    struct mesa_call *c = mb_call(b);
    if (!c) return false;
    c->name_off = name_off;
    c->argc = argc;
    c->rsv = rsv;
    for (int i = 0; i < argc; i++) {
        c->args[i] = args[i];
        c->fmask |= (uint32_t)classes[i] << (2 * i);
    }
    return true;
}

static uint32_t mesa_bout(struct mesa_build *b, uint32_t len, uint16_t track) {
    mb_align(b, 8);
    uint32_t area = mb_put(b, NULL, len);
    mb_out(b, area, len, track);
    return area;
}

static bool mesa_emit_bootstrap(struct mesa_build *b) {
    uint64_t a[5];
    uint32_t rsv;
    uint32_t dpy_ret;

    if (mesa_host_card == MESA_PRIME_LLVM) {
        a[0] = 0x31DD; a[1] = 0; a[2] = 0xFFFE;
        if (!mesa_bcall(b, "eglGetPlatformDisplay", 3, a,
                        (const uint8_t[]){MESA_ACLS_INT, MESA_ACLS_INT, MESA_ACLS_PTR}, 0))
            return false;
        dpy_ret = 0;
    } else {
        char node[32];
        if (!mesa_host_drm_node[0]) return false;
        snprintf(node,sizeof(node),"/dev/dri/%s",mesa_host_drm_node);
        uint32_t path_off = mb_put(b, node, (uint32_t)strlen(node) + 1);
        a[0] = path_off; a[1] = 0x80002;
        if (!mesa_bcall(b, "open", 2, a, (const uint8_t[]){MESA_ACLS_PTR, MESA_ACLS_INT}, 0))
            return false;
        a[0] = 0; a[1] = 0;
        if (!mesa_bcall(b, "gbm_create_device", 1, a,
                        (const uint8_t[]){MESA_ACLS_INT}, 1u << 0))
            return false;
        a[0] = 0x31D7; a[1] = 1; a[2] = 0xFFFE;
        if (!mesa_bcall(b, "eglGetPlatformDisplay", 3, a,
                        (const uint8_t[]){MESA_ACLS_INT, MESA_ACLS_INT, MESA_ACLS_PTR}, 1u << 1))
            return false;
        dpy_ret = 2;
    }

    uint32_t maj = mesa_bout(b, 4, 1);
    uint32_t min = mesa_bout(b, 4, 2);
    a[0] = dpy_ret; a[1] = maj; a[2] = min;
    if (!mesa_bcall(b, "eglInitialize", 3, a,
                    (const uint8_t[]){MESA_ACLS_INT, MESA_ACLS_PTR, MESA_ACLS_PTR}, 1u << 0))
        return false;

    a[0] = 0x30A2;
    if (!mesa_bcall(b, "eglBindAPI", 1, a, (const uint8_t[]){MESA_ACLS_INT}, 0))
        return false;

    static const uint32_t attribs[] = {0x3038};
    uint32_t attr_off = mb_blob8(b, attribs, sizeof(attribs));
    a[0] = dpy_ret; a[1] = 0; a[2] = 0; a[3] = attr_off;
    if (!mesa_bcall(b, "eglCreateContext", 4, a,
                    (const uint8_t[]){MESA_ACLS_INT, MESA_ACLS_INT, MESA_ACLS_INT, MESA_ACLS_PTR},
                    1u << 0))
        return false;
    uint32_t ctx_ret = b->calls_n - 1;

    a[0] = dpy_ret; a[1] = 0; a[2] = 0; a[3] = ctx_ret;
    if (!mesa_bcall(b, "eglMakeCurrent", 4, a,
                    (const uint8_t[]){MESA_ACLS_INT, MESA_ACLS_INT, MESA_ACLS_INT, MESA_ACLS_INT},
                    (1u << 0) | (1u << 3)))
        return false;

    mb_align(b, 8);
    uint32_t vend_area = mb_put(b, NULL, 256);
    mb_out(b, vend_area, 256, 0);
    a[0] = 0x1F00;
    rsv = vend_area | 0x80000000u;
    if (!mesa_bcall(b, "glGetString", 1, a, (const uint8_t[]){MESA_ACLS_INT}, rsv))
        return false;

    mb_align(b, 8);
    uint32_t rend_area = mb_put(b, NULL, 256);
    mb_out(b, rend_area, 256, 0);
    a[0] = 0x1F01;
    rsv = rend_area | 0x80000000u;
    if (!mesa_bcall(b, "glGetString", 1, a, (const uint8_t[]){MESA_ACLS_INT}, rsv))
        return false;
    return true;
}

static void mesa_bootstrap_push(void) {
    struct mesa_boot_ctx *ctx = kmalloc(sizeof(*ctx));
    if (!ctx) return;
    memset(ctx, 0, sizeof(*ctx));
    ctx->b.slots = ctx->slots;
    if (!mesa_emit_bootstrap(&ctx->b)) {
        kfree(ctx);
        return;
    }
    struct mesa_frame *f = NULL;
    uint64_t flags = spin_lock_irqsave(&mesa_lock);
    bool alloc = mesa_frame_alloc(&f);
    spin_unlock_irqrestore(&mesa_lock, flags);
    if (!alloc) {
        kfree(ctx);
        return;
    }
    uint32_t seq = mesa_next_frame_seq();
    if (!mesa_finalize(&ctx->b, seq, f, 0xFFFFFFFEu, -1, 0, 0, ctx->b.calls_n)) {
        mesa_frame_free(f);
        kfree(ctx);
        return;
    }
    mesa_frame_publish(f);
    kfree(ctx);
    LOG_INFO("mesa: bootstrap frame queued (%d calls)", (int)f->cmd_count);
}

#define MESA_ICD(name) "/usr/share/vulkan/icd.d/" name "_icd.x86_64.json:/usr/share/vulkan/icd.d/" name "_icd.json:"
#define MESA_ICD_LVP "/usr/share/vulkan/icd.d/lvp_icd.x86_64.json:/usr/share/vulkan/icd.d/lvp_icd.json"

static const char *mesa_vk_icds(const char *driver) {
    static const struct {
        const char *driver;
        const char *icds;
    } map[] = {
        {"amdgpu", MESA_ICD("radeon") MESA_ICD_LVP},
        {"i915", MESA_ICD("intel") MESA_ICD("intel_hasvk") MESA_ICD_LVP},
        {"xe", MESA_ICD("intel") MESA_ICD_LVP},
        {"nouveau", MESA_ICD("nouveau") MESA_ICD_LVP},
        {"virtio_gpu", MESA_ICD("virtio") MESA_ICD_LVP},
    };
    for (size_t i=0;i<sizeof(map)/sizeof(map[0]);i++)
        if (strcmp(driver,map[i].driver)==0) return map[i].icds;
    return MESA_ICD("radeon") MESA_ICD("intel") MESA_ICD("intel_hasvk") MESA_ICD("nouveau") MESA_ICD("virtio")
        MESA_ICD_LVP;
}

static void mesa_host_task(void *arg) {
    (void)arg;
    const int card=mesa_host_card;
    const uint32_t gen=mesa_host_gen;
    const uint64_t revision=mesa_host_policy_revision;
    const char *argv[2] = {MESA_HOST_BIN, NULL};
    const char *env[12];
    int e = 0;
    static char env_buf[MESA_HOST_ENV_MAX * 2];
    int n = 0;
    n += snprintf(env_buf + n, sizeof(env_buf) - n, "PATH=/usr/bin:/bin");
    n += snprintf(env_buf + n, sizeof(env_buf) - n, "%c", 0);
    n += snprintf(env_buf + n, sizeof(env_buf) - n, "HOME=/");
    n += snprintf(env_buf + n, sizeof(env_buf) - n, "%c", 0);
    n += snprintf(env_buf + n, sizeof(env_buf) - n, "TERM=linux");
    n += snprintf(env_buf + n, sizeof(env_buf) - n, "%c", 0);
    n += snprintf(env_buf + n, sizeof(env_buf) - n, "MESA_SHADER_CACHE_DISABLE=true");
    n += snprintf(env_buf + n, sizeof(env_buf) - n, "%c", 0);
    if (card == MESA_PRIME_LLVM) {
        n += snprintf(env_buf + n, sizeof(env_buf) - n,
                      "MESA_LOADER_DRIVER_OVERRIDE=llvmpipe");
        n += snprintf(env_buf + n, sizeof(env_buf) - n, "%c", 0);
        n += snprintf(env_buf + n, sizeof(env_buf) - n,
                      "VK_DRIVER_FILES=/usr/share/vulkan/icd.d/lvp_icd.x86_64.json:/usr/share/vulkan/icd.d/lvp_icd.json");
        n += snprintf(env_buf + n, sizeof(env_buf) - n, "%c", 0);
        n += snprintf(env_buf + n, sizeof(env_buf) - n, "GALLIUM_DRIVER=llvmpipe");
        n += snprintf(env_buf + n, sizeof(env_buf) - n, "%c", 0);
    } else {
        n += snprintf(env_buf + n, sizeof(env_buf) - n, "VK_DRIVER_FILES=%s", mesa_vk_icds(mesa_host_driver));
        n += snprintf(env_buf + n, sizeof(env_buf) - n, "%c", 0);
    }
    n += snprintf(env_buf + n, sizeof(env_buf) - n, "LIBGL_ALWAYS_SOFTWARE=%d",
                  card == MESA_PRIME_LLVM ? 1 : 0);
    n += snprintf(env_buf + n, sizeof(env_buf) - n, "%c", 0);
    for (int i = 0; i < n; i++) {
        if (env_buf[i] == 1) env_buf[i] = 0;
    }
    int pos = 0;
    while (pos < n && e < 11) {
        env[e++] = &env_buf[pos];
        pos += (int)strlen(&env_buf[pos]) + 1;
    }
    env[e] = NULL;
    strncpy(mesa_env, card == MESA_PRIME_LLVM ? "llvmpipe (LLVM)" : "card GBM",
            sizeof(mesa_env) - 1);

    struct process *p = NULL;
    mesa_info_v.gl_ok=mesa_info_v.vk_ok=0;
    mesa_boot_nrets = 0;
    int pid = proc_spawn_abi(MESA_HOST_BIN, 1, argv, e, env, PROC_ABI_LINUX, &p);
    if (pid < 0) {
        LOG_WARNING("mesa: host spawn failed (%d) - GL/Vulkan batches queue up", pid);
        uint64_t f=spin_lock_irqsave(&mesa_host_proc_lock);
        mesa_failed_v = true;
        mesa_host_starting = 0;
        spin_unlock_irqrestore(&mesa_host_proc_lock,f);
        return;
    }
    uint64_t pflags = spin_lock_irqsave(&mesa_host_proc_lock);
    mesa_host_proc = p;
    mesa_host_pid = pid;
    mesa_host_starting = 0;
    spin_unlock_irqrestore(&mesa_host_proc_lock, pflags);
    LOG_INFO("mesa: host process pid %d (%s)", pid, mesa_env);
    int status = 0;
    proc_wait(p, &status);
    pflags = spin_lock_irqsave(&mesa_host_proc_lock);
    mesa_host_proc = NULL;
    bool booted = mesa_boot_done;
    mesa_boot_done = false;
    mesa_host_retiring = true; /* do not allow a new host to reuse our frame state */
    mesa_host_pid = 0;
    spin_unlock_irqrestore(&mesa_host_proc_lock, pflags);
    proc_put(p);
    if (mesa_attached) gpu_translator_detach(card>0?card-1:GPU_SOFTWARE_DEVICE);
    mesa_attached = false;
    mesa_info_v.gl_ok=mesa_info_v.vk_ok=0;
    uint32_t dead_epoch = __atomic_fetch_add(&mesa_epoch, 1, __ATOMIC_ACQ_REL);

    for (int i = 0; i < MESA_MAX_FRAMES; i++) {
        struct mesa_frame *f = &mesa_frames[i];
        int fdev = -1;
        uint32_t fslot = 0;
        uint64_t flags = spin_lock_irqsave(&mesa_lock);
        if (f->used) {
            fdev = f->dev_idx;
            fslot = f->slot_seq;
            f->used = false;
            f->ready = false;
        }
        spin_unlock_irqrestore(&mesa_lock, flags);
        if (fdev != -1 && fslot != 0xFFFFFFFEu && fslot != MESA_DIRECT_SEQ)
            gpu_slot_publish(fdev, fslot, GPU_ERR_NO_TRANSLATOR);
    }
    mesa_boot_nrets = 0;
    (void)mesa_dcr_publish(0, dead_epoch, 1, NULL, 0, NULL, 0);

    pflags=spin_lock_irqsave(&mesa_host_proc_lock);
    int fails=mesa_prime_note_exit_locked(card,gen,revision,booted);
    mesa_host_retiring=false;
    spin_unlock_irqrestore(&mesa_host_proc_lock,pflags);
    if (!booted) {
        if (fails>=2) LOG_WARNING("mesa: card PRIME host died before boot %d time(s) - falling back to llvmpipe",fails);
        else if (fails) LOG_WARNING("mesa: card PRIME host died before boot (status %d), retry on next use",status);
        LOG_WARNING("mesa: host process exited before boot (status %d)",status);
    } else LOG_WARNING("mesa: host process exited (status %d)",status);
}

/* While retained GBM/EGL handles exist, don't launch a replacement host
 * into which those numeric values could accidentally be replayed. */
bool mesa_pin_host(uint32_t *epoch) {
    uint64_t f = spin_lock_irqsave(&mesa_host_proc_lock);
    bool ok = !host_pinned && mesa_host_proc && !mesa_host_starting && !mesa_host_retiring && mesa_ready() &&
              mesa_policy_revision==mesa_policy_applied && mesa_host_gen==mesa_prime_snapshot_gen(mesa_prime_snapshot());
    if (ok) { host_pinned = 1; *epoch = mesa_epoch_get(); }
    spin_unlock_irqrestore(&mesa_host_proc_lock, f);
    return ok;
}
void mesa_unpin_host(void) {
    uint64_t f = spin_lock_irqsave(&mesa_host_proc_lock);
    host_pinned = 0;
    spin_unlock_irqrestore(&mesa_host_proc_lock, f);
}
static int mesa_start_async_impl(bool retry_failed, uint64_t *serial) {
    uint64_t f=spin_lock_irqsave(&mesa_host_proc_lock);
    if (host_pinned || mesa_host_pid || mesa_host_starting || mesa_host_retiring ||
        mesa_policy_revision!=mesa_policy_applied) {
        spin_unlock_irqrestore(&mesa_host_proc_lock,f);
        return GPU_ERR_BUSY;
    }
    if (mesa_failed_v && !retry_failed) {
        spin_unlock_irqrestore(&mesa_host_proc_lock,f);
        return GPU_ERR_NO_TRANSLATOR;
    }
    if (mesa_host_serial==UINT64_MAX) {
        spin_unlock_irqrestore(&mesa_host_proc_lock,f);
        return GPU_ERR_UNSUPPORTED;
    }
    uint64_t route=mesa_prime_snapshot();
    const int card=mesa_prime_snapshot_card(route);
    mesa_host_drm_node[0]=mesa_host_driver[0]=0;
    if (card>0) {
        struct gpu_device *d=gpu_get_device(card-1);
        if (!d || !(d->flags&GPU_DEV_FLAG_BOUND) || (!d->render[0] && !d->card[0])) {
            spin_unlock_irqrestore(&mesa_host_proc_lock,f);
            return GPU_ERR_NODEV;
        }
        strncpy(mesa_host_drm_node,d->render[0]?d->render:d->card,sizeof(mesa_host_drm_node)-1);
        mesa_host_drm_node[sizeof(mesa_host_drm_node)-1]=0;
        strncpy(mesa_host_driver,d->driver,sizeof(mesa_host_driver)-1);
        mesa_host_driver[sizeof(mesa_host_driver)-1]=0;
    }
    mesa_host_card=card;
    mesa_host_gen=mesa_prime_snapshot_gen(route);
    mesa_host_policy_revision=mesa_policy_revision;
    mesa_failed_v=false;
    mesa_host_starting=1;
    ++mesa_host_serial;
    if (serial) *serial=mesa_host_serial;
    spin_unlock_irqrestore(&mesa_host_proc_lock,f);
    struct task *t=task_create_ex("mesa-host",mesa_host_task,NULL,2,-1,64*1024);
    if (!t) {
        f=spin_lock_irqsave(&mesa_host_proc_lock);
        mesa_host_starting=0;
        mesa_failed_v=true;
        spin_unlock_irqrestore(&mesa_host_proc_lock,f);
        return GPU_ERR_NOMEM;
    }
    return GPU_OK;
}

int mesa_start_async(void) { return mesa_start_async_impl(false,NULL); }

static int mesa_ensure_prime(void) {
    /* A policy change racing enum must recompute from the latest request.
     * Never hold a spinlock while enumerating driver state. */
    for (unsigned attempt=0;attempt<4;attempt++) {
        uint64_t f=spin_lock_irqsave(&mesa_host_proc_lock);
        const int sel=mesa_prime_sel,rejected=mesa_rejected_card;
        const uint64_t revision=mesa_policy_revision;
        spin_unlock_irqrestore(&mesa_host_proc_lock,f);
        int resolved=MESA_PRIME_LLVM;
        if (sel==MESA_PRIME_AUTO || sel>0) {
            gpu_core_refresh();
            int slot=0;
            for (int i=0;i<gpu_get_device_count();i++) {
                struct gpu_device *d=gpu_get_device(i);
                if (!d || !(d->flags&GPU_DEV_FLAG_BOUND) || strcmp(d->driver,"simpledrm")==0) continue;
                if (sel==MESA_PRIME_AUTO) {
                    if (i+1!=rejected) {resolved=i+1;break;}
                } else if (++slot==sel) {
                    if (i+1!=rejected) resolved=i+1;
                    break;
                }
            }
        }
        f=spin_lock_irqsave(&mesa_host_proc_lock);
        if (revision!=mesa_policy_revision) {spin_unlock_irqrestore(&mesa_host_proc_lock,f);continue;}
        uint64_t before=mesa_prime_snapshot();
        /* Reprobe can replace the DRM device at the same registry index.
         * Retire the corresponding hardware host even if its slot is unchanged. */
        bool reprobed=mesa_policy_reprobe>mesa_policy_applied &&
                      (resolved>0 || mesa_prime_snapshot_card(before)>0);
        if (host_pinned && (reprobed || mesa_prime_snapshot_card(before)!=resolved)) {
            spin_unlock_irqrestore(&mesa_host_proc_lock,f);
            return GPU_ERR_BUSY;
        }
        uint64_t after=mesa_prime_publish_locked(resolved,reprobed);
        mesa_policy_applied=revision;
        spin_unlock_irqrestore(&mesa_host_proc_lock,f);
        if (sel>0 && resolved==MESA_PRIME_LLVM)
            LOG_WARNING("mesa: PRIME slot %d is unavailable - using llvmpipe",sel);
        if (after!=before) LOG_INFO("mesa: PRIME now %s (gen %u)",resolved==MESA_PRIME_LLVM?"llvmpipe":"card",mesa_prime_snapshot_gen(after));
        return resolved;
    }
    return GPU_ERR_BUSY;
}

#define MESA_HOST_STALE_GRACE_MS 1500
#define MESA_HOST_STALE_KILL_MS 10000

static void mesa_host_kill(uint64_t serial) {
    uint64_t flags = spin_lock_irqsave(&mesa_host_proc_lock);
    struct process *p = !serial || mesa_host_serial==serial ? mesa_host_proc : NULL;
    if (p) __atomic_add_fetch(&p->refs, 1, __ATOMIC_ACQ_REL);
    spin_unlock_irqrestore(&mesa_host_proc_lock, flags);
    if (!p) return;
    proc_kill(p, PROC_EXIT_SIGNAL | 9);
    proc_put(p);
}

void mesa_retire_pinned_host(void) {
    if (!host_pinned) return;
    /* A failed resource-creating batch may have run before timing out.
     * Its process owns any handles we did not receive. No other GPU client
     * is admitted while the presentation owner retires this host. */
    mesa_host_kill(0);
    for (unsigned i = 0; i < 500 && mesa_host_pid; ++i) scheduler_sleep_ms(2);
}

int mesa_start(void) {
    const uint64_t start=sys_monotonic_ns();
    uint64_t joined=0,stale=0,stale_at=0;
    bool killed=false;
    for (;;) {
        uint64_t f=spin_lock_irqsave(&mesa_host_proc_lock);
        const bool starting=mesa_host_starting,retiring=mesa_host_retiring,pinned=host_pinned;
        const bool ready=mesa_ready(),failed=mesa_failed_v,pending=mesa_policy_revision!=mesa_policy_applied;
        const int pid=mesa_host_pid;
        const uint64_t serial=mesa_host_serial;
        const uint32_t host_gen=mesa_host_gen,prime_gen=mesa_prime_snapshot_gen(mesa_prime_snapshot());
        spin_unlock_irqrestore(&mesa_host_proc_lock,f);
        const uint64_t now=sys_monotonic_ns();
        if ((now-start)/1000000ULL>MESA_HOST_BOOT_MS) return GPU_ERR_TIMEOUT;
        if (pending) {
            if (pinned) return GPU_ERR_BUSY;
            /* Help finish a pending policy after an interrupted refresh. */
            int r=mesa_ensure_prime();
            if (r<0 && r!=GPU_ERR_BUSY) return r;
        } else if (pid || starting || retiring) {
            if (host_gen==prime_gen) {
                if (ready && !retiring && !starting) return GPU_OK;
                if (failed && pid) {mesa_host_kill(serial);return GPU_ERR_NO_TRANSLATOR;}
                /* A shell bootstrap already reserved a process but may not
                 * have published its PID yet. Join it instead of returning BUSY. */
                if (!retiring) joined=serial;
            } else {
                if (pinned) return GPU_ERR_BUSY;
                joined=0;
                if (stale!=serial) {stale=serial;stale_at=now;killed=false;}
                uint64_t waited=(now-stale_at)/1000000ULL;
                if (!killed && pid && waited>=MESA_HOST_STALE_GRACE_MS) {
                    LOG_INFO("mesa: host pid %d belongs to PRIME gen %u (now %u) - restarting it",pid,host_gen,prime_gen);
                    mesa_host_kill(serial);killed=true;
                }
                if (waited>=MESA_HOST_STALE_KILL_MS) return GPU_ERR_BUSY;
            }
        } else {
            if (joined && joined==serial) return GPU_ERR_NO_TRANSLATOR;
            if (pinned) return GPU_ERR_BUSY;
            int r=mesa_ensure_prime();
            if (r<0 && r!=GPU_ERR_BUSY) return r;
            if (r>=0) {
                r=mesa_start_async_impl(true,&joined);
                if (r!=GPU_OK && r!=GPU_ERR_BUSY) return r;
            }
        }
        scheduler_sleep_ms(20);
    }
}

bool mesa_ready(void) { return mesa_host_pid != 0 && mesa_boot_done; }
bool mesa_failed(void) { return mesa_failed_v; }
bool mesa_boot_ok(void) { return mesa_boot_done; }
const char *mesa_renderer(void) { return mesa_info_v.renderer; }

void mesa_prime_refresh(void) {
    uint64_t f=spin_lock_irqsave(&mesa_host_proc_lock);
    mesa_rejected_card=0;mesa_prime_boot_fails=0;mesa_policy_reprobe=++mesa_policy_revision;
    spin_unlock_irqrestore(&mesa_host_proc_lock,f);
    (void)mesa_ensure_prime();
}

int mesa_prime_count(void) {
    gpu_core_refresh();
    int cards = 0;
    for (int i = 0; i < gpu_get_device_count(); i++) {
        struct gpu_device *d = gpu_get_device(i);
        if (d && (d->flags & GPU_DEV_FLAG_BOUND) && strcmp(d->driver, "simpledrm") != 0) cards++;
    }
    return 1 + cards;
}

const char *mesa_prime_card(int idx) {
    if (idx == 0) return "llvm (Mesa llvmpipe, CPU)";
    gpu_core_refresh();
    int n = 0;
    for (int i = 0; i < gpu_get_device_count(); i++) {
        struct gpu_device *d = gpu_get_device(i);
        if (!d || !(d->flags & GPU_DEV_FLAG_BOUND) || strcmp(d->driver, "simpledrm") == 0) continue;
        if (++n == idx) return d->drm_name[0] ? d->drm_name : d->driver;
    }
    return "?";
}

int mesa_prime_set(int sel) {
    if (sel < -1 || sel >= mesa_prime_count()) return GPU_ERR_PARAM;
    uint64_t f=spin_lock_irqsave(&mesa_host_proc_lock);
    if (sel==mesa_prime_sel && !mesa_rejected_card && mesa_policy_revision==mesa_policy_applied) {
        spin_unlock_irqrestore(&mesa_host_proc_lock,f);
        return GPU_OK;
    }
    if (host_pinned) {spin_unlock_irqrestore(&mesa_host_proc_lock,f);return GPU_ERR_BUSY;}
    mesa_prime_sel=sel;mesa_rejected_card=0;mesa_prime_boot_fails=0;++mesa_policy_revision;
    spin_unlock_irqrestore(&mesa_host_proc_lock,f);
    int r=mesa_ensure_prime();
    return r<0?r:GPU_OK;
}

int mesa_prime_get(void) {
    uint64_t f=spin_lock_irqsave(&mesa_host_proc_lock);
    int sel=mesa_prime_sel;
    spin_unlock_irqrestore(&mesa_host_proc_lock,f);
    return sel;
}
int mesa_prime_route(uint32_t *generation) {
    uint64_t state=mesa_prime_snapshot();
    if (generation) *generation=mesa_prime_snapshot_gen(state);
    return mesa_prime_snapshot_card(state)-1;
}
const char *mesa_prime_name(int sel) {
    if (sel == MESA_PRIME_AUTO) return "auto";
    if (sel == MESA_PRIME_LLVM) return "llvm";
    return mesa_prime_card(sel);
}

int mesa_env_get(char *buf, int cap) {
    return snprintf(buf, cap, "%s", mesa_env);
}

bool mesa_frame_pending(int dev_idx) {
    (void)dev_idx;
    bool any = false;
    uint64_t flags = spin_lock_irqsave(&mesa_lock);
    for (int i = 0; i < MESA_MAX_FRAMES && !any; i++)
        if (mesa_frames[i].used && mesa_frames[i].ready && !mesa_frames[i].sent) any = true;
    spin_unlock_irqrestore(&mesa_lock, flags);
    return any;
}

int mesa_frame_drain(int dev_idx, uint8_t *buf, uint32_t cap, uint32_t *out_len) {
    (void)dev_idx;
    if (!buf || cap < MESA_FRAME_MAX || !out_len) return GPU_ERR_PARAM;
    uint64_t flags = spin_lock_irqsave(&mesa_lock);
    struct mesa_frame *pick = NULL;
    for (int i = 0; i < MESA_MAX_FRAMES; i++) {
        struct mesa_frame *f = &mesa_frames[i];
        if (!f->used || !f->ready || f->sent) continue;
        if (f->slot_seq == MESA_DIRECT_SEQ && f->direct_epoch != mesa_epoch_get()) {
            mesa_frame_free(f);
            continue;
        }
        if (f->slot_seq == 0xFFFFFFFEu) {
            pick = f;
            break;
        }
        if (!pick || (int32_t)(f->seq - pick->seq) < 0) pick = f;
    }
    if (!pick) {
        spin_unlock_irqrestore(&mesa_lock, flags);
        return GPU_ERR_BUSY;
    }
    if (pick->len > cap) {
        spin_unlock_irqrestore(&mesa_lock, flags);
        return GPU_ERR_OVERFLOW;
    }
    memcpy(buf, pick->data, pick->len);
    pick->sent = true;
    *out_len = pick->len;
    spin_unlock_irqrestore(&mesa_lock, flags);
    return GPU_OK;
}

uint8_t *mesa_pix_target(uint32_t pix_seq, uint32_t off, uint32_t len) {
    if (!mesa_pix || off > MESA_PIX_MAX || len > MESA_PIX_MAX - off) return NULL;
    if (pix_seq != mesa_pix_seq_v) return NULL;
    return mesa_pix + off;
}

void mesa_pix_account(uint32_t len) { mesa_pix_done += len; }

int mesa_pix_write(uint32_t pix_seq, uint32_t off, const void *data, uint32_t len) {
    if (!mesa_pix || off > MESA_PIX_MAX || len > MESA_PIX_MAX - off) return GPU_ERR_PARAM;
    if (pix_seq != mesa_pix_seq_v) return GPU_ERR_PARAM;
    memcpy(mesa_pix + off, data, len);
    mesa_pix_done += len;
    return GPU_OK;
}

uint32_t mesa_pix_seq(void) { return mesa_pix_seq_v; }
uint8_t *mesa_pix_data(void) { return mesa_pix; }
uint32_t mesa_pix_len(void) { return mesa_pix_len_v; }
bool mesa_pix_complete(uint32_t bytes) { return bytes && bytes==mesa_pix_len_v && bytes==mesa_pix_done; }
int mesa_host_info(struct mesa_host_info *out) {
    if (!out) return GPU_ERR_PARAM;
    memcpy(out, &mesa_info_v, sizeof(*out));
    out->pid = (uint32_t)mesa_host_pid;
    out->prime_gen = mesa_prime_snapshot_gen(mesa_prime_snapshot());
    return GPU_OK;
}


static void mesa_boot_complete(const struct mesa_done_hdr *h, const uint8_t *data, uint32_t len) {
    const uint8_t *p = data + sizeof(*h);
    uint32_t rets = h->rets;
    if (sizeof(*h) + (size_t)rets * 8 > len) return;
    const uint8_t *outs = p + (size_t)rets * 8;
    uint32_t remain = len - sizeof(*h) - rets * 8;
    uint32_t base=mesa_host_card>0?2u:0u;
    if (h->status || rets<base+7 || remain<520) goto invalid;
    uint64_t handles[7]={0};
    memcpy(handles,p,(size_t)(base+5)*8);
    if ((base && ((int32_t)handles[0]<0 || !handles[1])) ||
        !handles[base] || !handles[base+1] || !handles[base+2] ||
        !handles[base+3] || !handles[base+4]) goto invalid;
    uint32_t maj=0,min=0;
    memcpy(&maj,outs,4);memcpy(&min,outs+4,4);
    char vendor[128]={0},renderer_s[128]={0};
    memcpy(vendor,outs+8,127);memcpy(renderer_s,outs+264,127);
    if (!maj || !vendor[0] || !renderer_s[0]) goto invalid;
    bool software=strstr(renderer_s,"llvmpipe") || strstr(renderer_s,"softpipe");
    if (base?software:!strstr(renderer_s,"llvmpipe")) goto invalid;
    uint32_t keep = rets < MESA_MAX_CALLS ? rets : MESA_MAX_CALLS;
    memcpy(mesa_boot_rets, p, (size_t)keep * 8);
    __atomic_store_n(&mesa_boot_nrets, keep, __ATOMIC_RELEASE);
    mesa_info_v.gl_ok = 1;
    mesa_info_v.vk_ok = 0;
    snprintf(mesa_info_v.renderer, sizeof(mesa_info_v.renderer), "EGL %u.%u %s / %s", maj, min,
             vendor, renderer_s);
    strncpy(mesa_info_v.env, mesa_env, sizeof(mesa_info_v.env) - 1);
    mesa_boot_done = true;
    LOG_INFO("mesa: context ready - EGL %u.%u, renderer: %s", maj, min, renderer_s);
    return;
invalid:
    mesa_failed_v=true;
    LOG_WARNING("mesa: EGL bootstrap failed for selected backend");
}

int mesa_frame_complete(int dev_idx, uint32_t slot_seq, uint32_t seq, const uint8_t *data,
                        uint32_t len) {
    if (len < sizeof(struct mesa_done_hdr)) return GPU_ERR_PARAM;
    struct mesa_done_hdr h;
    memcpy(&h, data, sizeof(h));
    if (h.bytes > 56 * 1024 || h.rets > MESA_MAX_CALLS) return GPU_ERR_PARAM;
    if (sizeof(h) + (uint64_t)h.rets * 8 > len) return GPU_ERR_PARAM;

    uint64_t flags = spin_lock_irqsave(&mesa_lock);
    struct mesa_frame *f = NULL;
    for (int i = 0; i < MESA_MAX_FRAMES; i++) {
        if (mesa_frames[i].used && mesa_frames[i].sent && mesa_frames[i].slot_seq == slot_seq &&
            mesa_frames[i].seq == seq) {
            f = &mesa_frames[i];
            break;
        }
    }
    if (!f) {
        spin_unlock_irqrestore(&mesa_lock, flags);
        if (slot_seq == 0xFFFFFFFEu) {
            mesa_boot_complete(&h, data, len);
            return GPU_OK;
        }
        return GPU_ERR_PARAM;
    }
    if (slot_seq == MESA_DIRECT_SEQ) {
        if (!seq || h.seq != seq) {
            spin_unlock_irqrestore(&mesa_lock, flags);
            return GPU_ERR_PARAM;
        }
        uint32_t epoch = f->direct_epoch;
        mesa_frame_free(f);
        spin_unlock_irqrestore(&mesa_lock, flags);
        const uint8_t *rp = data + sizeof(h);
        uint32_t rb = h.rets * 8;
        /* A valid but late response is consumed, not delivered to a new call. */
        (void)mesa_dcr_publish(seq, epoch, h.status, rp, h.rets, rp + rb, len - sizeof(h) - rb);
        return GPU_OK;
    }
    spin_unlock_irqrestore(&mesa_lock, flags);

    if (slot_seq == 0xFFFFFFFEu) {
        mesa_boot_complete(&h, data, len);
        mesa_frame_free(f);
        return GPU_OK;
    }

    struct gpu_ring_slot *slot = gpu_slot_by_seq(dev_idx, slot_seq);
    if (!slot) {
        mesa_frame_free(f);
        return GPU_ERR_PARAM;
    }

    const uint8_t *rets = data + sizeof(struct mesa_done_hdr);
    uint32_t rets_bytes = (uint32_t)h.rets * 8;
    if (sizeof(struct mesa_done_hdr) + rets_bytes > len) {
        mesa_frame_free(f);
        return GPU_ERR_PARAM;
    }
    const uint8_t *outs = rets + rets_bytes;
    uint32_t outs_len = len - sizeof(struct mesa_done_hdr) - rets_bytes;

    uint32_t out_stream[MESA_OUT_MAX];
    uint32_t pos = 0;
    for (int j = 0; j < f->nout_total && j < MESA_OUT_MAX; j++) {
        out_stream[j] = pos;
        pos += f->out_len[j];
    }

    for (uint32_t ci = 0; ci < f->cmd_count && ci < GPU_BATCH_MAX_CMDS; ci++) {
        struct mesa_outslot *o = &f->slots[ci];
        if (!o->result_off) continue;
        gpu_cmd_rec *rec =
            (gpu_cmd_rec *)&slot->data[GPU_BATCH_REC_OFF + (size_t)ci * sizeof(gpu_cmd_rec)];
        if (rec->result_cap < GPU_RESULT_HDR) continue;
        uint8_t *area = &slot->data[GPU_BATCH_RESULT_OFF + rec->result_off];
        uint16_t total = 0;
        for (int k = 0; k < o->nout; k++) {
            uint32_t src = out_stream[o->out_at[k]];
            uint32_t n = o->out_len[k];
            if (src + n <= outs_len && total + n <= (uint32_t)rec->result_cap - GPU_RESULT_HDR) {
                memcpy(area + GPU_RESULT_HDR + total, outs + src, n);
                total += (uint16_t)n;
            }
        }
        if (o->has_ret && total + 8 <= rec->result_cap - GPU_RESULT_HDR) {
            if (ci < h.rets) memcpy(area + GPU_RESULT_HDR + total, rets + (size_t)ci * 8, 8);
            total += 8;
        }
        area[0] = (uint8_t)(total & 0xFF);
        area[1] = (uint8_t)(total >> 8);
        area[2] = 0;
        area[3] = 0;
    }
    mesa_frame_free(f);
    gpu_slot_publish(dev_idx, slot_seq, h.status);
    return GPU_OK;
}

bool mesa_host_pid_get(void) { return mesa_host_pid != 0; }

bool mesa_host_authorized(void) {
    struct process *p=proc_current();
    if (!p || p->abi!=PROC_ABI_LINUX) return false;
    /* proc_spawn_abi may schedule the new process before returning its reference. */
    for (unsigned retry=0;retry<1000;retry++) {
        uint64_t f=spin_lock_irqsave(&mesa_host_proc_lock);
        bool ok=mesa_host_proc==p;
        bool starting=mesa_host_starting && !mesa_host_proc;
        spin_unlock_irqrestore(&mesa_host_proc_lock,f);
        if (ok || !starting) return ok;
        scheduler_sleep_ms(1);
    }
    return false;
}

int mesa_host_device(void) {
    return mesa_host_card>0?mesa_host_card-1:GPU_SOFTWARE_DEVICE;
}

void mesa_host_attached(void) {
    mesa_attached = true;
    __atomic_add_fetch(&mesa_epoch, 1, __ATOMIC_ACQ_REL);
    mesa_failed_v = false;
    mesa_bootstrap_push();
}

uint32_t mesa_epoch_get(void) { return __atomic_load_n(&mesa_epoch, __ATOMIC_ACQUIRE); }

void mesa_on_flush(int dev_idx, struct gpu_ring_slot *slot) {
    gpu_batch_hdr *hdr = (gpu_batch_hdr *)slot->data;
    bool api = false;
    for (uint16_t i = 0; i < hdr->cmd_count && i < GPU_BATCH_MAX_CMDS; i++) {
        gpu_cmd_rec *rec = (gpu_cmd_rec *)&slot->data[GPU_BATCH_REC_OFF + (size_t)i * sizeof(gpu_cmd_rec)];
        if ((rec->opcode >= GPU_CMD_GL_FIRST && rec->opcode <= GPU_CMD_GL_LAST) ||
            (rec->opcode >= GPU_CMD_VK_FIRST && rec->opcode <= GPU_CMD_VK_LAST)) {
            api = true;
            break;
        }
    }
    if (!api) return;
    if (!mesa_host_pid && !mesa_failed_v) mesa_start_async();
    mesa_compile_slot(slot, dev_idx);
}

int mesa_init(void) {
    mesa_pix = kmalloc(MESA_PIX_MAX);
    if (!mesa_pix) return GPU_ERR_NOMEM;
    memset(&mesa_info_v, 0, sizeof(mesa_info_v));
    LOG_INFO("mesa: kernel-space translator ready (%d GL + %d VK signatures)",
             GPU_CMD_GL_COUNT, GPU_CMD_VK_COUNT);
    return GPU_OK;
}

struct mesa_dc {
    struct mesa_build b;
    struct mesa_outslot slots[MESA_MAX_CALLS];
    uint16_t pend_outs;
    uint16_t pend_fix;
};

struct mesa_dc *mesa_dc_new(void) {
    struct mesa_dc *d = kmalloc(sizeof(*d));
    if (!d) return NULL;
    memset(d, 0, sizeof(*d));
    d->b.slots = d->slots;
    return d;
}

void mesa_dc_free(struct mesa_dc *d) {
    if (d) kfree(d);
}

static int mesa_dc_add(struct mesa_dc *d, uint16_t kind, const char *name, uint8_t argc, const uint64_t *args,
                       uint32_t ptr_mask, uint32_t ret_mask) {
    if (!d || argc > MESA_FMASK_ARGS) return -1;
    uint32_t name_off = name ? mb_put(&d->b, name, (uint32_t)strlen(name) + 1) : 0;
    struct mesa_call *c = mb_call(&d->b);
    if (!c || d->b.overflow) return -1;
    c->kind = kind;
    c->name_off = name_off;
    c->argc = argc;
    for (int i = 0; i < argc; i++) {
        c->args[i] = args[i];
        if ((ptr_mask >> i) & 1) c->fmask |= (uint32_t)MESA_ACLS_PTR << (2 * i);
    }
    c->rsv = ret_mask & 0x7FFFFFFFu;
    c->nout = d->pend_outs;
    c->nfix = d->pend_fix;
    d->pend_outs = 0;
    d->pend_fix = 0;
    return d->b.calls_n - 1;
}

int mesa_dc_call(struct mesa_dc *d, const char *name, uint8_t argc, const uint64_t *args, uint32_t ptr_mask,
                 uint32_t ret_mask) {
    return mesa_dc_add(d, MESA_CALL_FN, name, argc, args, ptr_mask, ret_mask);
}

int mesa_dc_fnptr(struct mesa_dc *d, uint8_t argc, const uint64_t *args, uint32_t ptr_mask, uint32_t ret_mask) {
    if (!argc) return -1;
    return mesa_dc_add(d, MESA_CALL_FNPTR, NULL, argc, args, ptr_mask, ret_mask);
}

uint32_t mesa_dc_in(struct mesa_dc *d, const void *data, uint32_t len) {
    return mb_blob8(&d->b, data, len);
}

uint32_t mesa_dc_out(struct mesa_dc *d, uint32_t len) {
    struct mesa_call *save = d->b.cur;
    d->b.cur = NULL;
    mb_align(&d->b, 8);
    uint32_t area = mb_put(&d->b, NULL, len);
    mb_out(&d->b, area, len, 0xFFFF);
    d->b.cur = save;
    d->pend_outs++;
    return area;
}

void mesa_dc_fix(struct mesa_dc *d, uint32_t where, uint32_t target) {
    if (mb_fix(&d->b, where, target, MESA_FIX_BLOB)) d->pend_fix++;
}

int mesa_dc_run(struct mesa_dc *d, uint64_t *rets, int max_rets, void *outs, uint32_t outs_cap,
                uint32_t timeout_ms) {
    if (!d || d->b.overflow || !d->b.calls_n) return GPU_ERR_PARAM;
    uint32_t epoch = mesa_epoch_get();
    if (!mesa_ready()) return GPU_ERR_NO_TRANSLATOR;
    while (__atomic_exchange_n(&mesa_dcr.busy, 1, __ATOMIC_ACQ_REL)) scheduler_sleep_ms(1);
    uint32_t seq = mesa_next_frame_seq();
    mesa_dcr_begin(seq, epoch);
    struct mesa_frame *f = NULL;
    uint64_t flags = spin_lock_irqsave(&mesa_lock);
    int setup = GPU_OK;
    if (!mesa_ready() || mesa_epoch_get() != epoch) setup = GPU_ERR_NO_TRANSLATOR;
    else if (!mesa_frame_alloc(&f)) setup = GPU_ERR_BUSY;
    else if (!mesa_finalize(&d->b, seq, f, MESA_DIRECT_SEQ, -1, 0, 0, d->b.calls_n)) {
        mesa_frame_free(f);
        setup = GPU_ERR_OVERFLOW;
    } else {
        /* A disappearing host cannot retire and recycle a half-built frame. */
        f->direct_epoch = epoch;
        f->ready = true;
    }
    spin_unlock_irqrestore(&mesa_lock, flags);
    if (setup != GPU_OK) {
        (void)mesa_dcr_finish(seq, -1, NULL, 0, NULL, 0);
        __atomic_store_n(&mesa_dcr.busy, 0, __ATOMIC_RELEASE);
        return setup;
    }
    vfs_poll_wake();
    int w = gpu_wait_completion(&mesa_dcr.done, timeout_ms);
    int r = mesa_dcr_finish(seq, w, rets, max_rets, outs, outs_cap);
    __atomic_store_n(&mesa_dcr.busy, 0, __ATOMIC_RELEASE);
    return r;
}

bool mesa_surface_context(struct mesa_card_ctx *out) {
    if (!out || !mesa_ready()) return false;
    if (mesa_host_card>=1) return mesa_card_context(out);
    if (__atomic_load_n(&mesa_boot_nrets,__ATOMIC_ACQUIRE)<5 || !mesa_boot_rets[0] ||
        !mesa_boot_rets[1] || !mesa_boot_rets[2] || !mesa_boot_rets[3] || !mesa_boot_rets[4] ||
        !strstr(mesa_info_v.renderer,"llvmpipe")) return false;
    *out=(struct mesa_card_ctx){.dev_idx=GPU_SOFTWARE_DEVICE,.drm_fd=-1,.dpy=mesa_boot_rets[0],.ctx=mesa_boot_rets[3]};
    return true;
}

bool mesa_card_context(struct mesa_card_ctx *out) {
    if (!out || !mesa_ready() || mesa_host_card < 1) return false;
    if (__atomic_load_n(&mesa_boot_nrets, __ATOMIC_ACQUIRE) < 6) return false;
    out->dev_idx = mesa_host_card - 1;
    out->drm_fd = (int)mesa_boot_rets[0];
    out->gbm = mesa_boot_rets[1];
    out->dpy = mesa_boot_rets[2];
    out->ctx = mesa_boot_rets[5];
    if (strstr(mesa_info_v.renderer, "llvmpipe") || strstr(mesa_info_v.renderer, "softpipe")) return false;
    return out->drm_fd >= 0 && out->gbm && out->dpy && out->ctx;
}

struct process *mesa_pinned_process_ref(uint32_t epoch) {
    uint64_t flags=spin_lock_irqsave(&mesa_host_proc_lock);
    struct process *p=epoch&&host_pinned&&epoch==mesa_epoch&&mesa_ready()?mesa_host_proc:NULL;
    if(p&&(!p->exiting&&!p->done))__atomic_add_fetch(&p->refs,1,__ATOMIC_ACQ_REL);else p=NULL;
    spin_unlock_irqrestore(&mesa_host_proc_lock,flags);return p;
}

static void *mesa_file_ref(int fd,uint32_t epoch) {
    uint64_t flags = spin_lock_irqsave(&mesa_host_proc_lock);
    struct process *p = mesa_host_proc;
    if (epoch && (!host_pinned || epoch!=mesa_epoch || !mesa_ready())) p=NULL;
    if (p) __atomic_add_fetch(&p->refs, 1, __ATOMIC_ACQ_REL);
    spin_unlock_irqrestore(&mesa_host_proc_lock, flags);
    if (!p) return NULL;
    struct ufile *f = fd_get(p, fd);
    void *lx = f ? vfs_ufile_lx(f) : NULL;
    if (f) ufile_put(f);
    proc_put(p);
    return lx;
}
void *mesa_host_drm_file(int fd) { return mesa_file_ref(fd,0); }
void *mesa_pinned_file_ref(int fd,uint32_t epoch) {
    return fd>=0 && epoch ? mesa_file_ref(fd,epoch) : NULL;
}
