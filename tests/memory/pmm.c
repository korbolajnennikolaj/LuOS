// SPDX-License-Identifier: MIT
#include "host.h"
#include "components/Memory/pmm.c"

int main(void) {
    /* First free run spans two bitmap words, surrounded by reserved frames. */
    uint64_t bitmap[3] = {UINT64_MAX, UINT64_MAX, UINT64_MAX};
    pmm_bitmap = bitmap; pmm_total = 192; pmm_free = 0;
    _pmm_free_region(60 * PAGE_SIZE, 12 * PAGE_SIZE);
    CHECK(pmm_alloc_pages(7) == 60 * PAGE_SIZE);
    CHECK(pmm_alloc_pages(6) == 0 && pmm_free_page_count() == 5);
    pmm_free_pages(60 * PAGE_SIZE, 7);
    CHECK(!pmm_alloc_pages_below(10, 69 * PAGE_SIZE));
    CHECK(pmm_alloc_pages_aligned(4, 8, 68 * PAGE_SIZE) == 64 * PAGE_SIZE);
    CHECK(pmm_free_page_count() == 8);
    pmm_free_pages(64 * PAGE_SIZE, 4);
    CHECK(pmm_free_page_count() == 12);
    CHECK(!pmm_alloc_pages(0));
    return 0;
}
