// SPDX-License-Identifier: MIT
// Copyright (c) 2026 korbolajnennikolaj

#include "rmi_internal.h"
#include "components/Memory/mm.h"
#include "components/Memory/pmm.h"
#include "kernel/proc/vfs.h"

#include <stdio.h>
#include <string.h>

static uint32_t page_count(uint32_t size) {
    return (size + PAGE_SIZE - 1) / PAGE_SIZE;
}

int rmi_shm_create(struct rmi_symbol *sym, uint32_t size) {
    if (!sym || size == 0 || size > RMI_MAX_BYTES) return RMI_ERR_INVAL;
    rmi_shm_destroy(sym);
    struct ufile *f = NULL;
    if (vfs_memfd(sym->name, &f) != 0 || !f) return RMI_ERR_NOMEM;
    if (f->ops->truncate(f, size) != 0) {
        ufile_put(f);
        return RMI_ERR_IO;
    }
    uint32_t pages = page_count(size);
    for (uint32_t i = 0; i < pages; i++) {
        if (!f->ops->page(f, i)) {
            ufile_put(f);
            return RMI_ERR_NOMEM;
        }
    }
    sym->shm = f;
    sym->shm_size = size;
    sym->flags |= RMI_SYM_SHARED;
    return RMI_OK;
}

void rmi_shm_destroy(struct rmi_symbol *sym) {
    if (!sym || !sym->shm) return;
    ufile_put(sym->shm);
    sym->shm = NULL;
    sym->shm_size = 0;
}

int rmi_shm_read_ufile(struct ufile *f, void *buf, uint32_t n, uint64_t off) {
    if (!f || !buf) return RMI_ERR_INVAL;
    int64_t r = f->ops->pread(f, buf, n, off);
    return r < 0 ? RMI_ERR_IO : (int)r;
}

int rmi_shm_write_ufile(struct ufile *f, const void *buf, uint32_t n, uint64_t off) {
    if (!f || !buf) return RMI_ERR_INVAL;
    int64_t r = f->ops->pwrite(f, buf, n, off);
    return r < 0 ? RMI_ERR_IO : (int)r;
}

int rmi_shm_read(struct rmi_symbol *sym, void *buf, uint32_t n, uint64_t off) {
    if (!sym->shm || !buf) return RMI_ERR_INVAL;
    if (off >= sym->shm_size) return 0;
    if (n > sym->shm_size - off) n = sym->shm_size - (uint32_t)off;
    int64_t r = sym->shm->ops->pread(sym->shm, buf, n, off);
    return r < 0 ? RMI_ERR_IO : (int)r;
}

int rmi_shm_write(struct rmi_symbol *sym, const void *buf, uint32_t n, uint64_t off) {
    if (!sym->shm || !buf) return RMI_ERR_INVAL;
    if (off >= sym->shm_size) return 0;
    if (n > sym->shm_size - off) n = sym->shm_size - (uint32_t)off;
    int64_t r = sym->shm->ops->pwrite(sym->shm, buf, n, off);
    return r < 0 ? RMI_ERR_IO : (int)r;
}

void *rmi_shm_kernel_ptr(struct rmi_symbol *sym, uint32_t index) {
    if (!sym->shm || index >= page_count(sym->shm_size)) return NULL;
    uint64_t phys = sym->shm->ops->page(sym->shm, index);
    return phys ? (void *)mm_phys_to_virt(phys) : NULL;
}

int rmi_shm_map_fd(struct rmi_symbol *sym, struct process *proc) {
    if (!sym->shm || !proc) return RMI_ERR_INVAL;
    if (sym->flags & RMI_SYM_DIRECT_VIEW) return RMI_ERR_PERM;
    struct ufile *file = ufile_get(sym->shm);
    int fd = fd_install(proc, file, -1, false);
    if (fd < 0) ufile_put(file);
    return fd < 0 ? RMI_ERR_NOSPACE : fd;
}

static void *shared_ptr(struct rmi_space *sp, const char *name, uint32_t index, uint32_t *size_out, int *err) {
    rmi_principal_t who = rmi_principal_current();
    uint64_t f = rmi_space_lock(sp);
    struct rmi_symbol *sym = rmi_sym_find_kind(sp, name, RMI_SYM_VAR);
    *err = !sym || !(sym->flags & RMI_SYM_SHARED) ? RMI_ERR_NOENT
          : (sym->flags & RMI_SYM_DIRECT_VIEW) ? RMI_ERR_PERM
          : rmi_access_check(sym, who, false);
    void *ptr = NULL;
    if (*err == RMI_OK) {
        ptr = rmi_shm_kernel_ptr(sym, index);
        if (size_out) *size_out = sym->shm_size;
    }
    rmi_space_unlock(sp, f);
    return ptr;
}

void *rmi_buffer_ptr(rmi_space_t h, const char *name, uint32_t *size_out) {
    if (size_out) *size_out = 0;
    struct rmi_space *sp = rmi_space_ref(h);
    if (!sp) {
        rmi_set_error(RMI_ERR_NOENT);
        return NULL;
    }
    int err = RMI_OK;
    void *ptr = shared_ptr(sp, name, 0, size_out, &err);
    rmi_space_unref(sp);
    if (!ptr) rmi_set_error(err);
    return ptr;
}

uint64_t rmi_buffer_phys(rmi_space_t h, const char *name, uint32_t index) {
    struct rmi_space *sp = rmi_space_ref(h);
    if (!sp) return 0;
    int err = RMI_OK;
    void *ptr = shared_ptr(sp, name, index, NULL, &err);
    rmi_space_unref(sp);
    return ptr ? mm_virt_to_phys((uint64_t)ptr) : 0;
}

int rmi_map(rmi_space_t h, const char *name) {
    (void)h;
    (void)name;
    return rmi_set_error(RMI_ERR_NOSYS);
}

/* Metadata-only doorbell. Creation starts private, even inside a public
 * global. Sharing is explicit (rmi_access_set). Grants refer to a backing
 * object, never to the address or PID of its creator. */
static int shared_create(struct rmi_space *sp, const char *name, uint64_t size, rmi_principal_t who) {
    if (sp->kind != RMI_GLOBAL || sp->owner != who) return RMI_ERR_PERM;
    struct ufile *file = NULL;
    int err = vfs_memfd_fixed(name, size, &file);
    if (err) return err == -LX_ENOSPC ? RMI_ERR_NOSPACE : RMI_ERR_NOMEM;
    int r = RMI_OK;
    uint64_t fl = rmi_space_lock(sp);
    if (rmi_sym_find(sp, name)) r = RMI_ERR_EXIST;
    else {
        struct rmi_symbol *sym = rmi_sym_add(sp, name, RMI_SYM_VAR, RMI_BYTES, RMI_ACCESS_PRIVATE, who);
        if (!sym) r = RMI_ERR_NOSPACE;
        else {
            sym->flags = RMI_SYM_SHARED | RMI_SYM_DIRECT_VIEW;
            sym->shm_size = (uint32_t)size;
            sym->shm = file;
            file = NULL; /* symbol owns the initial ref */
        }
    }
    rmi_space_unlock(sp, fl);
    if (file) ufile_put(file);
    return r;
}

long rmi_shared_dispatch(struct process *p, const struct rmi_msg *msg) {
    if (!p || p->abi != PROC_ABI_RMI) return RMI_ERR_PERM;
    uint64_t op = msg->aux[0], size = msg->aux[1];
    if (op > RMI_SHARED_RW || !size || size > RMI_MAX_BYTES || (size & (PAGE_SIZE - 1)) ||
        msg->buf || msg->buf_cap || msg->buf_len || msg->aux[2] || msg->aux[3] ||
        !memchr(msg->name, 0, sizeof(msg->name)) || !rmi_name_ok(msg->name))
        return RMI_ERR_INVAL;
    struct rmi_space *sp = rmi_space_ref(msg->space);
    if (!sp) return RMI_ERR_NOENT;
    rmi_principal_t who = RMI_PRINCIPAL_PID(p->pid);
    if (op == RMI_SHARED_CREATE) {
        int r = shared_create(sp, msg->name, size, who);
        rmi_space_unref(sp);
        return r;
    }
    struct ufile *file = NULL;
    uint64_t fl = rmi_space_lock(sp);
    struct rmi_symbol *s = rmi_sym_find_kind(sp, msg->name, RMI_SYM_VAR);
    int r;
    if (!rmi_space_visible(sp, who)) r = RMI_ERR_ACCESS;
    else if (!s || !(s->flags & RMI_SYM_DIRECT_VIEW) || !s->shm) r = RMI_ERR_NOENT;
    else if (rmi_access_check(s, who, false) ||
             (op == RMI_SHARED_RW && rmi_access_check(s, who, true))) r = RMI_ERR_ACCESS;
    else if (size != s->shm_size) r = RMI_ERR_INVAL;
    else {
        file = ufile_get(s->shm); /* admission linearizes here, with ACL and identity locked */
        r = RMI_OK;
    }
    rmi_space_unlock(sp, fl);
    rmi_space_unref(sp);
    if (r) return r;
    uint64_t va = 0;
    int mr = mm_map_rmi_shared(&p->mm, file, size, op == RMI_SHARED_RW, &va);
    ufile_put(file); /* VMA now has an independent ref on success */
    if (mr) return mr == -LX_ENOSPC ? RMI_ERR_NOSPACE : RMI_ERR_NOMEM;
    return (long)va; /* no userspace copyout after acquiring a mapping */
}

void rmi_shared_owner_exit(struct process *p) {
    if (!p || p->abi != PROC_ABI_RMI) return;
    rmi_space_t ids[RMI_MAX_SPACES];
    int n = rmi_list(RMI_GLOBAL, ids, RMI_MAX_SPACES);
    rmi_principal_t who = RMI_PRINCIPAL_PID(p->pid);
    for (int i = 0; i < n; i++) {
        struct rmi_space *sp = rmi_space_ref(ids[i]);
        if (!sp) continue;
        if (sp->owner == who) {
            struct ufile *old[RMI_MAX_SYMS];
            int count = 0;
            uint64_t fl = rmi_space_lock(sp);
            for (int j = sp->nsyms - 1; j >= 0; j--) {
                struct rmi_symbol *s = &sp->syms[j];
                if (!(s->flags & RMI_SYM_DIRECT_VIEW) || s->owner != who) continue;
                old[count++] = s->shm;
                s->shm = NULL;
                rmi_sym_remove(sp, s);
            }
            rmi_space_unlock(sp, fl);
            while (count) ufile_put(old[--count]);
        }
        rmi_space_unref(sp);
    }
}
