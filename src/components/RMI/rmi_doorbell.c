// SPDX-License-Identifier: MIT
// Copyright (c) 2026 korbolajnennikolaj

#include "drivers/GPU/gpu_dmaview.h"
#include "rmi_internal.h"
#include "rmi_native.h"
#include "components/Interruptions/isr.h"
#include "components/Memory/heap.h"
#include "components/logger.h"
#include "components/Memory/pmm.h"
#include "kernel/proc/linux_abi.h"
#include "kernel/proc/process.h"
#include "kernel/scheduler/scheduler.h"

#include <string.h>

static uint32_t put_text(uint8_t *buf, uint32_t cap, const char *s) {
    if (!s) s = "";
    size_t n = strlen(s);
    if (n >= cap) n = cap ? cap - 1 : 0;
    if (n) memcpy(buf, s, n);
    if (cap) buf[n] = '\0';
    return cap ? (uint32_t)n + 1 : 0;
}

static int decode_args(const uint8_t *buf, uint32_t len, rmi_value_t *v, int max, int *n) {
    *n = 0;
    if (len == 0) return RMI_OK;
    int r = rmi_wire_decode(buf, len, v, max, n);
    if (r != RMI_OK) *n = 0;
    return r;
}

static void free_values(rmi_value_t *v, int n) {
    for (int i = 0; i < n; i++) rmi_value_free(&v[i]);
}

static struct rmi_servant *servant_of(struct process *p, rmi_space_t h, struct rmi_space **out_sp) {
    struct rmi_space *sp = rmi_space_ref(h);
    *out_sp = sp;
    if (!sp) return NULL;
    struct rmi_servant *srv = sp->srv;
    if (!srv || srv->proc != p || !srv->alive) return NULL;
    return srv;
}

static int handle(struct process *p, struct rmi_msg *m, uint8_t *buf) {
    rmi_principal_t who = RMI_PRINCIPAL_PID(p->pid);
    uint32_t cap = m->buf_cap < RMI_MSG_BUF_MAX ? m->buf_cap : RMI_MSG_BUF_MAX;
    uint32_t len = m->buf_len < cap ? m->buf_len : cap;
    rmi_value_t vals[RMI_MAX_ARGS + RMI_MAX_RET];
    memset(vals, 0, sizeof(vals));
    int n = 0;
    int r = RMI_OK;

    switch (m->op) {
        case RMI_OP_INFO:
            m->aux[0] = RMI_PROTO_VERSION;
            m->aux[1] = RMI_MSG_BUF_MAX;
            m->aux[2] = RMI_MAX_ARGS;
            m->aux[3] = RMI_MAX_RET;
            m->buf_len = put_text(buf, cap, rmi_version());
            break;

        case RMI_OP_LIST: {
            rmi_space_t ids[RMI_MAX_SPACES];
            int count = rmi_list_as((rmi_space_kind_t)m->aux[0], ids, RMI_MAX_SPACES, who);
            uint32_t bytes = (uint32_t)count * (uint32_t)sizeof(rmi_space_t);
            if (bytes > cap) bytes = cap;
            if (bytes) memcpy(buf, ids, bytes);
            m->buf_len = bytes;
            m->aux[0] = (uint64_t)count;
            break;
        }

        case RMI_OP_IMPORT: {
            char abs[RMI_PATH_MAX], cwd[PROC_PATH_MAX];
            proc_cwd_copy(p, cwd);
            const char *target = m->aux[0] == RMI_FILE ? m->path : m->name;
            if (m->aux[0] == RMI_FILE && m->path[0] != '/') {
                if (rmi_resolve_path(cwd, m->path, abs, sizeof(abs)) != RMI_OK) {
                    r = RMI_ERR_INVAL;
                    break;
                }
                target = abs;
            }
            m->space = rmi_import((rmi_space_kind_t)m->aux[0], target);
            if (!m->space) r = rmi_errno();
            break;
        }

        case RMI_OP_UNLOAD:
            r = rmi_unload(m->space);
            break;

        case RMI_OP_LOAD: {
            struct rmi_space *sp = rmi_space_ref(m->space);
            if (!sp) {
                r = RMI_ERR_NOENT;
                break;
            }
            if (who != RMI_PRINCIPAL_KERNEL && who != sp->owner && !rmi_is_servant(sp, who))
                r = RMI_ERR_PERM;
            else
                r = rmi_ensure_loaded(sp);
            rmi_space_unref(sp);
            break;
        }

        case RMI_OP_INFO_SPACE: {
            struct rmi_space_info info;
            struct rmi_space *vsp = rmi_space_ref(m->space);
            if (!vsp) {
                r = RMI_ERR_NOENT;
                break;
            }
            if (!rmi_space_visible(vsp, who)) {
                rmi_space_unref(vsp);
                r = RMI_ERR_PERM;
                break;
            }
            rmi_space_unref(vsp);
            r = rmi_info(m->space, &info);
            if (r == RMI_OK) {
                if (cap < sizeof(info)) r = RMI_ERR_TOOBIG;
                else {
                    memcpy(buf, &info, sizeof(info));
                    m->buf_len = (uint32_t)sizeof(info);
                }
            }
            break;
        }

        case RMI_OP_SYMBOLS: {
            struct rmi_space *vsp = rmi_space_ref(m->space);
            if (!vsp) {
                r = RMI_ERR_NOENT;
                break;
            }
            if (!rmi_space_visible(vsp, who)) {
                rmi_space_unref(vsp);
                r = RMI_ERR_PERM;
                break;
            }
            rmi_space_unref(vsp);
            int total = rmi_symbols(m->space, NULL, 0);
            if (total < 0) {
                r = total;
                break;
            }
            int max = (int)(cap / sizeof(struct rmi_sym_info));
            if (max > total) max = total;
            if (max > 0) rmi_symbols(m->space, (struct rmi_sym_info *)buf, max);
            m->buf_len = (uint32_t)max * (uint32_t)sizeof(struct rmi_sym_info);
            m->aux[0] = (uint64_t)total;
            break;
        }

        case RMI_OP_GET: {
            rmi_value_t v;
            r = rmi_get(m->space, m->name, &v);
            if (r == RMI_OK) {
                int bytes = rmi_wire_encode(buf, cap, &v, 1);
                rmi_value_free(&v);
                if (bytes < 0) r = bytes;
                else m->buf_len = (uint32_t)bytes;
            }
            break;
        }

        case RMI_OP_SET:
            r = decode_args(buf, len, vals, 1, &n);
            if (r == RMI_OK && n != 1) r = RMI_ERR_PROTO;
            if (r == RMI_OK) r = rmi_set(m->space, m->name, &vals[0]);
            break;

        case RMI_OP_VAR:
            if (len) {
                r = decode_args(buf, len, vals, 1, &n);
                if (r == RMI_OK && n != 1) r = RMI_ERR_PROTO;
            }
            if (r == RMI_OK) r = rmi_var(m->space, m->name, (rmi_type_t)m->aux[0], n ? &vals[0] : NULL, (int)m->aux[1]);
            break;

        case RMI_OP_BUFFER:
            r = rmi_buffer(m->space, m->name, (uint32_t)m->aux[0]);
            break;

        case RMI_OP_ACCESS:
            if ((int64_t)m->aux[0] < 0) {
                r = rmi_access_get(m->space, m->name);
                if (r >= 0) {
                    m->aux[1] = (uint64_t)(uint32_t)r;
                    r = RMI_OK;
                }
            } else {
                r = rmi_access_set(m->space, m->name, (int)m->aux[0]);
            }
            break;

        case RMI_OP_CALL: {
            r = decode_args(buf, len, vals, RMI_MAX_ARGS, &n);
            int nret = 0;
            int want = m->aux[0] > RMI_MAX_RET ? RMI_MAX_RET : (int)m->aux[0];
            if (r == RMI_OK) r = rmi_call(m->space, m->name, vals, n, vals + RMI_MAX_ARGS, want, &nret);
            free_values(vals, n);
            n = 0;
            if (r == RMI_OK) {
                int bytes = rmi_wire_encode(buf, cap, vals + RMI_MAX_ARGS, nret);
                if (bytes < 0) r = bytes;
                else {
                    m->buf_len = (uint32_t)bytes;
                    m->aux[1] = (uint64_t)nret;
                }
            }
            free_values(vals + RMI_MAX_ARGS, nret);
            break;
        }

        case RMI_OP_CALL_ASYNC: {
            r = decode_args(buf, len, vals, RMI_MAX_ARGS, &n);
            if (r != RMI_OK) break;
            struct rmi_space *sp = rmi_space_ref(m->space);
            if (!sp) {
                r = RMI_ERR_NOENT;
                break;
            }
            uint64_t fl = rmi_space_lock(sp);
            struct rmi_symbol *sym = rmi_sym_find_kind(sp, m->name, RMI_SYM_FUNC);
            if (!sym) r = RMI_ERR_NOENT;
            else if (rmi_access_check(sym, who, false) != RMI_OK) r = RMI_ERR_ACCESS;
            rmi_space_unlock(sp, fl);
            if (r == RMI_OK) {
                int64_t id = rmi_future_start(sp, m->name, who, vals, n, NULL, NULL, NULL, 0, p);
                if (id < 0) r = (int)id;
                else m->aux[0] = (uint64_t)id;
            }
            rmi_space_unref(sp);
            break;
        }

        case RMI_OP_FUTURE_WAIT: {
            int nret = 0;
            r = rmi_future_wait_id((int64_t)m->aux[0], who, m->timeout_ms, vals, RMI_MAX_RET, &nret);
            if (r == RMI_OK) {
                int bytes = rmi_wire_encode(buf, cap, vals, nret);
                if (bytes < 0) r = bytes;
                else {
                    m->buf_len = (uint32_t)bytes;
                    m->aux[1] = (uint64_t)nret;
                }
            }
            free_values(vals, nret);
            break;
        }

        case RMI_OP_FUTURE_CANCEL:
            r = rmi_future_cancel_id((int64_t)m->aux[0], who);
            break;

        case RMI_OP_EXPORT: {
            struct rmi_space *sp = rmi_space_ref(m->space);
            if (!sp) {
                LOG_WARNING("rmi: export '%s': space %llu not found", m->name, (unsigned long long)m->space);
                r = RMI_ERR_NOENT;
                break;
            }
            int allowed = 0;
            uint64_t fl = rmi_space_lock(sp);
            struct rmi_servant *cur = sp->srv;
            int mine = cur && cur->alive && cur->proc == p;
            int taken = cur && cur->alive && cur->proc != p;
            int owner = sp->owner == who;
            rmi_space_unlock(sp, fl);
            allowed = owner || mine;
            if (allowed && !mine && taken) allowed = 0;
            if (allowed && !mine && !rmi_servant_attach(sp, p)) allowed = 0;
            if (!allowed) {
                LOG_WARNING("rmi: export '%s' into '%s' denied (kind %d, srv %p, caller %d)", m->name, sp->name,
                            sp->kind, (void *)cur, (int)(who >> 32));
                rmi_space_unref(sp);
                r = RMI_ERR_PERM;
                break;
            }
            r = rmi_export_servant(m->space, m->name, who, len ? (const char *)buf : NULL);
            if (r != RMI_OK)
                LOG_WARNING("rmi: export '%s' into '%s' failed (%s)", m->name, sp->name, rmi_strerror(r));
            rmi_space_unref(sp);
            m->buf_len = 0;
            break;
        }

        case RMI_OP_ATTACH: {
            struct rmi_space *sp = rmi_space_by_name(m->name, p);
            if (!sp) {
                r = RMI_ERR_NOENT;
                break;
            }
            if (sp->kind == RMI_NAMED) {
                rmi_space_unref(sp);
                r = RMI_ERR_PERM;
                break;
            }
            rmi_space_t h = rmi_space_handle(sp);
            for (int w = 0; w < 200 && rmi_servant_spawning(sp); w++) scheduler_sleep_ms(10);
            uint64_t fl = rmi_space_lock(sp);
            struct rmi_servant *cur = sp->srv;
            int mine = cur && cur->alive && cur->proc == p;
            int taken = cur && cur->alive && cur->proc != p;
            rmi_space_unlock(sp, fl);
            int allowed = (who == RMI_PRINCIPAL_KERNEL) || (who == sp->owner) || mine;
            if (!allowed && taken) allowed = 0;
            if (!allowed) {
                rmi_space_unref(sp);
                r = RMI_ERR_PERM;
                break;
            }
            struct rmi_servant *srv = rmi_servant_attach(sp, p);
            rmi_space_unref(sp);
            if (!srv) r = RMI_ERR_ACCESS;
            else m->space = h;
            break;
        }

        case RMI_OP_SCRIPT_ATTACH: {
            struct rmi_space *sp = rmi_space_by_name(m->name, p);
            if (!sp) {
                r = RMI_ERR_NOENT;
                break;
            }
            if (sp->kind == RMI_NAMED || !rmi_script_lang(sp->lang)) {
                rmi_space_unref(sp);
                r = RMI_ERR_PERM;
                break;
            }
            for (int w = 0; w < 200 && rmi_servant_spawning(sp); w++) scheduler_sleep_ms(10);
            uint64_t fl = rmi_space_lock(sp);
            struct rmi_servant *cur = sp->srv;
            bool mine = cur && cur->alive && cur->proc == p;
            bool taken = cur && cur->alive && cur->attached && cur->proc != p;
            rmi_space_unlock(sp, fl);
            if (taken || (!mine && who != RMI_PRINCIPAL_KERNEL && who != sp->owner)) {
                rmi_space_unref(sp);
                r = RMI_ERR_ACCESS;
                break;
            }
            rmi_space_t h = rmi_space_handle(sp);
            r = rmi_script_attach(sp, p);
            if (r == RMI_OK) m->space = h;
            rmi_space_unref(sp);
            break;
        }

        case RMI_OP_SCRIPT_SERVE:
            r = RMI_ERR_NOSYS;
            break;

        case RMI_OP_DETACH: {
            struct rmi_space *sp = NULL;
            struct rmi_servant *srv = servant_of(p, m->space, &sp);
            if (!srv) {
                r = sp ? RMI_ERR_PERM : RMI_ERR_NOENT;
                rmi_space_unref(sp);
                break;
            }
            rmi_servant_detach(srv);
            rmi_space_unref(sp);
            break;
        }

        case RMI_OP_RECV: {
            struct rmi_space *sp = NULL;
            struct rmi_servant *srv = servant_of(p, m->space, &sp);
            if (!srv) {
                r = sp ? RMI_ERR_PERM : RMI_ERR_NOENT;
                rmi_space_unref(sp);
                break;
            }
            r = rmi_servant_recv(srv, m->timeout_ms, m, buf, cap);
            rmi_space_unref(sp);
            break;
        }

        case RMI_OP_REPLY: {
            struct rmi_space *sp = NULL;
            struct rmi_servant *srv = servant_of(p, m->space, &sp);
            if (!srv) {
                r = sp ? RMI_ERR_PERM : RMI_ERR_NOENT;
                rmi_space_unref(sp);
                break;
            }
            r = rmi_servant_reply(srv, (uint32_t)m->aux[1], (int)m->aux[0], buf, len);
            rmi_space_unref(sp);
            break;
        }

        case RMI_OP_PUBLISH:
            r = decode_args(buf, len, vals, RMI_MAX_ARGS, &n);
            if (r == RMI_OK) r = rmi_publish(m->space, m->name, vals, n);
            break;

        case RMI_OP_SUBSCRIBE: {
            struct rmi_space *sp = rmi_space_ref(m->space);
            if (!sp) {
                r = RMI_ERR_NOENT;
                break;
            }
            uint64_t f = spin_lock_irqsave(&rmi_lock);
            uint64_t g = rmi_space_lock(sp);
            struct rmi_symbol *ev = rmi_sym_find_kind(sp, m->name, RMI_SYM_EVENT);
            if (!ev && rmi_may_add(sp, who))
                ev = rmi_sym_add(sp, m->name, RMI_SYM_EVENT, RMI_NIL, rmi_access_default_for(sp), who);
            int id = ev ? rmi_event_subscribe(sp, ev, who, NULL, NULL, NULL, 0, p) : RMI_ERR_NOENT;
            rmi_space_unlock(sp, g);
            spin_unlock_irqrestore(&rmi_lock, f);
            rmi_space_unref(sp);
            if (id > 0) {
                m->aux[0] = (uint64_t)id;
                r = RMI_OK;
            } else {
                r = id;
            }
            break;
        }

        case RMI_OP_UNSUBSCRIBE:
            r = rmi_unsubscribe(m->space, m->name, (int)m->aux[0]);
            break;

        case RMI_OP_POLL_EVENT: {
            char name[RMI_NAME_MAX];
            uint8_t *data = NULL;
            uint32_t dlen = 0;
            int nargs = 0, sid = 0;
            m->buf_len = 0;
            r = rmi_event_poll((int)m->aux[0], who, m->timeout_ms, m->buf ? cap : 0,
                               name, &data, &dlen, &nargs, &sid);
            if (r == RMI_OK) {
                strncpy(m->name, name, sizeof(m->name) - 1);
                m->name[sizeof(m->name) - 1] = '\0';
                if (dlen) memcpy(buf, data, dlen);
                m->buf_len = dlen;
                m->aux[0] = (uint64_t)sid;
                m->aux[1] = (uint64_t)nargs;
            }
            kfree(data);
            break;
        }

        case RMI_OP_DESCRIBE: {
            struct rmi_space *vsp = rmi_space_ref(m->space);
            if (!vsp) {
                r = RMI_ERR_NOENT;
                break;
            }
            if (!rmi_space_visible(vsp, who)) {
                rmi_space_unref(vsp);
                r = RMI_ERR_PERM;
                break;
            }
            rmi_space_unref(vsp);
            r = rmi_describe(m->space, (char *)buf, cap);
            if (r >= 0) {
                m->buf_len = (uint32_t)r + 1;
                r = RMI_OK;
            }
            break;
        }

        case RMI_OP_PARSE: {
            if (!len) {
                r = RMI_ERR_INVAL;
                break;
            }
            char abs[RMI_PATH_MAX], cwd[PROC_PATH_MAX];
            proc_cwd_copy(p, cwd);
            const char *base = m->path;
            if (m->path[0] && m->path[0] != '/') {
                if (rmi_resolve_path(cwd, m->path, abs, sizeof(abs)) != RMI_OK) {
                    r = RMI_ERR_INVAL;
                    break;
                }
                base = abs;
            } else if (!m->path[0]) {
                base = cwd;
            }
            rmi_space_t h = rmi_parse(m->name[0] ? m->name : NULL, (const char *)buf, base);
            if (!h) r = rmi_errno();
            else m->space = h;
            break;
        }

        case RMI_OP_CHECK: {
            char err[160];
            rmi_check_text(len ? (const char *)buf : NULL, err, sizeof(err));
            m->buf_len = put_text(buf, cap, err);
            break;
        }

        case RMI_OP_MAP: {
            struct rmi_space *sp = rmi_space_ref(m->space);
            if (!sp) {
                r = RMI_ERR_NOENT;
                break;
            }
            uint64_t f = rmi_space_lock(sp);
            struct rmi_symbol *sym = rmi_sym_find_kind(sp, m->name, RMI_SYM_VAR);
            if (!sym || !(sym->flags & RMI_SYM_SHARED)) r = RMI_ERR_NOENT;
            else if (rmi_access_check(sym, who, true) != RMI_OK) r = RMI_ERR_ACCESS;
            else r = rmi_shm_map_fd(sym, p);
            rmi_space_unlock(sp, f);
            rmi_space_unref(sp);
            if (r >= 0) {
                m->aux[0] = (uint64_t)r;
                r = RMI_OK;
            }
            break;
        }

        case RMI_OP_BUFFER_PTR:
            r = RMI_ERR_PERM;
            break;

        case RMI_OP_VM_MAP: {
            uint64_t len = m->aux[0];
            if (!len || (len & (PAGE_SIZE - 1)) || len > (1ULL << 30)) {
                r = RMI_ERR_INVAL;
                break;
            }
            uint64_t addr = 0;
            int mr = mm_map(&p->mm, 0, len, LX_PROT_READ | LX_PROT_WRITE,
                            LX_MAP_PRIVATE | LX_MAP_ANONYMOUS, NULL, 0, 0, &addr);
            if (mr) {
                r = RMI_ERR_NOMEM;
                break;
            }
            m->aux[0] = addr;
            break;
        }

        case RMI_OP_VM_UNMAP: {
            uint64_t addr = m->aux[0];
            uint64_t len = m->aux[1];
            if (!addr || addr >= USER_LIMIT || !len || (addr & (PAGE_SIZE - 1)) || (len & (PAGE_SIZE - 1)) ||
                len > USER_LIMIT - addr) {
                r = RMI_ERR_INVAL;
                break;
            }
            int mr = mm_unmap(&p->mm, addr, len);
            if (mr) r = mr == -LX_EBUSY ? RMI_ERR_BUSY : RMI_ERR_INVAL;
            break;
        }

        case RMI_OP_EXIT:
            kfree(buf);
            proc_exit_group((int)(m->aux[0] & 0xFF));
            break;

        case RMI_OP_SLEEP:
            scheduler_sleep_ms(m->aux[0]);
            break;

        case RMI_OP_YIELD:
            scheduler_yield();
            break;

        default:
            r = RMI_ERR_INVAL;
    }

    free_values(vals, n);
    return r;
}

static bool op_returns_data(uint32_t op) {
    switch (op) {
        case RMI_OP_INFO:
        case RMI_OP_LIST:
        case RMI_OP_INFO_SPACE:
        case RMI_OP_SYMBOLS:
        case RMI_OP_GET:
        case RMI_OP_CALL:
        case RMI_OP_FUTURE_WAIT:
        case RMI_OP_RECV:
        case RMI_OP_POLL_EVENT:
        case RMI_OP_DESCRIBE:
        case RMI_OP_CHECK:
            return true;
        default:
            return false;
    }
}

long rmi_doorbell(struct registers *r) {
    struct process *p = proc_current();
    if (!p || p->abi != PROC_ABI_RMI) return RMI_ERR_PERM;

    struct rmi_msg m;
    if (copy_from_user(&m, r->rdi, sizeof(m))) return RMI_ERR_INVAL;
    if (m.ver != RMI_MSG_VERSION) return RMI_ERR_INVAL;
    if (m.op >= RMI_OP_THREAD_CREATE && m.op <= RMI_OP_THREAD_CANCELLED)
        return rmi_native_dispatch(p, &m);
    if (m.op == RMI_OP_GPU_DMA_VIEW) return gpu_dmaview_dispatch(p, &m);
    if (m.op == RMI_OP_SHARED_VIEW) return rmi_shared_dispatch(p, &m);
    if (m.op >= RMI_OP_STREAM_CREATE && m.op <= RMI_OP_STREAM_CLOSE)
        return rmi_stream_dispatch(p, &m);
    if (m.op > RMI_OP_FUTURE_CANCEL) return RMI_ERR_NOSYS; /* includes reserved gaps */
    if (m.buf_len > RMI_MSG_BUF_MAX) return RMI_ERR_TOOBIG;
    m.name[sizeof(m.name) - 1] = '\0';
    m.path[sizeof(m.path) - 1] = '\0';

    uint32_t cap = m.buf_cap < RMI_MSG_BUF_MAX ? m.buf_cap : RMI_MSG_BUF_MAX;
    uint32_t len = m.buf_len < cap ? m.buf_len : cap;
    uint32_t need = op_returns_data(m.op) ? cap : len;
    uint8_t *buf = kmalloc((size_t)need + 1);
    if (!buf) return RMI_ERR_NOMEM;
    buf[len] = '\0';
    if (len && (!m.buf || copy_from_user(buf, m.buf, len))) {
        kfree(buf);
        return RMI_ERR_INVAL;
    }

    m.status = handle(p, &m, buf);

    if (m.buf_len > cap) m.buf_len = cap;
    if (m.buf && m.buf_len && copy_to_user(m.buf, buf, m.buf_len)) {
        kfree(buf);
        return RMI_ERR_INVAL;
    }
    kfree(buf);
    if (copy_to_user(r->rdi, &m, sizeof(m))) return RMI_ERR_INVAL;
    return m.status;
}
