// The parts of an ELF file.
struct elf { unsigned char ident[16]; unsigned short type, machine; unsigned version, entry, phoff, shoff, flags; unsigned short ehsize, phentsize, phnum, shentsize, shnum, shstrndx; };
struct shdr { unsigned name, type, flags, addr, offset, size, link, info, align, entsize; };
struct phdr { unsigned type, offset, vaddr, paddr, filesz, memsz, flags, align; };
struct esym { unsigned name, value, size; unsigned char info, other; unsigned short section; };
struct rel { unsigned offset, info; };
enum { SHT_PROGBITS = 1, SHT_SYMTAB, SHT_STRTAB, SHT_NOBITS = 8, SHT_REL };
enum { SHF_WRITE = 1, SHF_ALLOC = 2, SHF_EXEC = 4 };
enum { R_32 = 1, R_PC32, R_PLT32 = 4 };
