// In-memory filesystem. Directories keep their entries sorted by name, so
// every path component is resolved with a binary search.
#include "os.h"

struct node *fs_root;
extern const u8 rootfs_blob[];

// Index of name in dir, or ~(insertion point).
static int search(struct node *dir, const char *name) {
    int lo = 0, hi = dir->nkids;
    while (lo < hi) {
        int mid = (lo + hi) / 2, c = strcmp(name, dir->kids[mid]->name);
        if (!c) return mid;
        if (c < 0) hi = mid;
        else lo = mid + 1;
    }
    return ~lo;
}
struct node *fs_child(struct node *dir, const char *name) {
    int i = search(dir, name);
    return i >= 0 ? dir->kids[i] : NULL;
}
static void attach(struct node *dir, struct node *n) {
    int i = ~search(dir, n->name);
    if (dir->nkids == dir->kidcap) {
        dir->kidcap = dir->kidcap ? dir->kidcap * 2 : 8;
        dir->kids = krealloc(dir->kids, dir->kidcap * sizeof *dir->kids);
    }
    memmove(dir->kids + i + 1, dir->kids + i, (dir->nkids - i) * sizeof *dir->kids);
    dir->kids[i] = n;
    dir->nkids++;
    n->parent = dir;
}
static void detach(struct node *n) {
    struct node *d = n->parent;
    int i = search(d, n->name);
    memmove(d->kids + i, d->kids + i + 1, (d->nkids - i - 1) * sizeof *d->kids);
    d->nkids--;
}
// Walks path. With create, a missing last component is added.
static struct node *walk(struct node *cwd, const char *path, bool create, bool dir) {
    struct node *n = *path == '/' || !cwd ? fs_root : cwd;
    if (*path == '~') {
        n = walk(NULL, HOME, false, true);
        path++;
    }
    while (*path) {
        while (*path == '/') path++;
        if (!*path) break;
        if (!n || !n->dir || n->gone) return NULL;
        char part[48];
        int len = 0;
        for (; *path && *path != '/'; path++) {
            if (len >= (int)sizeof part - 1) return NULL;
            part[len++] = *path;
        }
        part[len] = 0;
        if (!strcmp(part, ".")) continue;
        if (!strcmp(part, "..")) {
            if (n->parent) n = n->parent;
            continue;
        }
        struct node *c = fs_child(n, part);
        if (!c) {
            const char *rest = path;
            while (*rest == '/') rest++;
            if (!create || *rest) return NULL;
            c = kmalloc(sizeof *c);
            strlcpy(c->name, part, sizeof c->name);
            c->dir = dir;
            c->mtime = now_epoch();
            attach(n, c);
        }
        n = c;
    }
    return n;
}
struct node *fs_find(struct node *cwd, const char *path) { return walk(cwd, path, false, false); }
struct node *fs_create(struct node *cwd, const char *path, bool dir) { return walk(cwd, path, true, dir); }

// Writing past the end fills the gap with zeros. False if there is no room.
bool fs_write_at(struct node *n, u32 off, const void *data, u32 len) {
    u32 need = off + len;
    if (n->dir || n->gen || need < off) return false;
    if (need > n->cap) { // also the first write to a file from the kernel image
        u32 cap = MAX(MAX(need, n->size) + need / 2, 64u);
        u8 *d = cap < need || cap + (8 << 20) > mem_total() - mem_used() ? NULL : kmalloc_try(cap);
        if (!d) return false;
        memcpy(d, n->data, n->size);
        if (n->cap) kfree(n->data);
        n->data = d;
        n->cap = cap;
    }
    if (off > n->size) memset(n->data + n->size, 0, off - n->size);
    memcpy(n->data + off, data, len);
    n->size = MAX(n->size, need);
    n->mtime = now_epoch();
    return true;
}
bool fs_write(struct node *n, const void *data, u32 len, bool append) {
    if (n->dir || n->gen) return false;
    if (!append) n->size = 0;
    return fs_write_at(n, n->size, data, len);
}
struct node *fs_ref(struct node *n) {
    n->refs++;
    return n;
}
static void release(struct node *n) {
    if (!n->gone || n->refs) return;
    if (n->cap) kfree(n->data);
    kfree(n->kids);
    kfree(n);
}
void fs_unref(struct node *n) {
    n->refs--;
    release(n);
}
void fs_remove(struct node *n) {
    while (n->nkids) fs_remove(n->kids[n->nkids - 1]);
    if (n->parent) detach(n);
    n->parent = NULL;
    n->gone = true;
    release(n);
}
bool fs_move(struct node *n, struct node *dir, const char *name) {
    for (struct node *p = dir; p; p = p->parent)
        if (p == n) return false; // into itself
    if (fs_child(dir, name)) return false;
    detach(n);
    strlcpy(n->name, name, sizeof n->name);
    attach(dir, n);
    return true;
}
char *fs_read(struct node *n, u32 *len) {
    u32 cap = n->gen ? 16384 : n->size + 1, size = n->size;
    char *b = kmalloc(cap);
    if (n->gen) size = n->gen(b, cap);
    else memcpy(b, n->data, size);
    b[size] = 0;
    if (len) *len = size;
    return b;
}
void fs_path(struct node *n, char *buf, int cap) {
    if (!n->parent) { strlcpy(buf, n == fs_root ? "/" : "(removed)", cap); return; }
    char up[256] = "";
    if (n->parent != fs_root) fs_path(n->parent, up, sizeof up);
    snprintf(buf, cap, "%s/%s", up, n->name);
}

// ---- /proc --------------------------------------------------------------
static int gen_meminfo(char *b, int cap) {
    return snprintf(b, cap, "MemTotal: %8u kB\nMemUsed:  %8u kB\nMemFree:  %8u kB\nProgMem:  %8u kB\nProgFree: %8u kB\n",
                    mem_total() / 1024, mem_used() / 1024, (mem_total() - mem_used()) / 1024, vm_total() / 1024,
                    vm_available() / 1024);
}
static int gen_uptime(char *b, int cap) {
    return snprintf(b, cap, "%u.%02u\n", ticks_ms / 1000, ticks_ms % 1000 / 10);
}
static int gen_cpuinfo(char *b, int cap) {
    return snprintf(b, cap, "vendor_id : %s\ncpu MHz   : %u\nring      : 0 (it's all kernel down here)\n",
                    cpu_vendor(), cpu_mhz);
}
static int gen_kmsg(char *b, int cap) {
    int n = MIN(klog_len, cap - 1);
    memcpy(b, klog_buf, n);
    return n;
}
static int gen_version(char *b, int cap) {
    return snprintf(b, cap, OS_NAME " " OS_VERSION " i686, built with " __VERSION__ "\n");
}

// Blob: u32 count, then per file: u32 mtime, u32 size, u32 pathlen, path
// (NUL-padded to 4), data (padded to 4). Parents come before children.
void fs_init(void) {
    fs_root = kmalloc(sizeof *fs_root);
    fs_root->dir = true;
    const u8 *p = rootfs_blob;
    u32 count = *(const u32 *)p, bytes = 0;
    p += 4;
    for (u32 i = 0; i < count; i++) {
        const u32 *h = (const u32 *)p;
        const char *path = (const char *)(h + 3);
        bool dir = h[1] == 0xffffffff;
        struct node *n = fs_create(NULL, path, dir);
        n->mtime = h[0];
        p = (const u8 *)path + h[2];
        if (dir) continue;
        n->data = (u8 *)p;
        n->size = h[1];
        bytes += n->size;
        p += (n->size + 3) & ~3u;
    }
    static const struct { const char *path; int (*gen)(char *, int); } proc[] = {
        {"/proc/cpuinfo", gen_cpuinfo}, {"/proc/kmsg", gen_kmsg},       {"/proc/meminfo", gen_meminfo},
        {"/proc/uptime", gen_uptime},   {"/proc/version", gen_version},
    };
    fs_create(NULL, "/proc", true);
    for (int i = 0; i < LEN(proc); i++) fs_create(NULL, proc[i].path, false)->gen = proc[i].gen;
    fs_create(NULL, "/tmp", true);
    klog("fs: %u entries, %u KiB", count, bytes / 1024);
}
