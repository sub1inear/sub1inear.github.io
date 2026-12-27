// What a source file turns into: sections of bytes, and an object file made of them.
#include "cc.h"
#include "elf.h"

struct buf sections[5];
struct reloc *relocs;
static struct reloc **last_reloc = &relocs;
void add_reloc(int section, int pos, Sym *sym, int pc) {
    struct reloc *r = *last_reloc = alloc(sizeof *r);
    last_reloc = &r->next;
    r->section = section;
    r->pos = pos;
    r->sym = sym;
    r->pc = pc;
}
int place(int section, int size, int align) {
    struct buf *b = &sections[section];
    int pos = (b->n + align - 1) / align * align;
    if (section == SEC_BSS) b->n = pos + size;
    else while (b->n < pos + size) { char zeros[256]; memset(zeros, section == SEC_TEXT ? 0x90 : 0, sizeof zeros); put(b, zeros, MIN(pos + size - b->n, (int)sizeof zeros)); }
    return pos;
}
void obj_write(struct buf *out, const char *name) {
    static const char names[] = "\0.text\0.rodata\0.data\0.bss\0.rel.text\0.rel.rodata\0.rel.data\0.symtab\0.strtab";
    struct shdr s[10];
    struct elf e;
    struct esym sym;
    struct buf symbols, strings, rels[4];
    int count = 1, at = 0;
    memset(s, 0, sizeof s);
    memset(&e, 0, sizeof e);
    memset(&sym, 0, sizeof sym);
    memset(&symbols, 0, sizeof symbols);
    memset(&strings, 0, sizeof strings);
    memset(rels, 0, sizeof rels);
    put(&symbols, &sym, sizeof sym);
    put(&strings, "", 1);
    for (int global = 0; global < 2; global++) { // the format wants local symbols first
        for (Sym *g = globals; g; g = g->next) {
            if (g->is_static == global || !(g->defined || g->used)) continue;
            if (g->is_static && !g->defined) { if (g->used && g->type->kind == FUNC) error_at(g->tok, "\"%s\" is static, but not defined", g->name->s); continue; }
            sym.name = g->name ? strings.n : 0;
            if (g->name) put(&strings, g->name->s, g->name->len + 1);
            sym.section = g->section;
            sym.value = g->pos;
            sym.size = g->section == SEC_TEXT ? 0 : size_of(g->type);
            sym.info = global << 4 | (g->section == SEC_TEXT ? 2 : g->section ? 1 : 0);
            g->index = count++;
            put(&symbols, &sym, sizeof sym);
        }
        if (!global) s[8].info = count;
    }
    for (struct reloc *r = relocs; r; r = r->next) {
        struct rel x;
        x.offset = r->pos;
        x.info = r->sym->index << 8 | (r->pc ? R_PC32 : R_32);
        put(&rels[r->section], &x, sizeof x);
    }
    memcpy(e.ident, "\177ELF\1\1\1", 7);
    e.type = 1;
    e.machine = 3;
    e.version = 1;
    e.ehsize = sizeof e;
    e.shentsize = sizeof *s;
    e.shnum = 10;
    e.shstrndx = 9;
    e.shoff = sizeof e;
    put(out, &e, sizeof e);
    put(out, s, sizeof s); // filled in below
    for (int i = 1; i < 10; i++) {
        const char *p = names + 1;
        for (int k = 1; k < i; k++) p += strlen(p) + 1;
        struct buf *b = i <= SEC_BSS ? &sections[i] : i < 8 ? &rels[i - 4] : i == 8 ? &symbols : &strings;
        s[i].name = strings.n;
        put(&strings, p, strlen(p) + 1);
        s[i].type = i == SEC_BSS ? SHT_NOBITS : i < SEC_BSS ? SHT_PROGBITS : i < 8 ? SHT_REL : i == 8 ? SHT_SYMTAB : SHT_STRTAB;
        s[i].flags = i > SEC_BSS ? 0 : SHF_ALLOC | (i == SEC_TEXT ? SHF_EXEC : i == SEC_RODATA ? 0 : SHF_WRITE);
        s[i].align = i <= SEC_BSS ? 16 : 4;
        if (i > 4 && i < 8) s[i].link = 8, s[i].info = i - 4, s[i].entsize = sizeof(struct rel);
        if (i == 8) s[i].link = 9, s[i].entsize = sizeof(struct esym);
        while (out->n & 3) put(out, "", 1);
        s[i].offset = out->n;
        s[i].size = b->n;
        if (i != SEC_BSS) put(out, b->p, b->n);
    }
    at = sizeof e;
    memcpy(out->p + at, s, sizeof s);
    (void)name;
}
void obj_reset(void) {
    memset(sections, 0, sizeof sections);
    relocs = NULL;
    last_reloc = &relocs;
}
