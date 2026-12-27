// The second disk, which keeps /home. All files live in memory (fs.c); this
// file saves what differs from the system image and puts it back at boot.
//
// Nothing that is still needed is ever overwritten. A save writes new contents
// and a new list of files to free blocks, then one header block that points to
// them. Two headers take turns, so losing power at any moment leaves the disk
// as it was after some complete save.
#include "os.h"

#define BLOCK 4096
#define SECTORS (BLOCK / 512)
#define MAGIC 0x31736667 // "gfs1"
#define PORT 0x1f0
#define RESERVE 256 // blocks that only the list of files may use
enum { R_FILE = 1, R_DIR, R_GONE };
enum { DIRTY = 1, UNSAVED }; // node.dirty

struct extent { u32 at, count; }; // blocks
struct header { // blocks 0 and 1
    u32 magic, crc, generation, blocks, meta_size, meta_crc, count;
    struct extent meta[500];
};
struct record { // followed by the extents, then the name, padded to 4
    u8 kind, name_len;
    u16 extents;
    u32 parent, size, mtime; // parent: record number + 1, or 0 for /home
};

static bool present, usable;
static u32 nblocks, nused, generation;
static u8 *used; // one byte per block
static struct extent *stale; // free once the next header is written
static u32 nstale, stale_cap;
static struct extent *meta;
static int nmeta;
static u32 changed_at;
static bool changed, full;

// ---- the drive: ATA, primary slave, by polling --------------------------------------
static bool ata_wait(u8 want) {
    u32 t = ticks_ms;
    for (u32 i = 0;; i++) {
        u8 s = inb(PORT + 7);
        if (!(s & 0x80) && (s & 0x21)) return false;
        if (!(s & 0x80) && (s & want) == want) return true;
        if (ticks_ms - t > 5000 || i > 50000000) return false;
    }
}
static void ata_command(u8 cmd, u32 lba, int sectors) {
    outb(PORT + 6, 0xf0 | lba >> 24);
    for (int i = 0; i < 4; i++) inb(0x3f6); // time to switch drives
    outb(PORT + 2, sectors);
    outb(PORT + 3, lba);
    outb(PORT + 4, lba >> 8);
    outb(PORT + 5, lba >> 16);
    outb(PORT + 7, cmd);
}
static bool transfer(u32 block, void *data, u32 count, bool write) {
    u8 *p = data;
    while (count) {
        u32 n = MIN(count, 256u / SECTORS);
        if (!ata_wait(0)) return false;
        ata_command(write ? 0x30 : 0x20, block * SECTORS, n * SECTORS); // 256 is sent as 0
        for (u32 s = 0; s < n * SECTORS; s++, p += 512) {
            if (!ata_wait(8)) return false;
            void *q = p;
            u32 words = 256;
            if (write) __asm__ volatile("rep outsw" : "+S"(q), "+c"(words) : "d"(PORT) : "memory");
            else __asm__ volatile("rep insw" : "+D"(q), "+c"(words) : "d"(PORT) : "memory");
        }
        block += n;
        count -= n;
    }
    return ata_wait(0);
}
static bool flush_cache(void) {
    ata_command(0xe7, 0, 0);
    return ata_wait(0);
}
static bool identify(void) {
    u16 id[256];
    outb(0x3f6, 2); // no interrupts
    ata_command(0xec, 0, 0);
    u8 s = inb(PORT + 7);
    if (!s || s == 0xff || !ata_wait(8)) return false;
    for (int i = 0; i < 256; i++) id[i] = inw(PORT);
    nblocks = (id[60] | id[61] << 16) / SECTORS;
    return nblocks >= 64;
}

// ---- blocks ------------------------------------------------------------------------------
static u32 crc32(const void *data, u32 n) {
    static u32 table[256];
    if (!table[1])
        for (u32 i = 0; i < 256; i++) {
            u32 c = i;
            for (int k = 0; k < 8; k++) c = c & 1 ? c >> 1 ^ 0xedb88320 : c >> 1;
            table[i] = c;
        }
    u32 c = ~0u;
    for (const u8 *p = data; n--; p++) c = table[(c ^ *p) & 255] ^ c >> 8;
    return ~c;
}
static void mark(const struct extent *e, int n, u8 v) {
    for (; n--; e++) {
        memset(used + e->at, v, e->count);
        nused += v ? e->count : -e->count;
    }
}
static void retire(struct extent *e, int n) { // takes over e
    if (nstale + n > stale_cap) stale = krealloc(stale, (stale_cap = (nstale + n) * 2) * sizeof *stale);
    memcpy(stale + nstale, e, n * sizeof *e);
    nstale += n;
    kfree(e);
}
// Writes data to free blocks, in as few pieces as possible. NULL if it does not fit.
static struct extent *store(const void *data, u32 size, int *count, u32 reserve) {
    u32 need = (size + BLOCK - 1) / BLOCK, at = 2;
    *count = 0;
    if (need + reserve > nblocks - nused) return NULL;
    struct extent *e = kmalloc(sizeof *e);
    const u8 *p = data;
    for (u32 left = size; left;) {
        while (used[at]) at++;
        u32 run = 0;
        while (run < need && at + run < nblocks && !used[at + run]) run++;
        e = krealloc(e, (*count + 1) * sizeof *e);
        e[*count] = (struct extent){at, run};
        mark(&e[(*count)++], 1, 1);
        u32 whole = MIN(run, left / BLOCK);
        bool ok = transfer(at, (void *)p, whole, true);
        p += whole * BLOCK;
        left -= whole * BLOCK;
        if (whole < run) { // the last, partial block
            u8 *b = kmalloc(BLOCK);
            memcpy(b, p, left);
            ok = ok && transfer(at + whole, b, 1, true);
            kfree(b);
            left = 0;
        }
        need -= run;
        if (!ok) {
            mark(e, *count, 0);
            kfree(e);
            return NULL;
        }
    }
    return e;
}
static bool fetch(const struct extent *e, int n, u8 *to) { // whole blocks
    for (; n--; to += e++->count * BLOCK)
        if (!transfer(e->at, to, e->count, false)) return false;
    return true;
}

// ---- called by fs.c --------------------------------------------------------------------------
void disk_changed(void) {
    changed = true;
    changed_at = ticks_ms;
}
void disk_forget(struct node *n) { // its saved contents are out of date
    if (n->nexts) retire(n->ext, n->nexts);
    n->ext = NULL;
    n->nexts = 0;
}
bool disk_load(struct node *n) { // contents that were left on disk at boot
    u32 blocks = 0;
    for (int i = 0; i < n->nexts; i++) blocks += n->ext[i].count;
    u8 *d = kmalloc_try(blocks * BLOCK);
    if (!d || !fetch(n->ext, n->nexts, d)) {
        kfree(d);
        klog("disk: cannot read %s", n->name);
        return false;
    }
    n->data = d;
    n->cap = blocks * BLOCK;
    return true;
}
bool disk_room(u32 bytes) { return !usable || bytes / BLOCK + 1 + RESERVE < nblocks - nused; }

// ---- saving ---------------------------------------------------------------------------------
struct list { u8 *buf; u32 len, cap, count; };
static void *grow(struct list *l, u32 n) {
    if (l->len + n > l->cap) l->buf = krealloc(l->buf, l->cap = (l->len + n) * 2);
    void *p = l->buf + l->len;
    memset(p, 0, n);
    l->len += n;
    return p;
}
static void add_record(struct list *l, int kind, u32 parent, const char *name, struct node *n) {
    int name_len = strlen(name), extents = kind == R_FILE ? n->nexts : 0;
    struct record *r = grow(l, sizeof *r + extents * sizeof(struct extent) + ((name_len + 3) & ~3));
    *r = (struct record){.kind = kind, .name_len = name_len, .extents = extents, .parent = parent,
                         .size = n && kind == R_FILE ? n->saved_size : 0, .mtime = n ? n->mtime : 0};
    memcpy(r + 1, n ? n->ext : NULL, extents * sizeof(struct extent));
    memcpy((struct extent *)(r + 1) + extents, name, name_len);
    l->count++;
}
static bool worth_saving(struct node *n) {
    if (n->own || n->hidden) return n->dir || n->dirty != UNSAVED || n->nexts;
    for (int i = 0; i < n->nkids; i++)
        if (worth_saving(n->kids[i])) return true;
    return false;
}
static void list_dir(struct list *l, struct node *dir, u32 parent) {
    for (struct hidden *h = dir->hidden; h; h = h->next) add_record(l, R_GONE, parent, h->name, NULL);
    for (int i = 0; i < dir->nkids; i++) {
        struct node *n = dir->kids[i];
        if (!worth_saving(n)) continue;
        add_record(l, n->dir ? R_DIR : R_FILE, parent, n->name, n);
        if (n->dir) list_dir(l, n, l->count);
    }
}
static struct node *find_dirty(struct node *n, int state) {
    if (n->dirty == state) return n;
    for (int i = 0; i < n->nkids; i++) {
        struct node *d = find_dirty(n->kids[i], state);
        if (d) return d;
    }
    return NULL;
}
static bool save(void) {
    struct node *home = fs_find(NULL, "/home"), *n;
    if (!usable || !home) return false;
    bool fits = true;
    changed = false;
    while ((n = find_dirty(home, DIRTY))) { // contents first
        int count = 0;
        struct extent *e = NULL;
        // What does not fit keeps its last saved contents. Saving goes on, as
        // that is what gives back the space of removed files.
        if (n->size && !(e = store(n->data, n->size, &count, RESERVE))) {
            n->dirty = UNSAVED;
            fits = false;
            continue;
        }
        disk_forget(n);
        n->ext = e;
        n->nexts = count;
        n->saved_size = n->size;
        n->dirty = 0;
        if (n->size > 64 << 10) yield(); // n may be gone after this
    }
    struct list l = {0};
    grow(&l, 4);
    l.len = 0;
    list_dir(&l, home, 0);
    int count = 0;
    struct extent *e = store(l.buf, l.len, &count, 0);
    struct header *h = kmalloc(BLOCK);
    bool ok = e && count <= LEN(h->meta) && flush_cache();
    if (ok) {
        *h = (struct header){.magic = MAGIC, .generation = generation + 1, .blocks = nblocks, .meta_size = l.len,
                             .meta_crc = crc32(l.buf, l.len), .count = count};
        memcpy(h->meta, e, count * sizeof *e);
        h->crc = crc32(&h->generation, BLOCK - 8);
        ok = transfer(h->generation & 1, h, 1, true) && flush_cache();
    }
    if (ok) {
        generation++;
        if (meta) retire(meta, nmeta);
        meta = e;
        nmeta = count;
        mark(stale, nstale, 0);
        nstale = 0;
        host_send("saved", ""); // the page copies the disk to the browser's storage
    } else if (e) {
        mark(e, count, 0);
        kfree(e);
    }
    kfree(h);
    kfree(l.buf);
    while ((n = find_dirty(home, UNSAVED))) n->dirty = DIRTY; // next time, perhaps
    return ok && fits;
}
bool disk_sync(void) {
    static bool busy;
    while (busy) sleep_ms(5);
    if (!usable) return false;
    if (!changed) return true;
    busy = true;
    bool ok = save();
    busy = false;
    if (!ok) {
        disk_changed(); // try again later
        if (!full) toast("The disk is full. Recent changes are not saved.");
    }
    full = !ok;
    return ok;
}
static void sync_task(void *arg) {
    (void)arg;
    for (u32 since = 0;; sleep_ms(200)) {
        if (!changed) since = ticks_ms;
        // Once things settle, but at least every few seconds.
        else if (ticks_ms - changed_at > (full ? 5000 : 400) || ticks_ms - since > 3000) disk_sync(), since = ticks_ms;
    }
}
bool disk_usage(u32 *in_use, u32 *total) {
    *in_use = nused * BLOCK;
    *total = nblocks * BLOCK;
    return usable;
}
// Forgets everything that was ever saved. The next boot starts afresh.
void disk_erase(void) {
    if (!usable) return;
    u8 *zero = kmalloc(2 * BLOCK);
    usable = !transfer(0, zero, 2, true);
    flush_cache();
    kfree(zero);
    host_send("saved", "");
}

// ---- boot --------------------------------------------------------------------------------------
static int restore(const u8 *p, u32 size) {
    const u8 *end = p + size;
    int files = 0, n = 0, cap = 64;
    struct node **at = kmalloc(cap * sizeof *at); // the directory of each record
    at[n++] = fs_find(NULL, "/home");
    while (end - p >= (int)sizeof(struct record)) {
        const struct record *r = (const void *)p;
        const struct extent *e = (const void *)(r + 1);
        char name[48];
        u32 len = sizeof *r + r->extents * sizeof *e + ((r->name_len + 3) & ~3);
        if (len > (u32)(end - p) || r->parent >= (u32)n || r->name_len >= sizeof name) break;
        memcpy(name, e + r->extents, r->name_len);
        name[r->name_len] = 0;
        p += len;
        if (n == cap) at = krealloc(at, (cap *= 2) * sizeof *at);
        struct node *dir = at[r->parent], *f = dir ? fs_child(dir, name) : NULL;
        at[n++] = NULL;
        if (!dir) continue;
        if (r->kind == R_GONE) {
            if (f) fs_remove(f);
            continue;
        }
        if (f && f->dir != (r->kind == R_DIR)) fs_remove(f), f = NULL;
        if (!f) f = fs_create(dir, name, r->kind == R_DIR);
        f->mtime = r->mtime;
        if (r->kind == R_DIR) {
            at[n - 1] = f;
            continue;
        }
        f->own = true;
        f->dirty = 0;
        f->data = NULL; // read when somebody wants it
        f->cap = 0;
        f->size = f->saved_size = r->size;
        f->nexts = r->extents;
        f->ext = kmalloc(MAX(1, r->extents) * sizeof *e);
        memcpy(f->ext, e, r->extents * sizeof *e);
        mark(e, r->extents, 1);
        files++;
    }
    kfree(at);
    return files;
}
void disk_init(void) {
    if (!(present = identify())) {
        klog("disk: none for /home, changes last until reboot");
        return;
    }
    used = kmalloc(nblocks);
    mark(&(struct extent){0, 2}, 1, 1);
    struct header *h = kmalloc(2 * BLOCK);
    bool read = transfer(0, h, 2, false), blank = true;
    for (u32 i = 0; i < 2 * BLOCK / 4; i++) blank &= !((u32 *)h)[i];
    int files = 0;
    for (int tries = 0; read && tries < 2; tries++) { // the newest header that holds up
        struct header *best = NULL;
        for (int i = 0; i < 2; i++) {
            struct header *c = (void *)((u8 *)h + i * BLOCK);
            if (c->magic == MAGIC && c->crc == crc32(&c->generation, BLOCK - 8) && c->blocks <= nblocks &&
                c->count <= (u32)LEN(c->meta) && (!best || c->generation > best->generation)) best = c;
        }
        if (!best) break;
        u32 blocks = 0;
        for (u32 i = 0; i < best->count; i++) blocks += best->meta[i].count;
        u8 *list = kmalloc_try(blocks * BLOCK + 1);
        if (list && best->meta_size <= blocks * BLOCK && fetch(best->meta, best->count, list) &&
            crc32(list, best->meta_size) == best->meta_crc) {
            generation = best->generation;
            nmeta = best->count;
            meta = kmalloc(MAX(1, nmeta) * sizeof *meta);
            memcpy(meta, best->meta, nmeta * sizeof *meta);
            mark(meta, nmeta, 1);
            files = restore(list, best->meta_size);
            usable = true;
            kfree(list);
            break;
        }
        kfree(list);
        best->magic = 0;
    }
    kfree(h);
    if (!usable && !(read && blank)) { // perhaps someone else's disk: hands off
        klog("disk: not one of ours, left alone; changes last until reboot");
        return;
    }
    usable = true;
    changed = false;
    klog("disk: %u MiB for /home, %d saved files", nblocks / 256, files);
    task_spawn("disk", sync_task, NULL);
}
