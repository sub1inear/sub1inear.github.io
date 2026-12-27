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
u32 fs_changes;
static void changed(struct node *n) { // only /home is saved
    fs_changes++;
    while (n->parent && n->parent != fs_root) n = n->parent;
    if (n->parent && !strcmp(n->name, "home")) disk_changed();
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
            c->own = true;
            c->dirty = !dir;
            c->mtime = now_epoch();
            attach(n, c);
            changed(c);
        }
        n = c;
    }
    return n;
}
struct node *fs_find(struct node *cwd, const char *path) { return walk(cwd, path, false, false); }
struct node *fs_create(struct node *cwd, const char *path, bool dir) { return walk(cwd, path, true, dir); }

bool fs_load(struct node *n) { return n->data || !n->size || n->dir || n->gen || disk_load(n); }

// Writing past the end fills the gap with zeros. False if there is no room.
bool fs_write_at(struct node *n, u32 off, const void *data, u32 len) {
    u32 need = off + len;
    if (n->dir || n->gen || need < off || !fs_load(n)) return false;
    if (need > n->size && !disk_room(need - n->size)) return false;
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
    n->own = true;
    n->dirty = 1;
    changed(n);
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
    disk_forget(n);
    for (struct hidden *h = n->hidden, *next; h; h = next) next = h->next, kfree(h);
    kfree(n->kids);
    kfree(n);
}
void fs_unref(struct node *n) {
    n->refs--;
    release(n);
}
// Remembers that a file of the system image is not wanted here any more.
static void hide(struct node *n) {
    if (!n->system || !n->parent) return;
    struct hidden *h = kmalloc(sizeof *h);
    strlcpy(h->name, n->name, sizeof h->name);
    h->next = n->parent->hidden;
    n->parent->hidden = h;
}
void fs_remove(struct node *n) {
    while (n->nkids) fs_remove(n->kids[n->nkids - 1]);
    hide(n);
    changed(n);
    if (n->parent) detach(n);
    n->parent = NULL;
    n->gone = true;
    release(n);
}
static void adopt(struct node *n) { // system files that move become ordinary ones
    if (!n->own) n->own = true, n->dirty = !n->dir;
    n->system = false;
    for (int i = 0; i < n->nkids; i++) adopt(n->kids[i]);
}
bool fs_move(struct node *n, struct node *dir, const char *name) {
    for (struct node *p = dir; p; p = p->parent)
        if (p == n) return false; // into itself
    if (fs_child(dir, name)) return false;
    hide(n);
    adopt(n);
    changed(n);
    detach(n);
    strlcpy(n->name, name, sizeof n->name);
    attach(dir, n);
    changed(n);
    return true;
}
char *fs_read(struct node *n, u32 *len) {
    if (len) *len = 0;
    if (!fs_load(n)) return kmalloc(1);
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
static int gen_null(char *b, int cap) { (void)b, (void)cap; return 0; }
static int gen_version(char *b, int cap) {
    return snprintf(b, cap, OS_NAME " " OS_VERSION " i686, built with " __VERSION__ "\n");
}

static void from_image(struct node *n) {
    n->own = false;
    n->dirty = 0;
    n->system = true;
    for (int i = 0; i < n->nkids; i++) from_image(n->kids[i]);
}
// Blob: u32 count, then per file: u32 mtime, u32 size, u32 pathlen, path
// (NUL-padded to 4), data (padded to 4). Parents come before children. Size -1
// means a directory; -2 another name for the file whose path follows.
static u32 load_image(const char *under, u32 *bytes) { // only what is below this path
    const u8 *p = rootfs_blob;
    u32 count = *(const u32 *)p, skip = strlen(under);
    p += 4;
    for (u32 i = 0; i < count; i++) {
        const u32 *h = (const u32 *)p;
        const char *path = (const char *)(h + 3);
        bool dir = h[1] == 0xffffffff;
        p = (const u8 *)path + h[2];
        if (!starts(path, under) || (skip && path[skip] && path[skip] != '/')) {
            p += h[1] == 0xfffffffe ? (strlen((const char *)p) + 4) & ~3u : dir ? 0 : (h[1] + 3) & ~3u;
            continue;
        }
        struct node *n = fs_create(NULL, path, dir);
        n->mtime = h[0];
        if (h[1] == 0xfffffffe) {
            struct node *same = fs_find(NULL, (const char *)p);
            n->data = same->data;
            n->size = same->size;
            p += (strlen((const char *)p) + 4) & ~3u;
            continue;
        }
        if (dir) continue;
        n->data = (u8 *)p;
        n->size = h[1];
        *bytes += n->size;
        p += (n->size + 3) & ~3u;
    }
    return count;
}
void fs_restore(const char *path) {
    struct node *n = fs_find(NULL, path);
    u32 bytes = 0;
    if (n) {
        while (n->nkids) fs_remove(n->kids[n->nkids - 1]);
        for (struct hidden *h = n->hidden, *next; h; h = next) next = h->next, kfree(h);
        n->hidden = NULL;
    }
    load_image(path, &bytes);
    if (!(n = fs_find(NULL, path))) return;
    from_image(n);
    for (struct hidden **h = n->parent ? &n->parent->hidden : NULL; h && *h;) { // the folder itself had been removed
        struct hidden *gone = *h;
        if (strcmp(gone->name, n->name)) { h = &gone->next; continue; }
        *h = gone->next;
        kfree(gone);
    }
    changed(n);
}
void fs_init(void) {
    fs_root = kmalloc(sizeof *fs_root);
    fs_root->dir = true;
    u32 bytes = 0, count = load_image("", &bytes);
    static const struct { const char *path; int (*gen)(char *, int); } proc[] = {
        {"/proc/cpuinfo", gen_cpuinfo}, {"/proc/kmsg", gen_kmsg},       {"/proc/meminfo", gen_meminfo},
        {"/proc/uptime", gen_uptime},   {"/proc/version", gen_version}, {"/proc/net", gen_net},
    };
    fs_create(NULL, "/proc", true);
    for (int i = 0; i < LEN(proc); i++) fs_create(NULL, proc[i].path, false)->gen = proc[i].gen;
    fs_create(NULL, "/tmp", true);
    fs_create(NULL, "/dev", true);
    struct node *null = fs_create(NULL, "/dev/null", false);
    null->gen = gen_null;
    null->null = true;
    fs_create(NULL, "/dev/audio", false)->gen = gen_null;
    fs_create(NULL, "/dev/tty", false)->gen = gen_null; // opening it is up to proc.c
    from_image(fs_root);
    klog("fs: %u entries, %u KiB", count, bytes / 1024);
}
