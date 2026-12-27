// First-fit heap. Blocks form one address-ordered list, so freeing can merge
// a block with its neighbours immediately.
#include "os.h"

struct block {
    u32 size; // payload bytes
    u32 used;
    struct block *prev, *next;
};
static struct block *heap;
static u32 total, used;

void mem_init(u32 start, u32 end) {
    start = (start + 15) & ~15u;
    heap = (struct block *)start;
    *heap = (struct block){(end - start - sizeof *heap) & ~15u, 0, NULL, NULL};
    total = heap->size;
}
void *kmalloc_try(u32 n) {
    if (n > total) return NULL;
    n = MAX(16u, (n + 15) & ~15u);
    for (struct block *b = heap; b; b = b->next) {
        if (b->used || b->size < n) continue;
        if (b->size >= n + sizeof *b + 16) {
            struct block *rest = (struct block *)((u8 *)(b + 1) + n);
            *rest = (struct block){b->size - n - sizeof *b, 0, b, b->next};
            if (b->next) b->next->prev = rest;
            b->next = rest;
            b->size = n;
        }
        b->used = 1;
        used += b->size;
        return memset(b + 1, 0, b->size);
    }
    return NULL;
}
void *kmalloc(u32 n) {
    void *p = kmalloc_try(n);
    if (!p) __asm__ volatile("int $4"); // out of memory: shows the panic screen
    return p;
}
static void merge_next(struct block *b) {
    struct block *n = b->next;
    if (!n || n->used) return;
    b->size += n->size + sizeof *n;
    b->next = n->next;
    if (n->next) n->next->prev = b;
}
void kfree(void *p) {
    if (!p) return;
    struct block *b = (struct block *)p - 1;
    b->used = 0;
    used -= b->size;
    merge_next(b);
    if (b->prev && !b->prev->used) merge_next(b->prev);
}
void *krealloc(void *p, u32 n) {
    if (!p) return kmalloc(n);
    u32 old = ((struct block *)p - 1)->size;
    if (old >= n) return p;
    void *q = kmalloc(n);
    memcpy(q, p, old);
    kfree(p);
    return q;
}
u32 mem_total(void) { return total; }
u32 mem_used(void) { return used; }
