// SPDX-License-Identifier: MIT
// Copyright (c) 2026 korbolajnennikolaj

#include "components/RMI/rmi_spaces.h"
#include "components/Memory/heap.h"
#include "components/Memory/pmm.h"

#include <stdlib.h>

static int ret_int(rmi_value_t *ret, int cap, int64_t v) {
    if (cap < 1) return RMI_ERR_TOOBIG;
    rmi_value_clear(&ret[0]);
    ret[0].type = RMI_INT;
    ret[0].u.i = v;
    return 1;
}

static int64_t arg_int(const rmi_value_t *args, int nargs, int i, int64_t def) {
    if (!args || i >= nargs || i < 0) return def;
    if (args[i].type == RMI_INT || args[i].type == RMI_BOOL) return args[i].u.i;
    if (args[i].type == RMI_FLOAT) return (int64_t)args[i].u.f;
    return def;
}

static int mfn_alloc(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    int64_t size = arg_int(a, n, 0, 0);
    if (size <= 0 || size > RMI_MAX_BYTES) return RMI_ERR_INVAL;
    void *p = kmalloc((size_t)size);
    if (!p) return RMI_ERR_NOMEM;
    return ret_int(ret, cap, (int64_t)(uintptr_t)p);
}

static int mfn_free(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    (void)ret;
    (void)cap;
    int64_t addr = arg_int(a, n, 0, 0);
    if (addr <= 0) return RMI_ERR_INVAL;
    kfree((void *)(uintptr_t)addr);
    return 0;
}

static int mfn_page_alloc(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    int64_t count = arg_int(a, n, 0, 1);
    if (count <= 0 || count > 65536) return RMI_ERR_INVAL;
    uint64_t phys = count == 1 ? pmm_alloc_page() : pmm_alloc_pages((uint64_t)count);
    if (!phys) return RMI_ERR_NOMEM;
    return ret_int(ret, cap, (int64_t)phys);
}

static int mfn_page_free(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    (void)ret;
    (void)cap;
    int64_t phys = arg_int(a, n, 0, 0);
    int64_t count = arg_int(a, n, 1, 1);
    if (phys <= 0 || count <= 0) return RMI_ERR_INVAL;
    if (count == 1) pmm_free_page((uint64_t)phys);
    else pmm_free_pages((uint64_t)phys, (uint64_t)count);
    return 0;
}

#define MGETTER(name, expr)                                   \
    static int mget_##name(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) { \
        (void)ctx;                                            \
        (void)a;                                              \
        (void)n;                                              \
        return ret_int(ret, cap, (int64_t)(expr));            \
    }

MGETTER(total_bytes, pmm_total_pages() * PAGE_SIZE)
MGETTER(free_bytes, pmm_free_page_count() * PAGE_SIZE)
MGETTER(used_bytes, pmm_used_pages() * PAGE_SIZE)
MGETTER(total_pages, pmm_total_pages())
MGETTER(free_pages, pmm_free_page_count())
MGETTER(heap_total, heap_get_total())
MGETTER(heap_used, heap_get_used())
MGETTER(heap_mapped, heap_get_mapped())
MGETTER(heap_grow_count, heap_get_grow_count())

static const struct rmi_sym_def memory_syms[] = {
    RMI_VAR_DEF("page_size", RMI_INT, RMI_ACCESS_PUBLIC_READ, "4096"),
    RMI_VAR_GETTER("total_bytes", RMI_INT, RMI_ACCESS_PUBLIC_READ, mget_total_bytes, NULL),
    RMI_VAR_GETTER("free_bytes", RMI_INT, RMI_ACCESS_PUBLIC_READ, mget_free_bytes, NULL),
    RMI_VAR_GETTER("used_bytes", RMI_INT, RMI_ACCESS_PUBLIC_READ, mget_used_bytes, NULL),
    RMI_VAR_GETTER("total_pages", RMI_INT, RMI_ACCESS_PUBLIC_READ, mget_total_pages, NULL),
    RMI_VAR_GETTER("free_pages", RMI_INT, RMI_ACCESS_PUBLIC_READ, mget_free_pages, NULL),
    RMI_VAR_GETTER("heap_total", RMI_INT, RMI_ACCESS_PUBLIC_READ, mget_heap_total, NULL),
    RMI_VAR_GETTER("heap_used", RMI_INT, RMI_ACCESS_PUBLIC_READ, mget_heap_used, NULL),
    RMI_VAR_GETTER("heap_mapped", RMI_INT, RMI_ACCESS_PUBLIC_READ, mget_heap_mapped, NULL),
    RMI_VAR_GETTER("heap_grow_count", RMI_INT, RMI_ACCESS_PUBLIC_READ, mget_heap_grow_count, NULL),
    RMI_FUNC_DEF("alloc", RMI_ACCESS_PRIVATE, mfn_alloc, NULL, "(size:int) -> int"),
    RMI_FUNC_DEF("free", RMI_ACCESS_PRIVATE, mfn_free, NULL, "(addr:int)"),
    RMI_FUNC_DEF("page_alloc", RMI_ACCESS_PRIVATE, mfn_page_alloc, NULL, "(count:int) -> int"),
    RMI_FUNC_DEF("page_free", RMI_ACCESS_PRIVATE, mfn_page_free, NULL, "(phys:int, count:int)"),
    RMI_SYM_LAST,
};

RMI_SPACE_REGISTER(memory, "memory accounting and allocation", RMI_ACCESS_PUBLIC_READ, memory_syms);
