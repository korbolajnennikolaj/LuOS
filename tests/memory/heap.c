// SPDX-License-Identifier: MIT
#include "host.h"
#include "components/Memory/heap.c"

uint64_t pmm_alloc_page(void) { return 0; }
void pmm_free_page(uint64_t p) { (void)p; abort(); }
uint64_t vmm_kernel_pml4(void) { abort(); }
int vmm_map_page(uint64_t t, uint64_t v, uint64_t p, uint64_t f) {
    (void)t; (void)v; (void)p; (void)f; abort();
}

static _Alignas(4096) unsigned char storage[16384];
static int tree_height(rb_node_t *n, rb_node_t *parent) {
    if (!n) return 1;
    if (n->parent != parent || (rb_is_red(n) && (rb_is_red(n->left) || rb_is_red(n->right)))) return -1;
    int a = tree_height(n->left, n), b = tree_height(n->right, n);
    return a < 0 || a != b ? -1 : a + (n->color == RB_BLACK);
}

static int verify_heap(void) {
    size_t used = 0, nf = 0, nb = 0;
    uintptr_t at = heap_start;
    int last_free = 0;
    for (; at < heap_end; ++nb) {
        block_t *b = addr_find(at);
        CHECK(b && b->magic == BLOCK_MAGIC && b->size && b->size <= heap_end - at - BLOCK_SIZE);
        if (b->is_free) { CHECK(!last_free); nf++; } else used += b->size;
        last_free = b->is_free;
        at += BLOCK_SIZE + b->size;
    }
    CHECK(at == heap_end && used == heap_get_used());
    CHECK(rb_color(addr_root.node) == RB_BLACK && tree_height(addr_root.node, NULL) > 0);
    CHECK(rb_color(size_root.node) == RB_BLACK && tree_height(size_root.node, NULL) > 0);
    /* Check both sorted indexes against the physical walk, including membership counts. */
    for (int index = 0; index < 2; index++) {
        rb_node_t *n = index ? size_root.node : addr_root.node, *stack[64];
        size_t sp = 0, count = 0;
        block_t *prev = NULL;
        while (sp || n) {
            while (n) { CHECK(sp < 64); stack[sp++] = n; n = n->left; }
            n = stack[--sp];
            block_t *b = index ? SIZE_ENTRY(n) : ADDR_ENTRY(n);
            CHECK(!prev || (index ? size_cmp(prev, b) < 0 : (uintptr_t)prev < (uintptr_t)b));
            CHECK(!index || (b->is_free && addr_find((uintptr_t)b) == b));
            prev = b; count++; n = n->right;
        }
        CHECK(count == (index ? nf : nb));
    }
    return 0;
}

int main(void) {
    heap_init((uintptr_t)storage, sizeof storage);
    unsigned char *p = kmalloc(8192);
    CHECK(p);
    for (int i = 0; i < 128; i++) p[i] = (unsigned char)i;
    CHECK(krealloc(p, 128) == p);
    for (int i = 0; i < 128; i++) CHECK(p[i] == i);
    CHECK(verify_heap() == 0);
    void *q = kmalloc(12000);
    CHECK(q);
    kfree(q); kfree(p);
    void *slots[32];
    for (int i = 0; i < 32; i++) {
        slots[i] = kmalloc_aligned(16 + 7*i, i % 2 ? 64 : 16);
        CHECK(slots[i] && verify_heap() == 0);
    }
    for (int i = 0; i < 32; i++) { kfree(slots[(i*13)%32]); CHECK(verify_heap() == 0); }
    CHECK(!heap_get_used() && size_find_best(sizeof storage - BLOCK_SIZE));
    return 0;
}
