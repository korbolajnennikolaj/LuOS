// SPDX-License-Identifier: MIT
#include "host.h"
#include "components/Memory/vmm.h"
#include "components/Memory/pmm.h"
#define vmm_invlpg(v) ((void)(v))
#define MM_H
/* Page-table "physical" addresses point into this ordinary host array. */
static inline uint64_t mm_phys_to_virt(uint64_t p) { return p; }
#include "components/Memory/vmm.c"

static _Alignas(4096) unsigned char tables[32][PAGE_SIZE];
static size_t ntables;
static int deny_tables;
uint64_t pmm_alloc_page(void) {
    return deny_tables || ntables == 32 ? 0 : (uint64_t)tables[ntables++];
}
void tlb_shootdown(uint64_t v, uint64_t s) { (void)v; (void)s; }
uint64_t pat_large_to_4k(uint64_t e) { (void)e; return 0; }
uint64_t pat_pte_bits(enum vmm_cache_type t, bool l) { (void)t; (void)l; return 0; }
const char *pat_type_name(enum vmm_cache_type t) { (void)t; return "mock"; }

int main(int argc, char **argv) {
    (void)argv;
    uint64_t phys = 0x200000, ids[VMM_MAX_MAPPINGS];
    kernel_pml4_phys = pmm_alloc_page();
    deny_tables = 1;
    CHECK(!vmm_vmap(&phys, 1, 0, VMM_CACHE_WB) && !vmap_arena.used);
    deny_tables = 0;
    for (int i = 0; i < VMM_MAX_MAPPINGS; i++) {
        ids[i] = vmm_vmap(&phys, 1, 0, VMM_CACHE_WB);
        CHECK(ids[i] && vmm_get_phys(kernel_pml4_phys, ids[i]) == phys);
    }
    if (argc == 1) {
        CHECK(!vmm_ioremap(phys, PAGE_SIZE, VMM_CACHE_UC));
        CHECK(!vmm_vmap(&phys, 1, 0, VMM_CACHE_WB));
    }
    CHECK(!mmio_arena.used && vmap_arena.maps == VMM_MAX_MAPPINGS);
    for (int parity = 0; parity < 2; parity++) {
        for (int i = parity; i < VMM_MAX_MAPPINGS; i += 2) {
            vmm_vunmap(ids[i]);
            CHECK(!vmm_is_mapped(kernel_pml4_phys, ids[i]));
        }
    }
    CHECK(!vmap_arena.used && !vmap_arena.maps && vmap_arena.nfrag == 1);
    CHECK(vmap_arena.frag[0].start == VMM_VMAP_BASE && vmap_arena.frag[0].len == VMM_VMAP_SIZE);
    uint64_t mmio = vmm_ioremap(phys + 3, PAGE_SIZE, VMM_CACHE_UC);
    CHECK(mmio && vmm_get_phys(kernel_pml4_phys, mmio) == phys + 3);
    vmm_iounmap(mmio);
    CHECK(!mmio_arena.used && !mmio_arena.maps && mmio_arena.nfrag == 1);
    return 0;
}
