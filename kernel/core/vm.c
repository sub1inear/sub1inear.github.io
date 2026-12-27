// Virtual memory. The kernel sees all of RAM at its physical address, below
// 1 GiB, in every address space. Programs live from USER_BASE to USER_END.
// Their pages come from a pool that the kernel heap never touches; after a
// fork both sides share pages until one of them writes.
#include "os.h"

enum { P_PRESENT = 1, P_WRITE = 2, P_USER = 4, P_LARGE = 0x80, P_COW = 0x200 };
#define ADDR(e) ((e) & ~0xfffu)
#define FIRST (USER_BASE >> 22)
#define LAST (USER_END >> 22)

static u32 kernel_pd[1024] __attribute__((aligned(4096)));
static u32 low_table[1024] __attribute__((aligned(4096)));
static u32 pool, npages, nfree, *free_pages;
static u16 *refs;
static u32 *active;

static inline void load_cr3(u32 *pd) { __asm__ volatile("mov %0, %%cr3" ::"r"(pd) : "memory"); }
static inline void invalidate(u32 a) { __asm__ volatile("invlpg (%0)" ::"r"(a) : "memory"); }

void vm_init(u32 start, u32 end) {
    pool = start;
    npages = (end - start) / 4096;
    refs = kmalloc(npages * sizeof *refs);
    free_pages = kmalloc(npages * sizeof *free_pages);
    for (u32 i = 0; i < npages; i++) free_pages[nfree++] = pool + (npages - 1 - i) * 4096;

    // Page 0 stays out, so that a null pointer in the kernel is caught.
    for (u32 i = 1; i < 1024; i++) low_table[i] = i << 12 | P_PRESENT | P_WRITE;
    kernel_pd[0] = (u32)low_table | P_PRESENT | P_WRITE;
    for (u32 i = 1; i < FIRST && i << 22 < end; i++) kernel_pd[i] = i << 22 | P_PRESENT | P_WRITE | P_LARGE;
    for (u32 i = 0; i < 16; i++) { // 64 MiB of video memory
        u32 a = (BOOTINFO->fb & ~0x3fffffu) + (i << 22);
        if (a >= USER_END) kernel_pd[a >> 22] = a | P_PRESENT | P_WRITE | P_LARGE;
    }
    u32 cr;
    __asm__ volatile("mov %%cr4, %0" : "=r"(cr));
    __asm__ volatile("mov %0, %%cr4" ::"r"(cr | 0x10)); // 4 MiB pages
    vm_use(NULL);
    __asm__ volatile("mov %%cr0, %0" : "=r"(cr));
    __asm__ volatile("mov %0, %%cr0" ::"r"(cr | 0x80010000)); // paging; read-only binds the kernel too
}
u32 vm_total(void) { return npages * 4096; }
u32 vm_available(void) { return nfree * 4096; }

static u32 page_new(void) { // zeroed; 0 when there is none
    if (!nfree) return 0;
    u32 p = free_pages[--nfree];
    refs[(p - pool) / 4096] = 1;
    memset((void *)p, 0, 4096);
    return p;
}
static void page_drop(u32 p) {
    if (!--refs[(p - pool) / 4096]) free_pages[nfree++] = p;
}

void vm_use(u32 *pd) {
    if (!pd) pd = kernel_pd;
    if (pd != active) load_cr3(active = pd);
}
u32 *vm_new(void) {
    u32 *pd = (u32 *)page_new();
    if (pd) memcpy(pd, kernel_pd, 4096);
    return pd;
}
void vm_free(u32 *pd) {
    if (!pd) return;
    if (pd == active) vm_use(NULL);
    for (u32 i = FIRST; i < LAST; i++) {
        if (!pd[i]) continue;
        u32 *table = (u32 *)ADDR(pd[i]);
        for (int k = 0; k < 1024; k++)
            if (table[k]) page_drop(ADDR(table[k]));
        page_drop((u32)table);
    }
    page_drop((u32)pd);
}
static u32 *entry(u32 *pd, u32 a, bool create) {
    u32 *dir = &pd[a >> 22];
    if (!*dir) {
        u32 t = create ? page_new() : 0;
        if (!t) return NULL;
        *dir = t | P_PRESENT | P_WRITE | P_USER;
    }
    return (u32 *)ADDR(*dir) + (a >> 12 & 1023);
}
u32 *vm_fork(u32 *pd) {
    u32 *copy = vm_new();
    if (!copy) return NULL;
    for (u32 i = FIRST; i < LAST; i++) {
        if (!pd[i]) continue;
        u32 *from = (u32 *)ADDR(pd[i]), *to = entry(copy, i << 22, true);
        if (!to) {
            vm_free(copy);
            copy = NULL;
            break;
        }
        for (int k = 0; k < 1024; k++) {
            if (!from[k]) continue;
            if (from[k] & P_WRITE) from[k] = (from[k] & ~P_WRITE) | P_COW;
            to[k] = from[k];
            refs[(ADDR(from[k]) - pool) / 4096]++;
        }
    }
    if (pd == active) load_cr3(pd); // forget the writable entries
    return copy;
}
// Makes the page at a usable: adds it if it is missing, copies it if it is
// shared and about to be written. False if out of memory or not allowed.
bool vm_touch(u32 *pd, u32 a, bool write, bool add) {
    if (a < USER_BASE || a >= USER_END) return false;
    u32 *e = entry(pd, a, add);
    if (!e) return false;
    if (!*e) {
        u32 p = add ? page_new() : 0;
        if (!p) return false;
        *e = p | P_PRESENT | P_WRITE | P_USER;
    } else if (write && !(*e & P_WRITE)) {
        if (!(*e & P_COW)) return false;
        u32 old = ADDR(*e);
        if (refs[(old - pool) / 4096] > 1) {
            u32 p = page_new();
            if (!p) return false;
            memcpy((void *)p, (void *)old, 4096);
            page_drop(old);
            old = p;
        }
        *e = old | P_PRESENT | P_WRITE | P_USER;
    }
    invalidate(a);
    return true;
}
// Fills memory of an address space that need not be the active one.
bool vm_store(u32 *pd, u32 a, const void *src, u32 n) {
    const u8 *s = src;
    while (n) {
        u32 k = MIN(n, 4096 - (a & 4095));
        if (!vm_touch(pd, a, true, true)) return false;
        memcpy((u8 *)ADDR(*entry(pd, a, false)) + (a & 4095), s, k);
        a += k, s += k, n -= k;
    }
    return true;
}
void vm_protect(u32 *pd, u32 a, u32 end) { // read-only from now on
    for (a = ADDR(a); a < end; a += 4096) {
        u32 *e = entry(pd, a, false);
        if (e && *e) *e &= ~P_WRITE;
        invalidate(a);
    }
}
void vm_unmap(u32 *pd, u32 a, u32 end) { // whole pages
    for (; a < end; a += 4096) {
        u32 *e = entry(pd, a, false);
        if (!e || !*e) continue;
        page_drop(ADDR(*e));
        *e = 0;
        invalidate(a);
    }
}
