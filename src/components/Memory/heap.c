// SPDX-License-Identifier: MIT
// Copyright (c) 2026 korbolajnennikolaj

#include "heap.h"

#include "components/logger.h"
#include "components/Memory/pmm.h"
#include "components/Memory/vmm.h"
#include "kernel/scheduler/spinlock.h"

#include <stddef.h>

#define ALIGN 16UL
#define ALIGN_MASK (ALIGN - 1UL)
#define ALIGN_UP(x) (((x) + ALIGN_MASK) & ~ALIGN_MASK)

#define MIN_SPLIT (sizeof(block_t) + ALIGN)

typedef enum { RB_RED = 0, RB_BLACK = 1 } rb_color_t;

typedef struct rb_node {
    struct rb_node *left, *right, *parent;
    rb_color_t color;
} rb_node_t;

typedef struct rb_root {
    rb_node_t *node;
} rb_root_t;

typedef struct block {

    rb_node_t addr_rb;

    rb_node_t size_rb;

    size_t size;

    int is_free;

    uint32_t magic;
} block_t;

#define BLOCK_MAGIC 0x4C754F53u

#define BLOCK_SIZE sizeof(block_t)

#define BLOCK_DATA(b) ((void*)((uintptr_t)(b) + BLOCK_SIZE))

#define DATA_BLOCK(p) ((block_t*)((uintptr_t)(p) - BLOCK_SIZE))

static rb_root_t addr_root;
static rb_root_t size_root;
static size_t heap_used = 0;
static size_t heap_total = 0;
static spinlock_t heap_lock = SPINLOCK_INIT;

static uintptr_t heap_start = 0;
static uintptr_t heap_end = 0;
static uintptr_t heap_limit = 0;
static uint64_t heap_grow_count = 0;

#define HEAP_GROW_MIN (8UL * 1024 * 1024)
#define HEAP_MAP_FLAGS (VMM_FLAG_PRESENT | VMM_FLAG_WRITE)

size_t heap_get_used(void) { return heap_used; }
size_t heap_get_total(void) { return heap_total; }

static inline rb_node_t* rb_parent(rb_node_t *n) { return n->parent; }
static inline rb_color_t rb_color (rb_node_t *n) { return n ? n->color : RB_BLACK; }
static inline int rb_is_red(rb_node_t *n) { return n && n->color == RB_RED; }

static inline void rb_set_parent(rb_node_t *n, rb_node_t *p) { if (n) n->parent = p; }
static inline void rb_set_black (rb_node_t *n) { if (n) n->color = RB_BLACK; }
static inline void rb_set_red (rb_node_t *n) { if (n) n->color = RB_RED; }

static void rb_replace_child(rb_root_t *root, rb_node_t *p, rb_node_t *old_n, rb_node_t *new_n)
{
    if (!p)
        root->node = new_n;
    else if (p->left == old_n)
        p->left = new_n;
    else
        p->right = new_n;
    rb_set_parent(new_n, p);
}

static void rb_rotate_left(rb_root_t *root, rb_node_t *x)
{
    rb_node_t *y = x->right;
    rb_node_t *p = x->parent;

    x->right = y->left;
    rb_set_parent(y->left, x);

    y->left = x;
    x->parent = y;

    rb_replace_child(root, p, x, y);
}

static void rb_rotate_right(rb_root_t *root, rb_node_t *x)
{
    rb_node_t *y = x->left;
    rb_node_t *p = x->parent;

    x->left = y->right;
    rb_set_parent(y->right, x);

    y->right = x;
    x->parent = y;

    rb_replace_child(root, p, x, y);
}

static void rb_insert_fixup(rb_root_t *root, rb_node_t *n)
{
    while (rb_is_red(rb_parent(n))) {
        rb_node_t *p = rb_parent(n);
        rb_node_t *gp = rb_parent(p);

        if (p == gp->left) {
            rb_node_t *uncle = gp->right;
            if (rb_is_red(uncle)) {

                rb_set_black(p);
                rb_set_black(uncle);
                rb_set_red(gp);
                n = gp;
            } else {
                if (n == p->right) {

                    rb_rotate_left(root, p);
                    n = p;
                    p = rb_parent(n);
                }

                rb_set_black(p);
                rb_set_red(gp);
                rb_rotate_right(root, gp);
            }
        } else {
            rb_node_t *uncle = gp->left;
            if (rb_is_red(uncle)) {
                rb_set_black(p);
                rb_set_black(uncle);
                rb_set_red(gp);
                n = gp;
            } else {
                if (n == p->left) {
                    rb_rotate_right(root, p);
                    n = p;
                    p = rb_parent(n);
                }
                rb_set_black(p);
                rb_set_red(gp);
                rb_rotate_left(root, gp);
            }
        }
    }
    rb_set_black(root->node);
}

static void rb_delete_fixup(rb_root_t *root, rb_node_t *x, rb_node_t *x_parent)
{
    while (x != root->node && !rb_is_red(x)) {
        if (x == (x_parent ? x_parent->left : (rb_node_t*)0)) {
            rb_node_t *w = x_parent->right;
            if (rb_is_red(w)) {
                rb_set_black(w);
                rb_set_red(x_parent);
                rb_rotate_left(root, x_parent);
                w = x_parent->right;
            }
            if (!rb_is_red(w ? w->left : (rb_node_t*)0) &&
                !rb_is_red(w ? w->right : (rb_node_t*)0)) {
                rb_set_red(w);
                x = x_parent;
                x_parent = rb_parent(x);
            } else {
                if (!rb_is_red(w ? w->right : (rb_node_t*)0)) {
                    rb_set_black(w ? w->left : (rb_node_t*)0);
                    rb_set_red(w);
                    if (w) rb_rotate_right(root, w);
                    w = x_parent ? x_parent->right : (rb_node_t*)0;
                }
                if (w) w->color = x_parent ? x_parent->color : RB_BLACK;
                rb_set_black(x_parent);
                rb_set_black(w ? w->right : (rb_node_t*)0);
                rb_rotate_left(root, x_parent);
                break;
            }
        } else {
            rb_node_t *w = x_parent ? x_parent->left : (rb_node_t*)0;
            if (rb_is_red(w)) {
                rb_set_black(w);
                rb_set_red(x_parent);
                rb_rotate_right(root, x_parent);
                w = x_parent ? x_parent->left : (rb_node_t*)0;
            }
            if (!rb_is_red(w ? w->right : (rb_node_t*)0) &&
                !rb_is_red(w ? w->left : (rb_node_t*)0)) {
                rb_set_red(w);
                x = x_parent;
                x_parent = rb_parent(x);
            } else {
                if (!rb_is_red(w ? w->left : (rb_node_t*)0)) {
                    rb_set_black(w ? w->right : (rb_node_t*)0);
                    rb_set_red(w);
                    if (w) rb_rotate_left(root, w);
                    w = x_parent ? x_parent->left : (rb_node_t*)0;
                }
                if (w) w->color = x_parent ? x_parent->color : RB_BLACK;
                rb_set_black(x_parent);
                rb_set_black(w ? w->left : (rb_node_t*)0);
                rb_rotate_right(root, x_parent);
                break;
            }
        }
    }
    rb_set_black(x);
}

static void rb_erase(rb_root_t *root, rb_node_t *z)
{
    rb_node_t *x, *x_parent;
    rb_color_t removed_color;

    if (!z->left && !z->right) {

        x = NULL;
        x_parent = z->parent;
        removed_color = z->color;
        rb_replace_child(root, z->parent, z, NULL);
    } else if (!z->left || !z->right) {

        x = z->left ? z->left : z->right;
        x_parent = z->parent;
        removed_color = z->color;
        rb_replace_child(root, z->parent, z, x);
        rb_set_parent(x, z->parent);
    } else {

        rb_node_t *succ = z->right;
        while (succ->left) succ = succ->left;

        removed_color = succ->color;
        x = succ->right;
        x_parent = succ->parent;

        if (succ->parent == z) {
            x_parent = succ;
        } else {
            rb_replace_child(root, succ->parent, succ, succ->right);
            rb_set_parent(succ->right, succ->parent);
            succ->right = z->right;
            rb_set_parent(z->right, succ);
        }

        rb_replace_child(root, z->parent, z, succ);
        succ->left = z->left;
        rb_set_parent(z->left, succ);
        succ->color = z->color;
        rb_set_parent(succ, z->parent);
    }

    if (removed_color == RB_BLACK)
        rb_delete_fixup(root, x, x_parent);
}

#define ADDR_ENTRY(n) ((block_t*)((uintptr_t)(n) - __builtin_offsetof(block_t, addr_rb)))

static void addr_insert(block_t *b)
{
    rb_node_t **link = &addr_root.node;
    rb_node_t *parent = NULL;

    while (*link) {
        block_t *cur = ADDR_ENTRY(*link);
        parent = *link;
        if ((uintptr_t)b < (uintptr_t)cur)
            link = &(*link)->left;
        else
            link = &(*link)->right;
    }

    b->addr_rb.left = NULL;
    b->addr_rb.right = NULL;
    b->addr_rb.parent = parent;
    b->addr_rb.color = RB_RED;
    *link = &b->addr_rb;

    rb_insert_fixup(&addr_root, &b->addr_rb);
}

static void addr_erase(block_t *b)
{
    rb_erase(&addr_root, &b->addr_rb);
}

static block_t* addr_find_prev(uintptr_t addr)
{
    rb_node_t *n = addr_root.node;
    block_t *res = NULL;
    while (n) {
        block_t *cur = ADDR_ENTRY(n);
        if ((uintptr_t)cur < addr) {
            res = cur;
            n = n->right;
        } else {
            n = n->left;
        }
    }
    return res;
}

static block_t* addr_find_next(uintptr_t addr)
{
    rb_node_t *n = addr_root.node;
    block_t *res = NULL;
    while (n) {
        block_t *cur = ADDR_ENTRY(n);
        if ((uintptr_t)cur > addr) {
            res = cur;
            n = n->left;
        } else {
            n = n->right;
        }
    }
    return res;
}

static __attribute__((unused)) block_t* addr_find(uintptr_t addr)
{
    rb_node_t *n = addr_root.node;
    while (n) {
        block_t *cur = ADDR_ENTRY(n);
        uintptr_t ca = (uintptr_t)cur;
        if (addr == ca) return cur;
        n = (addr < ca) ? n->left : n->right;
    }
    return NULL;
}

#define SIZE_ENTRY(n) ((block_t*)((uintptr_t)(n) - __builtin_offsetof(block_t, size_rb)))

static inline int size_cmp(block_t *a, block_t *b)
{
    if (a->size != b->size)
        return (a->size < b->size) ? -1 : 1;
    if ((uintptr_t)a != (uintptr_t)b)
        return ((uintptr_t)a < (uintptr_t)b) ? -1 : 1;
    return 0;
}

static void size_insert(block_t *b)
{
    rb_node_t **link = &size_root.node;
    rb_node_t *parent = NULL;

    while (*link) {
        block_t *cur = SIZE_ENTRY(*link);
        parent = *link;
        link = (size_cmp(b, cur) < 0) ? &(*link)->left : &(*link)->right;
    }

    b->size_rb.left = NULL;
    b->size_rb.right = NULL;
    b->size_rb.parent = parent;
    b->size_rb.color = RB_RED;
    *link = &b->size_rb;

    rb_insert_fixup(&size_root, &b->size_rb);
}

static void size_erase(block_t *b)
{
    rb_erase(&size_root, &b->size_rb);
}

static block_t* size_find_best(size_t needed)
{
    rb_node_t *n = size_root.node;
    block_t *res = NULL;
    while (n) {
        block_t *cur = SIZE_ENTRY(n);
        if (cur->size >= needed) {
            res = cur;
            n = n->left;
        } else {
            n = n->right;
        }
    }
    return res;
}

static void block_split(block_t *b, size_t size)
{
    size_t remaining = b->size - size - BLOCK_SIZE;
    block_t *tail = (block_t*)((uintptr_t)b + BLOCK_SIZE + size);

    tail->size = remaining;
    tail->is_free = 1;
    tail->magic = BLOCK_MAGIC;

    b->size = size;

    addr_insert(tail);
    size_insert(tail);
}

static void block_merge_right(block_t *b, block_t *next)
{
    if (next->is_free)
        size_erase(next);
    addr_erase(next);
    b->size += BLOCK_SIZE + next->size;
}

void heap_init(uintptr_t addr, size_t size)
{
    addr_root.node = NULL;
    size_root.node = NULL;
    heap_used = 0;
    heap_total = size - BLOCK_SIZE;

    block_t *b = (block_t*)addr;
    b->size = heap_total;
    b->is_free = 1;
    b->magic = BLOCK_MAGIC;

    addr_insert(b);
    size_insert(b);

    heap_start = addr;
    heap_end = addr + size;

    LOG_DEBUG("heap initialized at 0x%llx, %llu bytes usable",
              (unsigned long long)addr, (unsigned long long)heap_total);
}

void heap_enable_growth(uintptr_t limit)
{
    heap_limit = limit;
}

static int heap_grow_locked(size_t need)
{
    if (!heap_limit || heap_end >= heap_limit) return 0;

    uint64_t bytes = need + 4 * BLOCK_SIZE + 2 * ALIGN;
    if (bytes < HEAP_GROW_MIN) bytes = HEAP_GROW_MIN;
    bytes = PAGE_ALIGN(bytes);
    if (heap_end + bytes > heap_limit) bytes = heap_limit - heap_end;

    uint64_t mapped = 0;
    while (mapped < bytes) {
        uint64_t phys = pmm_alloc_page();
        if (!phys) break;
        if (vmm_map_page(vmm_kernel_pml4(), heap_end + mapped, phys, HEAP_MAP_FLAGS) != 0) {
            pmm_free_page(phys);
            break;
        }
        mapped += PAGE_SIZE;
    }
    if (!mapped) return 0;

    uintptr_t region = heap_end;
    heap_end += mapped;
    heap_grow_count++;

    block_t *prev = addr_find_prev(region);
    if (prev && prev->is_free && (uintptr_t)prev + BLOCK_SIZE + prev->size == region) {
        size_erase(prev);
        prev->size += mapped;
        size_insert(prev);
        heap_total += mapped;
    } else {
        block_t *b = (block_t*)region;
        b->size = mapped - BLOCK_SIZE;
        b->is_free = 1;
        b->magic = BLOCK_MAGIC;
        addr_insert(b);
        size_insert(b);
        heap_total += mapped - BLOCK_SIZE;
    }
    return 1;
}

size_t heap_get_mapped(void) { return (size_t)(heap_end - heap_start); }

size_t heap_block_size(const void *ptr)
{
    if (!ptr) return 0;
    return DATA_BLOCK(ptr)->size;
}
uint64_t heap_get_grow_count(void) { return heap_grow_count; }

static void* kmalloc_impl(size_t size)
{
    if (size == 0 || size > SIZE_MAX - ALIGN_MASK) return NULL;

    size = ALIGN_UP(size);

    block_t *b = size_find_best(size);
    if (!b && heap_grow_locked(size)) b = size_find_best(size);
    if (!b) return NULL;

    size_erase(b);

    if (b->size >= size + BLOCK_SIZE + MIN_SPLIT)
        block_split(b, size);

    b->is_free = 0;
    heap_used += b->size;

    return BLOCK_DATA(b);
}

static void* kmalloc_aligned_impl(size_t size, size_t align)
{
    if (size == 0 || align > SIZE_MAX / 2) return NULL;
    if (align <= ALIGN) return kmalloc_impl(size);
    if (align & (align - 1)) return NULL;

    if (size > SIZE_MAX - ALIGN_MASK) return NULL;
    size = ALIGN_UP(size);

    size_t extra = 2 * align;
    if (extra > SIZE_MAX - (2 * BLOCK_SIZE + 2 * MIN_SPLIT)) return NULL;
    extra += 2 * BLOCK_SIZE + 2 * MIN_SPLIT;
    if (size > SIZE_MAX - extra) return NULL;

    size_t need = size + extra;
    block_t *b = size_find_best(need);
    if (!b && heap_grow_locked(need)) b = size_find_best(need);
    if (!b) return NULL;

    size_erase(b);

    size_t span = b->size;
    uintptr_t data = (uintptr_t)BLOCK_DATA(b);
    uintptr_t target = (data + align - 1) & ~((uintptr_t)align - 1);
    uintptr_t hdr = target - BLOCK_SIZE;

    while (hdr > (uintptr_t)b && (size_t)(hdr - (uintptr_t)b) < BLOCK_SIZE + MIN_SPLIT) {
        target += align;
        hdr = target - BLOCK_SIZE;
    }
    if (target + size > data + span) {
        size_insert(b);
        return NULL;
    }

    if (hdr == (uintptr_t)b) {
        b->is_free = 0;
        if (b->size >= size + BLOCK_SIZE + MIN_SPLIT)
            block_split(b, size);
        heap_used += b->size;
        return BLOCK_DATA(b);
    }

    b->size = (size_t)(hdr - (uintptr_t)b) - BLOCK_SIZE;
    b->is_free = 1;
    size_insert(b);

    block_t *nb = (block_t *)hdr;
    nb->size = span - (size_t)(hdr - (uintptr_t)b);
    nb->is_free = 0;
    nb->magic = BLOCK_MAGIC;
    addr_insert(nb);

    if (nb->size >= size + BLOCK_SIZE + MIN_SPLIT)
        block_split(nb, size);

    heap_used += nb->size;

    return BLOCK_DATA(nb);
}

void* kmalloc(size_t size)
{
    uint64_t flags = spin_lock_irqsave(&heap_lock);
    void *p = kmalloc_impl(size);
    size_t used = heap_used;
    spin_unlock_irqrestore(&heap_lock, flags);
    if (!p && size)
        LOG_WARNING("kmalloc(%llu) failed, %llu of %llu bytes in use",
                    (unsigned long long)size, (unsigned long long)used, (unsigned long long)heap_total);
    return p;
}

void* kmalloc_aligned(size_t size, size_t align)
{
    uint64_t flags = spin_lock_irqsave(&heap_lock);
    void *p = kmalloc_aligned_impl(size, align);
    spin_unlock_irqrestore(&heap_lock, flags);
    return p;
}

static int block_check(block_t *b, const void *ptr, void *caller)
{
    if ((uintptr_t)b < heap_start || (uintptr_t)b >= heap_end || b->magic != BLOCK_MAGIC) {
        LOG_ERROR("heap: bad block header for %p (freed or resized from %p), header %016llx %016llx", ptr, caller,
                  (unsigned long long)((uint64_t *)b)[8], (unsigned long long)((uint64_t *)b)[9]);
        return -1;
    }
    uintptr_t end = (uintptr_t)b + BLOCK_SIZE + b->size;
    if (end > (uintptr_t)b && end < heap_end && ((block_t *)end)->magic != BLOCK_MAGIC) {
        uint64_t *n = (uint64_t *)end;
        LOG_ERROR("heap: write past the end of %p (%llu bytes) detected when %p freed or resized it; next header "
                  "%016llx %016llx %016llx %016llx | %016llx %016llx", ptr, (unsigned long long)b->size, caller,
                  (unsigned long long)n[0], (unsigned long long)n[1], (unsigned long long)n[2],
                  (unsigned long long)n[3], (unsigned long long)n[8], (unsigned long long)n[9]);
        return -1;
    }
    return 0;
}

static void kfree_impl(void* ptr, void *caller)
{
    if (!ptr) return;

    block_t *b = DATA_BLOCK(ptr);
    if (block_check(b, ptr, caller)) return;
    if (b->is_free) {
        LOG_WARNING("double free of %p ignored (from %p)", ptr, caller);
        return;
    }

    heap_used -= b->size;
    b->is_free = 1;

    uintptr_t b_end = (uintptr_t)b + BLOCK_SIZE + b->size;
    block_t *next = addr_find_next((uintptr_t)b);

    if (next && (uintptr_t)next == b_end && next->is_free)
        block_merge_right(b, next);

    block_t *prev = addr_find_prev((uintptr_t)b);
    if (prev) {
        uintptr_t prev_end = (uintptr_t)prev + BLOCK_SIZE + prev->size;
        if (prev_end == (uintptr_t)b && prev->is_free) {

            size_erase(prev);
            addr_erase(b);
            prev->size += BLOCK_SIZE + b->size;
            b = prev;
        }
    }

    size_insert(b);
}

void kfree(void* ptr)
{
    uint64_t flags = spin_lock_irqsave(&heap_lock);
    kfree_impl(ptr, __builtin_return_address(0));
    spin_unlock_irqrestore(&heap_lock, flags);
}

void* krealloc(void* ptr, size_t size)
{
    if (!ptr) return kmalloc(size);
    if (size == 0) { kfree(ptr); return NULL; }
    if (size > SIZE_MAX - ALIGN_MASK) return NULL;

    size = ALIGN_UP(size);

    uint64_t flags = spin_lock_irqsave(&heap_lock);

    block_t *b = DATA_BLOCK(ptr);
    if (block_check(b, ptr, __builtin_return_address(0))) {
        spin_unlock_irqrestore(&heap_lock, flags);
        return NULL;
    }
    if (b->is_free) {
        LOG_WARNING("krealloc of freed block %p ignored", ptr);
        spin_unlock_irqrestore(&heap_lock, flags);
        return NULL;
    }

    if (b->size >= size) {

        if (b->size >= size + BLOCK_SIZE + MIN_SPLIT) {
            size_t old_size = b->size;
            /* Keep one free extent per contiguous run, even when shrinking. */
            block_t *next = addr_find_next((uintptr_t)b);
            if (next && next->is_free && (uintptr_t)next == (uintptr_t)BLOCK_DATA(b) + old_size)
                block_merge_right(b, next);
            block_split(b, size);
            heap_used -= (old_size - b->size);
        }
        spin_unlock_irqrestore(&heap_lock, flags);
        return ptr;
    }

    uintptr_t b_end = (uintptr_t)b + BLOCK_SIZE + b->size;
    block_t *next = addr_find_next((uintptr_t)b);

    if (next && (uintptr_t)next == b_end && next->is_free) {
        size_t combined = b->size + BLOCK_SIZE + next->size;
        if (combined >= size) {
            size_erase(next);
            addr_erase(next);

            heap_used -= b->size;
            b->size = combined;
            if (b->size >= size + BLOCK_SIZE + MIN_SPLIT)
                block_split(b, size);
            heap_used += b->size;
            spin_unlock_irqrestore(&heap_lock, flags);
            return ptr;
        }
    }

    size_t align = (uintptr_t)ptr ? (size_t)1UL << __builtin_ctzll((uintptr_t)ptr) : 1;
    if (align > 4096) align = 4096;
    void *new_ptr = kmalloc_aligned_impl(size, align);
    if (!new_ptr) {
        spin_unlock_irqrestore(&heap_lock, flags);
        LOG_WARNING("krealloc(%p, %llu) failed", ptr, (unsigned long long)size);
        return NULL;
    }

    unsigned char *src = (unsigned char*)ptr;
    unsigned char *dst = (unsigned char*)new_ptr;
    size_t copy_sz = b->size;
    for (size_t i = 0; i < copy_sz; i++)
        dst[i] = src[i];

    kfree_impl(ptr, __builtin_return_address(0));
    spin_unlock_irqrestore(&heap_lock, flags);
    return new_ptr;
}
