// SPDX-License-Identifier: MIT
// Copyright (c) 2026 korbolajnennikolaj

#include "rmi_internal.h"
#include "rmi_spaces.h"
#include "components/Memory/heap.h"
#include "components/logger.h"
#include "kernel/proc/linux_abi.h"
#include "kernel/proc/process.h"
#include "kernel/proc/vfs.h"
#include "kernel/programs/service_root_fs.h"
#include "kernel/rootfs.h"
#include "kernel/scheduler/scheduler.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

spinlock_t rmi_lock = SPINLOCK_INIT;

static struct rmi_space *spaces[RMI_MAX_SPACES];
static uint32_t space_gen[RMI_MAX_SPACES];
static int rmi_ready;
static int boot_error;

int rmi_set_error(int err) {
    struct task *t = current_task();
    if (t) t->err_no = err;
    else boot_error = err;
    return err;
}

int rmi_errno(void) {
    struct task *t = current_task();
    return t ? t->err_no : boot_error;
}

rmi_principal_t rmi_principal_current(void) {
    struct task *t = current_task();
    if (!t) return RMI_PRINCIPAL_KERNEL;
    if (t->proc) return RMI_PRINCIPAL_PID(((struct process *)t->proc)->pid);
    uint64_t f = spin_lock_irqsave(&rmi_lock);
    struct rmi_host *h = rmi_host_for_task(t);
    rmi_principal_t p = h ? h->principal : RMI_PRINCIPAL_KERNEL;
    spin_unlock_irqrestore(&rmi_lock, f);
    return p;
}

int rmi_access_check(const struct rmi_symbol *sym, rmi_principal_t who, bool write) {
    if (who == RMI_PRINCIPAL_KERNEL) return RMI_OK;
    if (who == sym->owner && (sym->access & (write ? RMI_OWNER_WRITE : RMI_OWNER_READ))) return RMI_OK;
    if (sym->access & (write ? RMI_PUBLIC_WRITE : RMI_PUBLIC_READ)) return RMI_OK;
    return RMI_ERR_ACCESS;
}

bool rmi_is_servant(struct rmi_space *sp, rmi_principal_t who) {
    if (!sp || who == RMI_PRINCIPAL_KERNEL) return false;
    if (sp->rt && sp->rt->principal == who) return true;
    if (sp->srv && sp->srv->proc && RMI_PRINCIPAL_PID(sp->srv->proc->pid) == who) return true;
    return false;
}

int rmi_access_default_for(struct rmi_space *sp) {
    return sp->default_access;
}

struct rmi_space *rmi_space_deref(rmi_space_t h) {
    if (!h) return NULL;
    uint32_t idx = (uint32_t)(h & 0xFFFFFFFFu);
    uint32_t gen = (uint32_t)(h >> 32);
    if (idx == 0 || idx > RMI_MAX_SPACES) return NULL;
    struct rmi_space *sp = spaces[idx - 1];
    if (!sp || sp->dead || sp->gen != gen) return NULL;
    return sp;
}

rmi_space_t rmi_space_handle(struct rmi_space *sp) {
    if (!sp || sp->index < 0) return 0;
    return (rmi_space_t)(sp->index + 1) | ((rmi_space_t)sp->gen << 32);
}

struct rmi_space *rmi_space_new(int kind, const char *name, rmi_principal_t owner) {
    struct rmi_space *sp = kmalloc(sizeof(*sp));
    if (!sp) return NULL;
    memset(sp, 0, sizeof(*sp));
    spin_lock_init(&sp->lock);
    sp->index = -1;
    sp->kind = kind;
    sp->owner = owner;
    sp->refs = 1;
    /* NAMED spaces are kernel-owned and read-only to user processes; user
     * FILE/GLOBAL spaces used to default to PUBLIC_RW, which let every
     * process overwrite another process' data.  The owner still has full
     * access (PUBLIC_READ includes OWNER_RW) and can grant PUBLIC_RW
     * explicitly where sharing is intended. */
    sp->default_access = RMI_ACCESS_PUBLIC_READ;
    strncpy(sp->name, name ? name : "", sizeof(sp->name) - 1);
    return sp;
}

int rmi_space_add(struct rmi_space *sp) {
    uint64_t f = spin_lock_irqsave(&rmi_lock);
    int idx = -1;
    for (int i = 0; i < RMI_MAX_SPACES; i++) {
        if (!spaces[i]) {
            idx = i;
            break;
        }
    }
    if (idx < 0) {
        spin_unlock_irqrestore(&rmi_lock, f);
        return RMI_ERR_NOSPACE;
    }
    sp->index = idx;
    sp->gen = ++space_gen[idx];
    spaces[idx] = sp;
    spin_unlock_irqrestore(&rmi_lock, f);
    return RMI_OK;
}

void rmi_space_empty(struct rmi_space *sp) {
    for (int i = 0; i < sp->nsyms; i++) {
        struct rmi_symbol *sym = &sp->syms[i];
        if (sym->flags & RMI_SYM_SHARED) rmi_shm_destroy(sym);
        rmi_value_free(&sym->val);
    }
    kfree(sp->syms);
    sp->syms = NULL;
    sp->nsyms = sp->cap = 0;
}

static void rmi_space_free(struct rmi_space *sp) {
    rmi_servant_release(sp);
    rmi_space_empty(sp);
    kfree(sp);
}

void rmi_space_release(struct rmi_space *sp) {
    if (!sp) return;
    uint64_t f = spin_lock_irqsave(&rmi_lock);
    int last = (--sp->refs == 0);
    if (sp->index >= 0 && spaces[sp->index] == sp) spaces[sp->index] = NULL;
    sp->index = -1;
    sp->dead = 1;
    spin_unlock_irqrestore(&rmi_lock, f);
    if (last) rmi_space_free(sp);
}

struct rmi_space *rmi_space_ref(rmi_space_t h) {
    uint64_t f = spin_lock_irqsave(&rmi_lock);
    struct rmi_space *sp = rmi_space_ref_locked(h);
    spin_unlock_irqrestore(&rmi_lock, f);
    return sp;
}

void rmi_space_unref(struct rmi_space *sp) {
    if (!sp) return;
    uint64_t f = spin_lock_irqsave(&rmi_lock);
    int last = (--sp->refs == 0);
    spin_unlock_irqrestore(&rmi_lock, f);
    if (last) rmi_space_free(sp);
}

static struct rmi_space *rmi_space_find(int kind, const char *name, const char *path) {
    for (int i = 0; i < RMI_MAX_SPACES; i++) {
        struct rmi_space *sp = spaces[i];
        if (!sp || (kind && sp->kind != kind)) continue;
        if (path && path[0]) {
            if (sp->kind == RMI_FILE && strcmp(sp->path, path) == 0) return sp;
        } else if (name && strcmp(sp->name, name) == 0) {
            return sp;
        }
    }
    return NULL;
}

struct rmi_space *rmi_space_by_name(const char *name) {
    if (!name) return NULL;
    uint64_t f = spin_lock_irqsave(&rmi_lock);
    struct rmi_space *sp = rmi_space_find(0, name, NULL);
    if (sp) sp->refs++;
    spin_unlock_irqrestore(&rmi_lock, f);
    return sp;
}

int rmi_host_space_users(struct rmi_host *h) {
    if (!h) return 0;
    uint64_t f = spin_lock_irqsave(&rmi_lock);
    int n = 0;
    for (int i = 0; i < RMI_MAX_SPACES; i++) {
        struct rmi_space *sp = spaces[i];
        if (!sp) continue;
        uint64_t g = rmi_space_lock(sp);
        if (sp->rt == h) n++;
        rmi_space_unlock(sp, g);
    }
    spin_unlock_irqrestore(&rmi_lock, f);
    return n;
}

/* The interpreter behind script host h is going away (its lua_State is
 * closed, the MicroPython heap is freed).  A symbol must not keep the
 * callback number it had there: the host slot is reused by the next script
 * and a call would then look the number up in that script's state.  What h
 * implemented is unimplemented from here on; a space whose servant ran in
 * h is unloaded, so its next use loads the servant again. */
void rmi_spaces_detach_host(struct rmi_host *h) {
    if (!h) return;
    uint64_t f = spin_lock_irqsave(&rmi_lock);
    for (int i = 0; i < RMI_MAX_SPACES; i++) {
        struct rmi_space *sp = spaces[i];
        if (!sp) continue;
        uint64_t g = rmi_space_lock(sp);
        for (int j = 0; j < sp->nsyms; j++) {
            struct rmi_symbol *sym = &sp->syms[j];
            if (sym->rt != h) continue;
            sym->rt = NULL;
            sym->cb = 0;
            if (sym->host == RMI_HOST_SCRIPT) sym->host = RMI_HOST_NONE;
        }
        if (sp->rt == h) {
            sp->rt = NULL;
            sp->loaded = 0;
        }
        rmi_space_unlock(sp, g);
    }
    spin_unlock_irqrestore(&rmi_lock, f);
}

struct rmi_symbol *rmi_sym_find(struct rmi_space *sp, const char *name) {
    for (int i = 0; i < sp->nsyms; i++)
        if (strcmp(sp->syms[i].name, name) == 0) return &sp->syms[i];
    return NULL;
}

struct rmi_symbol *rmi_sym_find_kind(struct rmi_space *sp, const char *name, int kind) {
    struct rmi_symbol *any = NULL;
    for (int i = 0; i < sp->nsyms; i++) {
        struct rmi_symbol *s = &sp->syms[i];
        if (strcmp(s->name, name) != 0) continue;
        if (s->kind == kind) return s;
        if (!any) any = s;
    }
    return any;
}

struct rmi_symbol *rmi_sym_add(struct rmi_space *sp, const char *name, int kind, int type, int access,
                               rmi_principal_t owner) {
    if (!name || !name[0] || strlen(name) >= RMI_NAME_MAX || sp->nsyms >= RMI_MAX_SYMS) return NULL;
    if (sp->nsyms == sp->cap) {
        int ncap = sp->cap ? sp->cap * 2 : 8;
        struct rmi_symbol *ns = krealloc(sp->syms, (size_t)ncap * sizeof(*ns));
        if (!ns) return NULL;
        sp->syms = ns;
        sp->cap = ncap;
    }
    struct rmi_symbol *sym = &sp->syms[sp->nsyms++];
    memset(sym, 0, sizeof(*sym));
    strncpy(sym->name, name, sizeof(sym->name) - 1);
    sym->kind = (uint8_t)kind;
    sym->type = (uint8_t)type;
    sym->access = access ? access : rmi_access_default_for(sp);
    sym->owner = owner;
    rmi_value_clear(&sym->val);
    sym->val.type = (uint8_t)type;
    return sym;
}

int rmi_sym_remove(struct rmi_space *sp, struct rmi_symbol *sym) {
    int idx = (int)(sym - sp->syms);
    if (idx < 0 || idx >= sp->nsyms) return RMI_ERR_INVAL;
    if (sym->flags & RMI_SYM_SHARED) rmi_shm_destroy(sym);
    rmi_value_free(&sym->val);
    memmove(sp->syms + idx, sp->syms + idx + 1, (size_t)(sp->nsyms - idx - 1) * sizeof(*sym));
    sp->nsyms--;
    return RMI_OK;
}

static bool name_ok(const char *s) {
    if (!s || !*s) return false;
    for (const char *p = s; *p; p++) {
        char c = *p;
        bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '.';
        if (!ok) return false;
    }
    return true;
}

int rmi_coerce(const rmi_value_t *src, int type, rmi_value_t *out) {
    if (!src) {
        memset(out, 0, sizeof(*out));
        out->type = (uint8_t)type;
        return RMI_OK;
    }
    if (src->type == type || type == RMI_NIL) return rmi_value_dup(src, out);
    memset(out, 0, sizeof(*out));
    out->type = (uint8_t)type;
    switch (type) {
        case RMI_BOOL:
            if (src->type != RMI_INT && src->type != RMI_FLOAT) return RMI_ERR_INVAL;
            out->u.i = src->type == RMI_INT ? src->u.i != 0 : src->u.f != 0.0;
            return RMI_OK;
        case RMI_INT:
            if (src->type == RMI_FLOAT) out->u.i = (int64_t)src->u.f;
            else if (src->type == RMI_BOOL) out->u.i = src->u.i;
            else return RMI_ERR_INVAL;
            return RMI_OK;
        case RMI_FLOAT:
            if (src->type == RMI_INT || src->type == RMI_BOOL) out->u.f = (double)src->u.i;
            else return RMI_ERR_INVAL;
            return RMI_OK;
        case RMI_STR:
            if (src->type == RMI_BYTES) {
                uint32_t n = src->u.b.len;
                char *p = kmalloc((size_t)n + 1);
                if (!p) return RMI_ERR_NOMEM;
                if (n) memcpy(p, src->u.b.data, n);
                p[n] = '\0';
                out->u.s = p;
                out->u.b.len = n;
                return RMI_OK;
            }
            return RMI_ERR_INVAL;
        case RMI_BYTES:
            if (src->type == RMI_STR) {
                uint32_t n = src->u.b.len ? src->u.b.len : (uint32_t)strlen(src->u.s);
                uint8_t *p = n ? kmalloc(n) : NULL;
                if (n && !p) return RMI_ERR_NOMEM;
                if (n) memcpy(p, src->u.s, n);
                out->u.b.data = p;
                out->u.b.len = n;
                return RMI_OK;
            }
            return RMI_ERR_INVAL;
        default: return RMI_ERR_INVAL;
    }
}

const char *rmi_dir_of(const char *path, char *dir, size_t cap) {
    const char *slash = strrchr(path, '/');
    if (!slash) {
        strncpy(dir, ".", cap - 1);
        dir[cap - 1] = '\0';
    } else {
        size_t n = (size_t)(slash - path);
        if (n == 0) n = 1;
        if (n >= cap) n = cap - 1;
        memcpy(dir, path, n);
        dir[n] = '\0';
    }
    return dir;
}

int rmi_resolve_path(const char *base, const char *path, char *out, size_t cap) {
    if (!path || !out || cap == 0) return RMI_ERR_INVAL;
    if (path[0] == '/' || !base || !base[0]) {
        if (strlen(path) >= cap) return RMI_ERR_TOOBIG;
        strcpy(out, path);
        return RMI_OK;
    }
    /* a directory that ends with a slash (the root) takes no second one */
    size_t bl = strlen(base);
    int n = snprintf(out, cap, "%s%s%s", base, base[bl - 1] == '/' ? "" : "/", path);
    if (n < 0 || (size_t)n >= cap) return RMI_ERR_TOOBIG;
    return RMI_OK;
}

int rmi_read_file(const char *path, char **out, size_t *len) {
    if (!path || !out) return RMI_ERR_INVAL;
    *out = NULL;
    if (len) *len = 0;
    char norm[FS_MAX_PATH];
    if (!path[0] || strlen(path) >= sizeof(norm)) return RMI_ERR_TOOBIG;
    rootfs_normalize_path(path, norm, sizeof(norm));
    struct ufile *f = NULL;
    int r = vfs_open(norm, LX_O_RDONLY, 0, &f);
    if (r) return r == -LX_ENOENT ? RMI_ERR_NOENT : r == -LX_EACCES ? RMI_ERR_ACCESS : RMI_ERR_IO;
    struct lx_stat st;
    uint64_t size = 0;
    if (f->ops && f->ops->stat && f->ops->stat(f, &st) == 0) {
        if (st.st_mode & LX_S_IFDIR) {
            ufile_put(f);
            return RMI_ERR_INVAL;
        }
        size = st.st_size;
    }
    if (size > RMI_SCRIPT_MAX) {
        ufile_put(f);
        return RMI_ERR_TOOBIG;
    }
    size_t cap = (size_t)size + 1 > 4096 ? (size_t)size + 1 : 4096;
    char *buf = kmalloc(cap);
    if (!buf) {
        ufile_put(f);
        return RMI_ERR_NOMEM;
    }
    size_t got = 0;
    for (;;) {
        if (got + 1 >= cap) {
            if (cap >= RMI_SCRIPT_MAX + 1) {
                kfree(buf);
                ufile_put(f);
                return RMI_ERR_TOOBIG;
            }
            size_t ncap = cap * 2;
            if (ncap > RMI_SCRIPT_MAX + 1) ncap = RMI_SCRIPT_MAX + 1;
            char *nb = krealloc(buf, ncap);
            if (!nb) {
                kfree(buf);
                ufile_put(f);
                return RMI_ERR_NOMEM;
            }
            buf = nb;
            cap = ncap;
        }
        uint64_t n = cap - got - 1;
        int64_t rd = f->ops->pread ? f->ops->pread(f, buf + got, n, got)
                                   : f->ops->read ? f->ops->read(f, buf + got, n) : -1;
        if (rd < 0) {
            kfree(buf);
            ufile_put(f);
            return RMI_ERR_IO;
        }
        if (rd == 0) break;
        got += (size_t)rd;
    }
    ufile_put(f);
    buf[got] = '\0';
    *out = buf;
    if (len) *len = got;
    return RMI_OK;
}

static rmi_space_t rmi_no_space(int err) {
    rmi_set_error(err);
    return 0;
}

static rmi_space_t import_file(const char *path, rmi_principal_t who, int depth) {
    char norm[RMI_PATH_MAX];
    if (rootfs_is_mounted()) rootfs_normalize_path(path, norm, sizeof(norm));
    else snprintf(norm, sizeof(norm), "%s", path);

    uint64_t f = spin_lock_irqsave(&rmi_lock);
    struct rmi_space *have = rmi_space_find(RMI_FILE, NULL, norm);
    if (have) {
        rmi_space_t h = rmi_space_handle(have);
        spin_unlock_irqrestore(&rmi_lock, f);
        return h;
    }
    spin_unlock_irqrestore(&rmi_lock, f);

    char *text = NULL;
    size_t len = 0;
    int r = rmi_read_file(norm, &text, &len);
    if (r < 0) return rmi_no_space(r);
    char dir[RMI_PATH_MAX];
    rmi_dir_of(norm, dir, sizeof(dir));
    rmi_space_t h = depth >= RMI_IMPORT_DEPTH_MAX ? (rmi_set_error(RMI_ERR_LOOP), (rmi_space_t)0)
                                                : rmi_parse_depth(NULL, text, dir, depth + 1);
    kfree(text);
    if (!h) return 0;
    struct rmi_space *sp = rmi_space_ref(h);
    if (sp) {
        uint64_t g = rmi_space_lock(sp);
        snprintf(sp->path, sizeof(sp->path), "%s", norm);
        rmi_space_unlock(sp, g);
        rmi_space_unref(sp);
    }
    (void)who;
    return h;
}

rmi_space_t rmi_import(rmi_space_kind_t kind, const char *name_or_path) {
    return rmi_import_depth(kind, name_or_path, 0);
}

rmi_space_t rmi_import_depth(rmi_space_kind_t kind, const char *name_or_path, int depth) {
    if (!name_or_path || !name_or_path[0]) return rmi_no_space(RMI_ERR_INVAL);
    rmi_principal_t who = rmi_principal_current();
    if (kind == RMI_NAMED) {
        uint64_t f = spin_lock_irqsave(&rmi_lock);
        struct rmi_space *sp = rmi_space_find(RMI_NAMED, name_or_path, NULL);
        rmi_space_t h = sp ? rmi_space_handle(sp) : 0;
        spin_unlock_irqrestore(&rmi_lock, f);
        if (!h) return rmi_no_space(RMI_ERR_NOENT);
        return h;
    }
    if (kind == RMI_GLOBAL) {
        if (!name_ok(name_or_path)) return rmi_no_space(RMI_ERR_INVAL);
        uint64_t f = spin_lock_irqsave(&rmi_lock);
        struct rmi_space *sp = rmi_space_find(RMI_GLOBAL, name_or_path, NULL);
        if (sp) {
            rmi_space_t h = rmi_space_handle(sp);
            spin_unlock_irqrestore(&rmi_lock, f);
            return h;
        }
        spin_unlock_irqrestore(&rmi_lock, f);
        struct rmi_space *ns = rmi_space_new(RMI_GLOBAL, name_or_path, who);
        if (!ns) return rmi_no_space(RMI_ERR_NOMEM);
        int r = rmi_space_add(ns);
        if (r < 0) {
            rmi_space_release(ns);
            return rmi_no_space(r);
        }
        LOG_DEBUG("rmi: global space '%s' reserved", name_or_path);
        return rmi_space_handle(ns);
    }
    if (kind == RMI_FILE) return import_file(name_or_path, who, depth);
    return rmi_no_space(RMI_ERR_INVAL);
}

static void unload_space(struct rmi_space *sp) {
    rmi_servant_stop(sp);
    struct rmi_host *rt = sp->rt;
    if (rt) {
        /* The callbacks are released after the lock: releasing runs code of
         * the interpreter, which must not happen with a spin lock held. */
        int cbs[RMI_MAX_SYMS];
        int ncbs = 0;
        uint64_t g = rmi_space_lock(sp);
        for (int i = 0; i < sp->nsyms; i++) {
            struct rmi_symbol *sym = &sp->syms[i];
            if (sym->rt != rt) continue;
            if (sym->host == RMI_HOST_SCRIPT && sym->cb > 0 && ncbs < RMI_MAX_SYMS) cbs[ncbs++] = sym->cb;
            sym->rt = NULL;
            sym->cb = 0;
            if (sym->host == RMI_HOST_SCRIPT) sym->host = RMI_HOST_NONE;
        }
        sp->rt = NULL;
        rmi_space_unlock(sp, g);
        for (int i = 0; i < ncbs; i++) rmi_script_release(rt, cbs[i]);
        if (!rt->ops->singleton || rmi_host_space_users(rt) == 0) rmi_host_destroy(rt);
    }
    uint64_t g = rmi_space_lock(sp);
    sp->loaded = 0;
    rmi_space_unlock(sp, g);
    rmi_event_drop_space(sp);
}

int rmi_unload(rmi_space_t h) {
    struct rmi_space *sp = rmi_space_ref(h);
    if (!sp) return rmi_set_error(RMI_ERR_NOENT);
    rmi_principal_t who = rmi_principal_current();
    if (sp->kind == RMI_NAMED) {
        int r = RMI_OK;
        if (sp->owner != who && who != RMI_PRINCIPAL_KERNEL) r = RMI_ERR_PERM;
        else if (sp->srv || sp->rt) unload_space(sp);
        rmi_space_unref(sp);
        return rmi_set_error(r);
    }
    if (sp->owner != who && who != RMI_PRINCIPAL_KERNEL) {
        rmi_space_unref(sp);
        return rmi_set_error(RMI_ERR_PERM);
    }
    if (sp->srv || sp->rt) unload_space(sp);
    LOG_INFO("rmi: space '%s' unloaded", sp->name);
    rmi_space_unref(sp);
    return RMI_OK;
}

int rmi_list(rmi_space_kind_t kind, rmi_space_t *out, int max) {
    int n = 0;
    uint64_t f = spin_lock_irqsave(&rmi_lock);
    for (int i = 0; i < RMI_MAX_SPACES && n < max; i++) {
        struct rmi_space *sp = spaces[i];
        if (!sp || (kind && sp->kind != (int)kind)) continue;
        if (out) out[n] = rmi_space_handle(sp);
        n++;
    }
    spin_unlock_irqrestore(&rmi_lock, f);
    return n;
}

int rmi_info(rmi_space_t h, struct rmi_space_info *info) {
    if (!info) return RMI_ERR_INVAL;
    struct rmi_space *sp = rmi_space_ref(h);
    if (!sp) return rmi_set_error(RMI_ERR_NOENT);
    uint64_t g = rmi_space_lock(sp);
    memset(info, 0, sizeof(*info));
    strncpy(info->name, sp->name, sizeof(info->name) - 1);
    strncpy(info->path, sp->path, sizeof(info->path) - 1);
    strncpy(info->impl, sp->impl, sizeof(info->impl) - 1);
    info->kind = sp->kind;
    info->lang = sp->lang;
    info->default_access = sp->default_access;
    info->nsyms = sp->nsyms;
    info->loaded = sp->loaded || (sp->srv && sp->srv->attached);
    info->owner = sp->owner;
    rmi_space_unlock(sp, g);
    rmi_space_unref(sp);
    return RMI_OK;
}

static const char *host_name(int host) {
    switch (host) {
        case RMI_HOST_KERNEL: return "kernel";
        case RMI_HOST_SCRIPT: return "script";
        case RMI_HOST_BINARY: return "binary";
        default: return "none";
    }
}

static void sym_info_fill(const struct rmi_space *sp, const struct rmi_symbol *sym, struct rmi_sym_info *out) {
    memset(out, 0, sizeof(*out));
    strncpy(out->name, sym->name, sizeof(out->name) - 1);
    strncpy(out->sig, sym->sig, sizeof(out->sig) - 1);
    out->kind = sym->kind;
    out->type = sym->type;
    out->access = sym->access;
    out->host = sym->host;
    out->flags = sym->flags;
    out->subscribers = rmi_event_subscribers(sp, sym);
    (void)host_name;
}

int rmi_symbols(rmi_space_t h, struct rmi_sym_info *out, int max) {
    /* rmi_lock first: the subscriber count of an event lives in the
     * subscription table, sp->lock second for the symbols themselves. */
    uint64_t f = spin_lock_irqsave(&rmi_lock);
    struct rmi_space *sp = rmi_space_ref_locked(h);
    if (!sp) {
        spin_unlock_irqrestore(&rmi_lock, f);
        return rmi_set_error(RMI_ERR_NOENT);
    }
    uint64_t g = rmi_space_lock(sp);
    int n = 0;
    for (int i = 0; i < sp->nsyms && n < max; i++) sym_info_fill(sp, &sp->syms[i], &out[n++]);
    int total = sp->nsyms;
    rmi_space_unlock(sp, g);
    spin_unlock_irqrestore(&rmi_lock, f);
    rmi_space_unref(sp);
    return total;
}

int rmi_lookup(rmi_space_t h, const char *name, struct rmi_sym_info *out) {
    if (!name) return RMI_ERR_INVAL;
    uint64_t f = spin_lock_irqsave(&rmi_lock);
    struct rmi_space *sp = rmi_space_ref_locked(h);
    if (!sp) {
        spin_unlock_irqrestore(&rmi_lock, f);
        return rmi_set_error(RMI_ERR_NOENT);
    }
    uint64_t g = rmi_space_lock(sp);
    struct rmi_symbol *sym = rmi_sym_find(sp, name);
    if (!sym) {
        rmi_space_unlock(sp, g);
        spin_unlock_irqrestore(&rmi_lock, f);
        rmi_space_unref(sp);
        return rmi_set_error(RMI_ERR_NOENT);
    }
    if (out) sym_info_fill(sp, sym, out);
    rmi_space_unlock(sp, g);
    spin_unlock_irqrestore(&rmi_lock, f);
    rmi_space_unref(sp);
    return RMI_OK;
}

int rmi_load(rmi_space_t h) {
    struct rmi_space *sp = rmi_space_ref(h);
    if (!sp) return rmi_set_error(RMI_ERR_NOENT);
    int r = rmi_ensure_loaded(sp);
    rmi_space_unref(sp);
    return rmi_set_error(r);
}

int rmi_get(rmi_space_t h, const char *name, rmi_value_t *out) {
    if (!name || !out) return rmi_set_error(RMI_ERR_INVAL);
    rmi_value_clear(out);
    struct rmi_space *sp = rmi_space_ref(h);
    if (!sp) return rmi_set_error(RMI_ERR_NOENT);
    rmi_principal_t who = rmi_principal_current();
    uint64_t f = rmi_space_lock(sp);
    struct rmi_symbol *sym = rmi_sym_find_kind(sp, name, RMI_SYM_VAR);
    if (!sym) {
        rmi_space_unlock(sp, f);
        rmi_space_unref(sp);
        return rmi_set_error(RMI_ERR_NOENT);
    }
    if (sym->kind != RMI_SYM_VAR) {
        rmi_space_unlock(sp, f);
        rmi_space_unref(sp);
        return rmi_set_error(RMI_ERR_INVAL);
    }
    int r = rmi_access_check(sym, who, false);
    if (r == RMI_OK) {
        if (sym->flags & RMI_SYM_SHARED) {
            /* Take a reference to the memfd before dropping the lock: the
             * symbol may be removed (and its shm destroyed) concurrently. */
            struct ufile *sf = sym->shm ? ufile_get(sym->shm) : NULL;
            uint32_t ssz = sym->shm_size;
            rmi_space_unlock(sp, f);
            if (!sf) {
                rmi_space_unref(sp);
                return rmi_set_error(RMI_ERR_NOENT);
            }
            rmi_value_t v;
            memset(&v, 0, sizeof(v));
            v.type = RMI_BYTES;
            v.u.b.len = ssz;
            v.u.b.data = kmalloc(ssz ? ssz : 1);
            if (!v.u.b.data) {
                ufile_put(sf);
                rmi_space_unref(sp);
                return rmi_set_error(RMI_ERR_NOMEM);
            }
            int rr = rmi_shm_read_ufile(sf, (void *)v.u.b.data, ssz, 0);
            ufile_put(sf);
            if (rr < 0) rmi_value_free(&v);
            *out = v;
            rmi_space_unref(sp);
            return rmi_set_error(rr < 0 ? rr : RMI_OK);
        }
        if (sym->flags & RMI_SYM_DYNAMIC) {
            rmi_fn_t fn = sym->fn;
            void *ctx = sym->ctx;
            rmi_space_unlock(sp, f);
            r = fn ? fn(ctx, NULL, 0, out, 1) : RMI_ERR_NOIMPL;
            rmi_space_unref(sp);
            return rmi_set_error(r < 0 ? r : RMI_OK);
        }
        r = rmi_value_dup(&sym->val, out);
    }
    rmi_space_unlock(sp, f);
    rmi_space_unref(sp);
    return rmi_set_error(r);
}

int rmi_set(rmi_space_t h, const char *name, const rmi_value_t *v) {
    if (!name || !v) return rmi_set_error(RMI_ERR_INVAL);
    struct rmi_space *sp = rmi_space_ref(h);
    if (!sp) return rmi_set_error(RMI_ERR_NOENT);
    rmi_principal_t who = rmi_principal_current();
    uint64_t f = rmi_space_lock(sp);
    struct rmi_symbol *sym = rmi_sym_find_kind(sp, name, RMI_SYM_VAR);
    if (!sym || sym->kind != RMI_SYM_VAR) {
        rmi_space_unlock(sp, f);
        rmi_space_unref(sp);
        return rmi_set_error(sym ? RMI_ERR_INVAL : RMI_ERR_NOENT);
    }
    int r = rmi_access_check(sym, who, true);
    if (r != RMI_OK) {
        rmi_space_unlock(sp, f);
        rmi_space_unref(sp);
        return rmi_set_error(r);
    }
    if (sym->flags & RMI_SYM_SHARED) {
        struct ufile *sf = sym->shm ? ufile_get(sym->shm) : NULL;
        uint32_t ssz = sym->shm_size;
        rmi_space_unlock(sp, f);
        if (v->type != RMI_BYTES || !sf) {
            if (sf) ufile_put(sf);
            rmi_space_unref(sp);
            return rmi_set_error(v->type != RMI_BYTES ? RMI_ERR_INVAL : RMI_ERR_NOENT);
        }
        /* A memfd grows on pwrite, so keep the write inside the declared
         * buffer size as rmi_shm_write() does. */
        uint32_t n = v->u.b.len < ssz ? v->u.b.len : ssz;
        r = rmi_shm_write_ufile(sf, v->u.b.data, n, 0);
        ufile_put(sf);
        rmi_space_unref(sp);
        /* Same as above: a positive write length is success. */
        return rmi_set_error(r < 0 ? r : RMI_OK);
    }
    if (sym->flags & RMI_SYM_DYNAMIC) {
        rmi_fn_t fn = sym->fn;
        void *ctx = sym->ctx;
        rmi_space_unlock(sp, f);
        r = fn ? fn(ctx, v, 1, NULL, 0) : RMI_ERR_NOIMPL;
        rmi_space_unref(sp);
        return rmi_set_error(r < 0 ? r : RMI_OK);
    }
    rmi_value_t conv;
    r = rmi_coerce(v, sym->type, &conv);
    if (r == RMI_OK) {
        rmi_value_free(&sym->val);
        sym->val = conv;
    }
    rmi_space_unlock(sp, f);
    rmi_space_unref(sp);
    return rmi_set_error(r);
}

int rmi_var(rmi_space_t h, const char *name, rmi_type_t type, const rmi_value_t *init, int access) {
    if (!name_ok(name) || type < RMI_NIL || type > RMI_BYTES) return rmi_set_error(RMI_ERR_INVAL);
    if (access & ~RMI_ACCESS_MASK) return rmi_set_error(RMI_ERR_INVAL);
    struct rmi_space *sp = rmi_space_ref(h);
    if (!sp) return rmi_set_error(RMI_ERR_NOENT);
    rmi_principal_t who = rmi_principal_current();
    /* Anyone may declare a new symbol in a global space; it then belongs to
     * its creator, and an existing name still fails with RMI_ERR_EXIST. */
    bool may_add = sp->kind == RMI_GLOBAL || who == RMI_PRINCIPAL_KERNEL || who == sp->owner || rmi_is_servant(sp, who);
    if (!may_add) {
        rmi_space_unref(sp);
        return rmi_set_error(RMI_ERR_PERM);
    }
    uint64_t f = rmi_space_lock(sp);
    if (rmi_sym_find(sp, name)) {
        rmi_space_unlock(sp, f);
        rmi_space_unref(sp);
        return rmi_set_error(RMI_ERR_EXIST);
    }
    struct rmi_symbol *sym = rmi_sym_add(sp, name, RMI_SYM_VAR, type, access, who);
    if (!sym) {
        rmi_space_unlock(sp, f);
        rmi_space_unref(sp);
        return rmi_set_error(RMI_ERR_NOSPACE);
    }
    rmi_value_t conv;
    int r = rmi_coerce(init, type, &conv);
    if (r == RMI_OK) sym->val = conv;
    else rmi_sym_remove(sp, sym);
    rmi_space_unlock(sp, f);
    rmi_space_unref(sp);
    return rmi_set_error(r);
}

int rmi_buffer(rmi_space_t h, const char *name, uint32_t size) {
    if (!name_ok(name) || size == 0 || size > RMI_MAX_BYTES) return rmi_set_error(RMI_ERR_INVAL);
    struct rmi_space *sp = rmi_space_ref(h);
    if (!sp) return rmi_set_error(RMI_ERR_NOENT);
    rmi_principal_t who = rmi_principal_current();
    bool may_add = sp->kind == RMI_GLOBAL || who == RMI_PRINCIPAL_KERNEL || who == sp->owner || rmi_is_servant(sp, who);
    if (!may_add) {
        rmi_space_unref(sp);
        return rmi_set_error(RMI_ERR_PERM);
    }
    uint64_t f = rmi_space_lock(sp);
    if (rmi_sym_find(sp, name)) {
        rmi_space_unlock(sp, f);
        rmi_space_unref(sp);
        return rmi_set_error(RMI_ERR_EXIST);
    }
    struct rmi_symbol *sym = rmi_sym_add(sp, name, RMI_SYM_VAR, RMI_BYTES, 0, who);
    if (!sym) {
        rmi_space_unlock(sp, f);
        rmi_space_unref(sp);
        return rmi_set_error(RMI_ERR_NOSPACE);
    }
    int r = rmi_shm_create(sym, size);
    if (r < 0) rmi_sym_remove(sp, sym);
    rmi_space_unlock(sp, f);
    rmi_space_unref(sp);
    return rmi_set_error(r);
}

int rmi_access_get(rmi_space_t h, const char *name) {
    struct rmi_space *sp = rmi_space_ref(h);
    if (!sp) return rmi_set_error(RMI_ERR_NOENT);
    uint64_t f = rmi_space_lock(sp);
    struct rmi_symbol *sym = rmi_sym_find(sp, name);
    if (!sym) {
        rmi_space_unlock(sp, f);
        rmi_space_unref(sp);
        return rmi_set_error(RMI_ERR_NOENT);
    }
    int a = sym->access;
    rmi_space_unlock(sp, f);
    rmi_space_unref(sp);
    return a;
}

int rmi_access_set(rmi_space_t h, const char *name, int access) {
    struct rmi_space *sp = rmi_space_ref(h);
    if (!sp) return rmi_set_error(RMI_ERR_NOENT);
    rmi_principal_t who = rmi_principal_current();
    uint64_t f = rmi_space_lock(sp);
    struct rmi_symbol *sym = rmi_sym_find(sp, name);
    if (!sym) {
        rmi_space_unlock(sp, f);
        rmi_space_unref(sp);
        return rmi_set_error(RMI_ERR_NOENT);
    }
    int r = RMI_OK;
    if (who != RMI_PRINCIPAL_KERNEL && who != sym->owner && who != sp->owner && !rmi_is_servant(sp, who))
        r = RMI_ERR_PERM;
    else sym->access = access & (RMI_OWNER_READ | RMI_OWNER_WRITE | RMI_PUBLIC_READ | RMI_PUBLIC_WRITE);
    rmi_space_unlock(sp, f);
    rmi_space_unref(sp);
    return rmi_set_error(r);
}

int rmi_export(rmi_space_t h, const char *fn, rmi_fn_t impl, void *ctx, const char *sig) {
    if (!name_ok(fn)) return rmi_set_error(RMI_ERR_INVAL);
    struct rmi_space *sp = rmi_space_ref(h);
    if (!sp) return rmi_set_error(RMI_ERR_NOENT);
    rmi_principal_t who = rmi_principal_current();
    struct rmi_host *dead = NULL;
    int dead_cb = 0;
    uint64_t f = rmi_space_lock(sp);
    struct rmi_symbol *sym = rmi_sym_find_kind(sp, fn, RMI_SYM_FUNC);
    int r = RMI_OK;
    if (!sym) {
        if (sp->kind == RMI_NAMED && who != RMI_PRINCIPAL_KERNEL) r = RMI_ERR_PERM;
        else {
            sym = rmi_sym_add(sp, fn, RMI_SYM_FUNC, RMI_NIL, 0, who);
            if (!sym) r = RMI_ERR_NOSPACE;
            else sym->flags |= RMI_SYM_UNDECLARED;
        }
    } else if (sym->kind != RMI_SYM_FUNC) {
        r = RMI_ERR_INVAL;
    } else if (rmi_access_check(sym, who, true) != RMI_OK) {
        r = RMI_ERR_ACCESS;
    }
    if (r == RMI_OK) {
        if (sym->host == RMI_HOST_SCRIPT && sym->rt) {
            dead = sym->rt;
            dead_cb = sym->cb;
        }
        sym->host = RMI_HOST_KERNEL;
        sym->fn = impl;
        sym->ctx = ctx;
        sym->rt = NULL;
        sym->cb = 0;
        if (sig && sig[0]) snprintf(sym->sig, sizeof(sym->sig), "%s", sig);
    }
    rmi_space_unlock(sp, f);
    if (dead) rmi_script_release(dead, dead_cb);
    rmi_space_unref(sp);
    return rmi_set_error(r);
}

int rmi_export_script(rmi_space_t h, const char *fn, struct rmi_host *rt, int cb, const char *sig) {
    if (!name_ok(fn) || !rt) return rmi_set_error(RMI_ERR_INVAL);
    struct rmi_space *sp = rmi_space_ref(h);
    if (!sp) return rmi_set_error(RMI_ERR_NOENT);
    rmi_principal_t who = rt->principal;
    struct rmi_host *dead = NULL;
    int dead_cb = 0;
    uint64_t f = rmi_space_lock(sp);
    struct rmi_symbol *sym = rmi_sym_find_kind(sp, fn, RMI_SYM_FUNC);
    int r = RMI_OK;
    if (!sym) {
        sym = rmi_sym_add(sp, fn, RMI_SYM_FUNC, RMI_NIL, 0, who);
        if (!sym) r = RMI_ERR_NOSPACE;
        else sym->flags |= RMI_SYM_UNDECLARED;
    } else if (sym->kind != RMI_SYM_FUNC) {
        r = RMI_ERR_INVAL;
    } else if (sp->rt != rt && rmi_access_check(sym, who, true) != RMI_OK) {
        r = RMI_ERR_ACCESS;
    }
    if (r == RMI_OK) {
        if (sym->rt && sym->host == RMI_HOST_SCRIPT && sym->cb != cb) {
            dead = sym->rt;
            dead_cb = sym->cb;
        }
        sym->host = RMI_HOST_SCRIPT;
        sym->rt = rt;
        sym->cb = cb;
        sym->fn = NULL;
        if (sym->owner == sp->owner || (sym->flags & RMI_SYM_UNDECLARED)) sym->owner = who;
        if (sig && sig[0]) snprintf(sym->sig, sizeof(sym->sig), "%s", sig);
    }
    rmi_space_unlock(sp, f);
    if (dead) rmi_script_release(dead, dead_cb);
    rmi_space_unref(sp);
    return rmi_set_error(r);
}

static int export_binary(rmi_space_t h, const char *fn, rmi_principal_t who, const char *sig, int check) {
    if (!name_ok(fn)) return rmi_set_error(RMI_ERR_INVAL);
    struct rmi_space *sp = rmi_space_ref(h);
    if (!sp) return rmi_set_error(RMI_ERR_NOENT);
    uint64_t f = rmi_space_lock(sp);
    struct rmi_symbol *sym = rmi_sym_find_kind(sp, fn, RMI_SYM_FUNC);
    int r = RMI_OK;
    if (!sym) {
        sym = rmi_sym_add(sp, fn, RMI_SYM_FUNC, RMI_NIL, 0, who);
        if (!sym) r = RMI_ERR_NOSPACE;
        else sym->flags |= RMI_SYM_UNDECLARED;
    } else if (sym->kind != RMI_SYM_FUNC) {
        r = RMI_ERR_INVAL;
    } else if (check && rmi_access_check(sym, who, true) != RMI_OK) {
        r = RMI_ERR_ACCESS;
    }
    if (r == RMI_OK) {
        sym->host = RMI_HOST_BINARY;
        sym->fn = NULL;
        sym->rt = NULL;
        sym->owner = who;
        if (sig && sig[0]) snprintf(sym->sig, sizeof(sym->sig), "%s", sig);
    }
    rmi_space_unlock(sp, f);
    rmi_space_unref(sp);
    return rmi_set_error(r);
}

int rmi_export_binary(rmi_space_t h, const char *fn, rmi_principal_t who, const char *sig) {
    return export_binary(h, fn, who, sig, 1);
}

int rmi_export_servant(rmi_space_t h, const char *fn, rmi_principal_t who, const char *sig) {
    return export_binary(h, fn, who, sig, 0);
}

/* Load state of a space, read under its own lock. */
static inline bool rmi_space_is_loaded(struct rmi_space *sp) {
    uint64_t g = rmi_space_lock(sp);
    bool loaded = sp->loaded != 0;
    rmi_space_unlock(sp, g);
    return loaded;
}

int rmi_ensure_loaded(struct rmi_space *sp) {
    uint64_t f = rmi_space_lock(sp);
    int needed = sp->lang != RMI_LANG_NONE && sp->impl[0] && !sp->loaded;
    int mine = sp->loading && sp->loader == (void *)current_task();
    int already = sp->loading && !mine;
    if (!already) {
        sp->loading = 1;
        sp->loader = (void *)current_task();
    }
    rmi_space_unlock(sp, f);
    if (mine) return RMI_OK;
    if (!needed) {
        if (already && !rmi_space_is_loaded(sp)) {
            /* starting a servant process and its script takes longer than
             * an in-kernel load: wait as long as a call may take */
            for (int i = 0; i < (int)(RMI_CALL_TIMEOUT_MS / 10) && !rmi_space_is_loaded(sp); i++)
                scheduler_sleep_ms(10);
            return rmi_space_is_loaded(sp) ? RMI_OK : RMI_ERR_NOTLOADED;
        }
        return rmi_space_is_loaded(sp) || !sp->impl[0] ? RMI_OK : RMI_ERR_NOTLOADED;
    }
    int r;
    /* a script runs in a servant process of its space (rmi_scriptproc.c) */
    if (sp->lang == RMI_LANG_LUA || sp->lang == RMI_LANG_PYTHON) r = rmi_script_servant_start(sp);
    else r = rmi_servant_start(sp);
    f = rmi_space_lock(sp);
    sp->loading = 0;
    sp->loader = NULL;
    if (r == RMI_OK) sp->loaded = 1;
    rmi_space_unlock(sp, f);
    if (r != RMI_OK) LOG_WARNING("rmi: '%s': servant '%s' failed to load (%s)", sp->name, sp->impl, rmi_strerror(r));
    else LOG_INFO("rmi: '%s': servant '%s' loaded", sp->name, sp->impl);
    return r;
}

int rmi_dispatch_call(struct rmi_space *sp, const char *fname, rmi_principal_t caller, const rmi_value_t *args,
                      int nargs, rmi_value_t *ret, int cap, int *nret) {
    if (nret) *nret = 0;
    if (ret && cap > 0) memset(ret, 0, sizeof(*ret) * (size_t)cap);
    for (int attempt = 0; attempt < 2; attempt++) {
        uint64_t f = rmi_space_lock(sp);
        /* Look the function up again and repeat the access check under the
         * same lock that protects the symbol table.  rmi_call_as() checked
         * it earlier, but the table may have changed in between (a symbol
         * can be removed and another one shifted into its place). */
        struct rmi_symbol *sym = fname ? rmi_sym_find_kind(sp, fname, RMI_SYM_FUNC) : NULL;
        if (!sym || sym->kind != RMI_SYM_FUNC) {
            rmi_space_unlock(sp, f);
            return RMI_ERR_NOENT;
        }
        int ar = rmi_access_check(sym, caller, false);
        if (ar != RMI_OK) {
            rmi_space_unlock(sp, f);
            return ar;
        }
        int host = sym->host;
        struct rmi_host *rt = sym->rt;
        int cb = sym->cb;
        rmi_fn_t fn = sym->fn;
        void *ctx = sym->ctx;
        rmi_space_unlock(sp, f);
        if (host == RMI_HOST_KERNEL && fn) {
            int r = fn(ctx, args, nargs, ret, cap);
            if (r < 0) return r;
            if (nret) *nret = r;
            return RMI_OK;
        }
        if (host == RMI_HOST_SCRIPT && rt) {
            /* The interpreter of a script servant runs on the thread of its
             * process: the call goes through the queue of the servant and is
             * answered there, with the pid of that process — unless this
             * already is the thread of that process (a script that calls
             * its own space must not wait for itself). */
            struct task *me = current_task();
            bool own_thread = me && me->proc && (struct process *)me->proc == rt->proc;
            if (rt->proc && !own_thread) return rmi_servant_call(sp, fname, caller, args, nargs, ret, cap, nret);
            int r = rmi_script_call(rt, cb, args, nargs, ret, cap, nret);
            return r < 0 ? r : RMI_OK;
        }
        if (host == RMI_HOST_BINARY) return rmi_servant_call(sp, fname, caller, args, nargs, ret, cap, nret);
        int r = rmi_ensure_loaded(sp);
        if (r != RMI_OK) return r;
        if (attempt == 1) return RMI_ERR_NOIMPL;
    }
    return RMI_ERR_NOIMPL;
}

int rmi_call_as(rmi_space_t h, const char *fn, rmi_principal_t who, const rmi_value_t *args, int nargs, rmi_value_t *ret,
                int cap, int *nret) {
    if (nret) *nret = 0;
    if (!fn || nargs < 0 || nargs > RMI_MAX_ARGS || cap < 0 || cap > RMI_MAX_RET || (!args && nargs > 0) || (!ret && cap > 0))
        return rmi_set_error(RMI_ERR_INVAL);
    struct rmi_space *sp = rmi_space_ref(h);
    if (!sp) return rmi_set_error(RMI_ERR_NOENT);
    uint64_t f = rmi_space_lock(sp);
    struct rmi_symbol *sym = rmi_sym_find_kind(sp, fn, RMI_SYM_FUNC);
    int r = !sym ? RMI_ERR_NOENT : sym->kind != RMI_SYM_FUNC ? RMI_ERR_INVAL : rmi_access_check(sym, who, false);
    rmi_space_unlock(sp, f);
    if (r == RMI_OK) r = rmi_dispatch_call(sp, fn, who, args, nargs, ret, cap, nret);
    rmi_space_unref(sp);
    return rmi_set_error(r);
}

int rmi_call(rmi_space_t h, const char *fn, const rmi_value_t *args, int nargs, rmi_value_t *ret, int cap, int *nret) {
    return rmi_call_as(h, fn, rmi_principal_current(), args, nargs, ret, cap, nret);
}

extern const struct rmi_space_def __start_rmi_spaces[] __attribute__((weak));
extern const struct rmi_space_def __stop_rmi_spaces[] __attribute__((weak));

static int named_space_load(const struct rmi_space_def *def) {
    struct rmi_space *sp = rmi_space_new(RMI_NAMED, def->name, RMI_PRINCIPAL_KERNEL);
    if (!sp) return RMI_ERR_NOMEM;
    sp->lang = RMI_LANG_C;
    sp->default_access = def->default_access;
    sp->loaded = 1;
    snprintf(sp->path, sizeof(sp->path), "kernel:%s", def->name);
    for (const struct rmi_sym_def *d = def->syms; d && d->name; d++) {
        struct rmi_symbol *sym = rmi_sym_add(sp, d->name, d->kind, d->type, d->access, RMI_PRINCIPAL_KERNEL);
        if (!sym) {
            rmi_space_release(sp);
            return RMI_ERR_NOSPACE;
        }
        sym->flags = (uint8_t)d->flags;
        sym->fn = d->fn;
        sym->ctx = (void *)d->ctx;
        if (d->sig) snprintf(sym->sig, sizeof(sym->sig), "%s", d->sig);
        if (d->kind == RMI_SYM_VAR && !(d->flags & RMI_SYM_DYNAMIC) && d->init) {
            rmi_value_t v;
            if (rmi_value_parse(d->init, (rmi_type_t)d->type, &v) == RMI_OK) {
                rmi_value_t conv;
                if (rmi_coerce(&v, d->type, &conv) == RMI_OK) sym->val = conv;
                rmi_value_free(&v);
            }
        }
        if (d->kind == RMI_SYM_VAR && (d->flags & RMI_SYM_SHARED) && d->init) {
            uint32_t size = (uint32_t)strtoul(d->init, NULL, 10);
            if (rmi_shm_create(sym, size) != RMI_OK) sym->flags &= (uint8_t)~RMI_SYM_SHARED;
            else snprintf(sym->sig, sizeof(sym->sig), "bytes[%u]", size);
        }
        if (d->kind == RMI_SYM_FUNC) sym->host = d->fn ? RMI_HOST_KERNEL : RMI_HOST_NONE;
    }
    int r = rmi_space_add(sp);
    if (r != RMI_OK) rmi_space_release(sp);
    return r;
}

void rmi_init(void) {
    if (rmi_ready) return;
    rmi_ready = 1;
    spin_lock_init(&rmi_lock);
    int count = 0;
    if (&__start_rmi_spaces && &__stop_rmi_spaces) {
        for (const struct rmi_space_def *d = __start_rmi_spaces; d < __stop_rmi_spaces; d++) {
            if (!d->name || (uintptr_t)d->name < 0xffffffff80000000ULL) {
                LOG_ERROR("rmi: named space table corrupted at %p (alignment of .rmi_spaces?)", (void *)d);
                break;
            }
            if (named_space_load(d) == RMI_OK) count++;
            else LOG_ERROR("rmi: named space '%s' could not be created", d->name);
        }
    }
    struct rmi_space *g = rmi_space_new(RMI_GLOBAL, "global", RMI_PRINCIPAL_KERNEL);
    if (g) {
        if (rmi_space_add(g) != RMI_OK) rmi_space_release(g);
    }
    rmi_space_usb_init();
    rmi_space_audio_init();
    rmi_space_keyboard_init();
    LOG_INFO("rmi: %s ready, %d named space(s), global space reserved", rmi_version(), count);
}

rmi_space_t rmi_attach(const char *name) {
    (void)name;
    rmi_set_error(RMI_ERR_NOSYS);
    return 0;
}

int rmi_serve(rmi_space_t sp, uint32_t timeout_ms) {
    (void)sp;
    (void)timeout_ms;
    return rmi_set_error(RMI_ERR_NOSYS);
}

int rmi_serve_forever(rmi_space_t sp) {
    (void)sp;
    return rmi_set_error(RMI_ERR_NOSYS);
}

const struct rmi_api rmi = {
    .import = rmi_import,
    .unload = rmi_unload,
    .get = rmi_get,
    .set = rmi_set,
    .call = rmi_call,
    .export = rmi_export,
    .subscribe = rmi_subscribe,
    .publish = rmi_publish,
    .describe = rmi_describe,
    .strerror = rmi_strerror,
};
