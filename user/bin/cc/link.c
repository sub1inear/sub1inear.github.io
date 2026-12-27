// Object files and libraries to a program. Only what is reachable goes in.
#include "cc.h"
#include "elf.h"

#define BASE 0x40000000
struct object;
struct piece { struct object *obj; struct shdr *head; int live; unsigned addr; struct shdr *rel; struct piece *next; }; // a section
struct object { char *data; const char *name; struct shdr *heads; struct piece *pieces; struct esym *syms; char *strings; int nsyms; };
struct global { Name *name; struct object *obj; struct esym *sym; const char *wanted_by; struct global *next; };
struct archived { char *data; int size; const char *name; int taken; struct archived *next; };
static struct global *table[1024];
static struct archived *archive, **last_archived = &archive;
static struct piece *live, **last_live = &live;

static struct global *global(const char *s) {
    Name *n = intern(s, strlen(s));
    struct global **p = &table[(unsigned long)n / 16 % LEN(table)];
    for (; *p; p = &(*p)->next) if ((*p)->name == n) return *p;
    *p = alloc(sizeof **p);
    (*p)->name = n;
    return *p;
}
static struct esym *symbols(struct elf *e, int *n, char **strings) {
    struct shdr *h = (struct shdr *)(void *)((char *)e + e->shoff);
    for (int i = 0; i < e->shnum; i++)
        if (h[i].type == SHT_SYMTAB) {
            *n = h[i].size / sizeof(struct esym);
            *strings = (char *)e + h[h[i].link].offset;
            return (struct esym *)(void *)((char *)e + h[i].offset);
        }
    *n = 0;
    return NULL;
}
static int is_object(char *data, int size) {
    struct elf *e = (struct elf *)(void *)data;
    return size > (int)sizeof *e && !memcmp(data, "\177ELF\1\1", 6) && e->type == 1 && e->machine == 3 && e->shoff < (unsigned)size && e->shnum * sizeof(struct shdr) <= size - e->shoff;
}
void link_object(char *data, int size, const char *name) {
    struct elf *e = (struct elf *)(void *)data;
    if (!is_object(data, size)) fail("%s is not an object file", name);
    struct object *o = alloc(sizeof *o);
    o->data = data;
    o->name = name;
    o->heads = (struct shdr *)(void *)(data + e->shoff);
    o->pieces = alloc(e->shnum * sizeof *o->pieces);
    for (int i = 0; i < e->shnum; i++) {
        o->pieces[i].obj = o;
        o->pieces[i].head = &o->heads[i];
        if (o->heads[i].type == SHT_REL && o->heads[i].info < e->shnum) o->pieces[o->heads[i].info].rel = &o->heads[i];
    }
    o->syms = symbols(e, &o->nsyms, &o->strings);
    for (int i = 1; i < o->nsyms; i++) {
        struct esym *s = &o->syms[i];
        if (s->info >> 4 == 0) continue;
        struct global *g = global(o->strings + s->name);
        if (!s->section) { if (!g->wanted_by) g->wanted_by = name; }
        else if (!g->obj || g->sym->info >> 4 == 2) g->obj = o, g->sym = s;
        else if (s->info >> 4 != 2) error_at(NULL, "\"%s\" is defined in %s and in %s", g->name->s, g->obj->name, name);
    }
}
void link_archive(const char *path) {
    int size, at = 8;
    char *data = read_file(path, &size);
    if (!data) fail("cannot read %s", path);
    if (size < 8 || memcmp(data, "!<arch>\n", 8)) fail("%s is not a library", path);
    while (at + 60 <= size) {
        int n = atoi(data + at + 48);
        if (n < 0 || n > size - at - 60) fail("%s is damaged", path);
        struct archived *a = alloc(sizeof *a);
        a->name = format("%s(%.*s)", path, (int)strcspn(data + at, "/ "), data + at);
        a->data = alloc(n + 4); // its parts must be aligned
        memcpy(a->data, data + at + 60, n);
        a->size = n;
        *last_archived = a;
        last_archived = &a->next;
        at += 60 + n + (n & 1);
    }
}
static int needed(struct archived *a) { // does it define something that is missing?
    int n;
    char *strings;
    if (a->taken || !is_object(a->data, a->size)) return 0;
    struct esym *s = symbols((struct elf *)(void *)a->data, &n, &strings);
    for (int i = 1; i < n; i++) {
        if (s[i].info >> 4 != 1 || !s[i].section) continue;
        struct global *g = global(strings + s[i].name);
        if (g->wanted_by && !g->obj) return 1;
    }
    return 0;
}
static void reach(struct piece *p) {
    if (p->live || !(p->head->flags & SHF_ALLOC)) return;
    p->live = 1;
    *last_live = p;
    last_live = &p->next;
}
static struct piece *target(struct object *o, int index, unsigned *value) { // of a symbol; NULL for a fixed value
    struct esym *s = &o->syms[index];
    if (s->info >> 4) {
        struct global *g = global(o->strings + s->name);
        if (!g->obj) {
            if (s->info >> 4 != 2 && g->name) { error_at(NULL, "\"%s\" is used in %s but not defined anywhere", g->name->s, o->name); g->obj = o; g->sym = s; }
            *value = 0;
            return NULL;
        }
        o = g->obj;
        s = g->sym;
    }
    *value = s->value;
    return s->section && s->section < 0xff00 ? &o->pieces[s->section] : NULL;
}
void link_program(const char *path) {
    struct global *start = global("_start");
    struct buf out;
    struct elf e;
    struct phdr ph[2];
    unsigned at = BASE + sizeof e + sizeof ph, value, file_end[2];
    start->wanted_by = "every program";
    for (int again = 1; again;) {
        again = 0;
        for (struct archived *a = archive; a; a = a->next) if (needed(a)) a->taken = again = 1, link_object(a->data, a->size, a->name);
    }
    if (!start->obj) fail("the library has no _start");
    if (global("main")->wanted_by && !global("main")->obj) fail("there is no function \"main\"");
    reach(&start->obj->pieces[start->sym->section]);
    for (struct piece *p = live; p; p = p->next)
        if (p->rel) {
            struct rel *r = (struct rel *)(void *)(p->obj->data + p->rel->offset);
            for (int n = p->rel->size / sizeof *r; n--; r++) { struct piece *t = target(p->obj, r->info >> 8, &value); if (t) reach(t); }
        }
    if (nerrors) return;
    // Code and constants, then variables, then variables that start as zero.
    memset(ph, 0, sizeof ph);
    for (int pass = 0; pass < 4; pass++) {
        if (pass == 2) { file_end[0] = at; at = (at + 4095) / 4096 * 4096 + at % 4096; ph[1].vaddr = at; }
        if (pass == 3) file_end[1] = at;
        for (struct piece *p = live; p; p = p->next) {
            struct shdr *h = p->head;
            int kind = h->type == SHT_NOBITS ? 3 : h->flags & SHF_WRITE ? 2 : h->flags & SHF_EXEC ? 0 : 1;
            unsigned align = h->align ? h->align : 1;
            if (kind != pass) continue;
            at = (at + align - 1) / align * align;
            p->addr = at;
            at += h->size;
        }
    }
    memset(&out, 0, sizeof out);
    ph[0].type = ph[1].type = 1;
    ph[0].align = ph[1].align = 4096;
    ph[0].vaddr = ph[0].paddr = BASE;
    ph[0].filesz = ph[0].memsz = file_end[0] - BASE;
    ph[0].flags = 5;
    ph[1].offset = file_end[0] - BASE;
    ph[1].paddr = ph[1].vaddr;
    ph[1].filesz = file_end[1] - ph[1].vaddr;
    ph[1].memsz = at - ph[1].vaddr;
    ph[1].flags = 6;
    memset(&e, 0, sizeof e);
    memcpy(e.ident, "\177ELF\1\1\1", 7);
    e.type = 2;
    e.machine = 3;
    e.version = 1;
    e.entry = start->obj->pieces[start->sym->section].addr + start->sym->value;
    e.phoff = e.ehsize = sizeof e;
    e.phentsize = sizeof *ph;
    e.phnum = 2;
    e.shentsize = sizeof(struct shdr);
    int size = ph[1].offset + ph[1].filesz;
    out.p = alloc(size + 1);
    memcpy(out.p, &e, sizeof e);
    memcpy(out.p + sizeof e, ph, sizeof ph);
    for (struct piece *p = live; p; p = p->next) {
        if (p->head->type == SHT_NOBITS) continue;
        unsigned char *to = out.p + (p->addr >= ph[1].vaddr && p->head->flags & SHF_WRITE ? p->addr - ph[1].vaddr + ph[1].offset : p->addr - BASE);
        memcpy(to, p->obj->data + p->head->offset, p->head->size);
        if (!p->rel) continue;
        struct rel *r = (struct rel *)(void *)(p->obj->data + p->rel->offset);
        for (int n = p->rel->size / sizeof *r; n--; r++) {
            struct piece *t = target(p->obj, r->info >> 8, &value);
            unsigned v, type = r->info & 255;
            memcpy(&v, to + r->offset, 4);
            v += value + (t ? t->addr : 0);
            if (type == R_PC32 || type == R_PLT32) v -= p->addr + r->offset;
            else if (type != R_32) fail("%s: cannot handle relocation %u", p->obj->name, type);
            memcpy(to + r->offset, &v, 4);
        }
    }
    FILE *f = fopen(path, "wb");
    if (!f || fwrite(out.p, 1, size, f) != (size_t)size || fclose(f)) fail("cannot write %s", path);
}
