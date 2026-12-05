// SPDX-License-Identifier: MIT
// Copyright (c) 2026 korbolajnennikolaj

#include "rmi_internal.h"
#include "components/Memory/mm.h"
#include "components/Memory/pmm.h"
#include "kernel/proc/vfs.h"

#include <stdio.h>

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

/* Same copy, but through a referenced ufile.  rmi_get()/rmi_set() take a
 * reference to the memfd under the RMI lock, drop the lock, and only then
 * touch the pages: the symbol itself may be removed in between. */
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
    int fd = fd_install(proc, ufile_get(sym->shm), -1, false);
    return fd < 0 ? RMI_ERR_NOSPACE : fd;
}

/* Kernel address of page `index` of the shared buffer `name` of space sp, or
 * NULL.  The symbol is looked up, checked and used under the lock of the
 * space: the pointer would not survive a symbol table that is reallocated
 * or a buffer that is destroyed concurrently. */
static void *shared_ptr(struct rmi_space *sp, const char *name, uint32_t index, uint32_t *size_out, int *err) {
    rmi_principal_t who = rmi_principal_current();
    uint64_t f = rmi_space_lock(sp);
    struct rmi_symbol *sym = rmi_sym_find_kind(sp, name, RMI_SYM_VAR);
    *err = !sym || !(sym->flags & RMI_SYM_SHARED) ? RMI_ERR_NOENT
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
