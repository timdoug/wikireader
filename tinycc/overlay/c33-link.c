/* Epson C33 ELF relocations. SPDX-License-Identifier: LGPL-2.0-or-later
 *
 * For Linux the output is FDPIC, with GNU ld's layout (gcc/ABI.md in the
 * C33 toolchain). The program's text and data segments are placed
 * independently, and %r15 holds the address of the data segment's __dp,
 * where .got starts. A function's address is that of its canonical
 * descriptor, {entry point, __dp}, in .got. The words that hold this
 * program's own addresses are listed in .rofixup, which crt1.o translates
 * through the load map at startup; the list ends with __dp itself.
 * Addresses in shared libraries are R_C33_32 and R_C33_FUNCDESC dynamic
 * relocations, and a call to one from GCC's code (crt1.o's call to
 * __libc_start_main) goes through a .plt entry that loads the callee's
 * descriptor from .got, filled by an R_C33_FUNCDESC_VALUE relocation.
 * There are no copy relocations.
 */
#ifdef TARGET_DEFS_ONLY
#define EM_TCC_TARGET 107
#define R_C33_NONE 0
#define R_C33_32 1
#define R_C33_16 2
#define R_C33_8 3
#define R_C33_RH 6
#define R_C33_RM 7
#define R_C33_RL 8
#define R_C33_H 9
#define R_C33_M 10
#define R_C33_L 11
#define R_C33_DH 12
#define R_C33_DL 13
#define R_C33_JP 25
#define R_C33_S_RH 26
#define R_C33_S_RM 27
#define R_C33_S_RL 28
#define R_C33_FUNCDESC 32
#define R_C33_FUNCDESC_VALUE 33
#define R_C33_RELATIVE 34
#define R_DATA_32 R_C33_32
#define R_DATA_PTR R_C33_32
#ifndef TARGETOS_NuttX
/* A function's address in initialised data is its descriptor's. */
#define R_DATA_FUNCDESC R_C33_FUNCDESC
#endif
#define R_JMP_SLOT R_C33_FUNCDESC_VALUE
#define R_GLOB_DAT R_C33_32
#define R_COPY 255 /* FDPIC has no copy relocations */
#define R_RELATIVE R_C33_RELATIVE
#define R_NUM 41
#define PCRELATIVE_DLLPLT 0
#define RELOCATE_DLLPLT 0
#ifdef TARGETOS_NuttX
#define ELF_START_ADDR 0x10000000
#else
#define ELF_START_ADDR 0
#endif
#define ELF_PAGE_SIZE 0x1000
#else
#include "tcc.h"

ST_FUNC int code_reloc(int t)
{
    switch (t) {
    case R_C33_RH: case R_C33_RM: case R_C33_RL: case R_C33_JP:
    case R_C33_S_RH: case R_C33_S_RM: case R_C33_S_RL:
    case R_C33_H: case R_C33_M: case R_C33_L:
    case R_C33_DH: case R_C33_DL:
        return 1;
    case R_C33_32: case R_C33_16: case R_C33_8: case R_C33_FUNCDESC:
        return 0;
    }
    return -1;
}
ST_FUNC int gotplt_entry_type(int t) { return NO_GOTPLT_ENTRY; }
ST_FUNC unsigned create_plt_entry(TCCState *s1, unsigned off, struct sym_attr *attr)
{
    tcc_error_noabort("C33: create_plt_entry is unused");
    return 0;
}

#ifdef TARGETOS_Linux
/* An ext prefix: the halfword before a branch or call says whether the
 * displacement has the extra bits. */
static int c33_is_ext(unsigned char *p) { return (read16le(p) & 0xe000) == 0xc000; }

#define C33_PLT_SIZE 16

static ElfW(Sym) *c33_elfsym(TCCState *s1, int sym_index)
{
    return (ElfW(Sym) *)symtab_section->data + sym_index;
}
/* A symbol this module defines, whose address is relocated at load. */
static int c33_local(ElfW(Sym) *sym)
{
    return sym->st_shndx != SHN_UNDEF && sym->st_shndx < SHN_LORESERVE;
}
/* A symbol a shared library defines, for a relocation that ld.so applies. */
static int c33_dynamic(TCCState *s1, int sym_index)
{
    return s1->output_type == TCC_OUTPUT_EXE && s1->dynsym
        && c33_elfsym(s1, sym_index)->st_shndx == SHN_UNDEF
        && get_sym_attr(s1, sym_index, 0)->dyn_index;
}
static int c33_pcrel(int t)
{
    return t == R_C33_RH || t == R_C33_RM || t == R_C33_RL || t == R_C33_JP
        || t == R_C33_S_RH || t == R_C33_S_RM || t == R_C33_S_RL;
}

static void c33_new_got(TCCState *s1)
{
    if (s1->got)
        return;
    s1->got = new_section(s1, ".got", SHT_PROGBITS, SHF_ALLOC | SHF_WRITE);
    s1->got->sh_entsize = 4;
    section_ptr_add(s1->got, 3 * PTR_SIZE);
}

/* A call from GCC's code to a function in a shared library goes through a
 * .plt entry, which loads the function's descriptor from a pair of .got
 * words; ld.so fills them (tcc -run: relocate_plt copies dlsym's). */
static void c33_plt(TCCState *s1, int sym_index, ElfW_Rel *rel)
{
    struct sym_attr *attr = get_sym_attr(s1, sym_index, 1);
    char name[256];
    unsigned got_offset, plt_offset;
    int plt_sym;

    if (!attr->plt_sym) {
        if (!s1->plt) {
            s1->plt = new_section(s1, ".plt", SHT_PROGBITS, SHF_ALLOC | SHF_EXECINSTR);
            s1->plt->sh_addralign = 4;
        }
        c33_new_got(s1);
        got_offset = section_add(s1->got, 2 * PTR_SIZE, PTR_SIZE);
        plt_offset = section_add(s1->plt, C33_PLT_SIZE, 4);
        if (s1->output_type == TCC_OUTPUT_EXE && s1->dynsym)
            put_elf_reloc(s1->dynsym, s1->got, got_offset, R_C33_FUNCDESC_VALUE,
                          get_sym_attr(s1, sym_index, 0)->dyn_index);
        snprintf(name, sizeof name, "%s@plt",
                 (char *)symtab_section->link->data + c33_elfsym(s1, sym_index)->st_name);
        plt_sym = put_elf_sym(s1->symtab, plt_offset, C33_PLT_SIZE,
            ELFW(ST_INFO)(STB_GLOBAL, STT_FUNC), 0, s1->plt->sh_num, name);
        attr = get_sym_attr(s1, sym_index, 1);
        attr->got_offset = got_offset;
        attr->plt_offset = plt_offset;
        attr->plt_sym = plt_sym;
    }
    rel->r_info = ELFW(R_INFO)(attr->plt_sym, ELFW(R_TYPE)(rel->r_info));
}

/* Replaces the generic GOT and PLT builder (build_got_entries): allocate
 * the canonical descriptors and .plt entries, move the sections that hold
 * addresses into the data segment, and for an executable size .rofixup. */
ST_FUNC void c33_build_got_entries(TCCState *s1)
{
    int exe = s1->output_type == TCC_OUTPUT_EXE, i, type, sym_index;
    unsigned fixups = 0, descriptors = 0;
    Section *s, *sr;
    ElfW_Rel *rel;
    ElfW(Sym) *sym;
    struct sym_attr *attr;

    for (i = 1; i < s1->nb_sections; i++) {
        sr = s1->sections[i];
        if (sr->sh_type != SHT_RELX || sr->link != symtab_section)
            continue;
        s = s1->sections[sr->sh_info];
        for_each_elem(sr, 0, rel, ElfW_Rel) {
            type = ELFW(R_TYPE)(rel->r_info);
            sym_index = ELFW(R_SYM)(rel->r_info);
            sym = c33_elfsym(s1, sym_index);
            if (code_reloc(type) < 0) {
                tcc_error_noabort("C33: unsupported ELF relocation %d", type);
                continue;
            }
            if (type == R_C33_32 || type == R_C33_FUNCDESC) {
                if (!(s->sh_flags & SHF_ALLOC))
                    continue;
                if (s->sh_flags & SHF_EXECINSTR) {
                    tcc_error_noabort("C33: an absolute address in %s, which is shared", s->name);
                    continue;
                }
                /* the loader writes it, so it is data */
                s->sh_flags |= SHF_WRITE;
                if (type == R_C33_FUNCDESC && c33_local(sym)) {
                    attr = get_sym_attr(s1, sym_index, 1);
                    if (!attr->got_offset) {
                        c33_new_got(s1);
                        attr = get_sym_attr(s1, sym_index, 1);
                        attr->got_offset = section_add(s1->got, 2 * PTR_SIZE, PTR_SIZE);
                        ++descriptors;
                    }
                }
                if (exe && c33_local(c33_elfsym(s1, sym_index)))
                    ++fixups;
            } else if (c33_pcrel(type) && sym->st_shndx == SHN_UNDEF
                       && (s1->output_type == TCC_OUTPUT_MEMORY || c33_dynamic(s1, sym_index))) {
                c33_plt(s1, sym_index, rel);
            }
        }
    }
    if (!exe)
        return;
    c33_new_got(s1);
    fixups += 2 * descriptors + 1;
    section_ptr_add(s1->c33_rofixup, 4 * fixups);
    s1->c33_nfixup = 0;
    c33_elfsym(s1, find_elf_sym(symtab_section, "__ROFIXUP_END__"))->st_value = 4 * fixups;
}

/* crt1.o's bounds of .rofixup, which c33_build_got_entries sizes */
ST_FUNC void c33_add_linker_symbols(TCCState *s1)
{
    Section *s;
    if (s1->output_type != TCC_OUTPUT_EXE)
        return;
    s = s1->c33_rofixup = new_section(s1, ".rofixup", SHT_PROGBITS, SHF_ALLOC);
    s->sh_addralign = 4;
    set_global_sym(s1, "__ROFIXUP_LIST__", s, 0);
    set_global_sym(s1, "__ROFIXUP_END__", s, 0);
}

/* Count the relocations an executable leaves to ld.so in SR. */
ST_FUNC int c33_dynamic_relocs(TCCState *s1, Section *sr)
{
    ElfW_Rel *rel;
    int count = 0, type;
    for_each_elem(sr, 0, rel, ElfW_Rel) {
        type = ELFW(R_TYPE)(rel->r_info);
        if ((type == R_C33_32 || type == R_C33_FUNCDESC)
            && c33_dynamic(s1, ELFW(R_SYM)(rel->r_info)))
            count++;
    }
    return count;
}

static void c33_fixup(TCCState *s1, addr_t addr)
{
    Section *f = s1->c33_rofixup;
    if (4 * s1->c33_nfixup >= f->data_offset) {
        tcc_error_noabort("C33: .rofixup overflows");
        return;
    }
    write32le(f->data + 4 * s1->c33_nfixup++, addr);
}

/* __dp: .got for an executable, where GNU ld puts it; the start of the
 * writable sections in memory (tcc -run). */
static addr_t c33_data_pointer(TCCState *s1)
{
    addr_t dp = (addr_t)-1;
    int i;
    if (s1->output_type != TCC_OUTPUT_MEMORY && s1->got)
        return s1->got->sh_addr;
    for (i = 1; i < s1->nb_sections; i++) {
        Section *s = s1->sections[i];
        if ((s->sh_flags & (SHF_ALLOC | SHF_WRITE)) == (SHF_ALLOC | SHF_WRITE)
            && s->sh_addr < dp)
            dp = s->sh_addr;
    }
    return dp;
}

/* Called once the descriptors' and the program's own words are relocated:
 * list the descriptors, then __dp, which crt1.o hands back as %r15. */
ST_FUNC void c33_fdpic_finish(TCCState *s1)
{
    int i;
    if (!s1->c33_rofixup)
        return;
    for (i = 1; i < s1->nb_sym_attrs; i++) {
        struct sym_attr *attr = &s1->sym_attrs[i];
        if (attr->got_offset && !attr->plt_sym) {
            c33_fixup(s1, s1->got->sh_addr + attr->got_offset);
            c33_fixup(s1, s1->got->sh_addr + attr->got_offset + 4);
        }
    }
    c33_fixup(s1, s1->c33_dp);
    if (4 * s1->c33_nfixup != s1->c33_rofixup->data_offset)
        tcc_error_noabort("C33: .rofixup has %u words of %u",
            s1->c33_nfixup, (unsigned)(s1->c33_rofixup->data_offset / 4));
}

/* Fill the .plt entries, which need only addresses:
 *     xld.w %r14,[%r15+doff(slot)]; xld.w %r15,[%r15+doff(slot)+4]; jp %r14
 * For tcc -run, copy dlsym's descriptors into their .got words. */
ST_FUNC void relocate_plt(TCCState *s1)
{
    int i;
    s1->c33_dp = c33_data_pointer(s1);
    if (!s1->plt)
        return;
    for (i = 1; i < s1->nb_sym_attrs; i++) {
        struct sym_attr *attr = &s1->sym_attrs[i];
        unsigned char *p;
        addr_t off;
        if (!attr->plt_sym)
            continue;
        p = s1->plt->data + attr->plt_offset;
        off = s1->got->sh_addr + attr->got_offset - s1->c33_dp;
        write16le(p, 0xc000 | ((off >> 13) & 8191));
        write16le(p + 2, 0xc000 | (off & 8191));
        write16le(p + 4, 0x30fe);               /* ld.w %r14,[%r15] */
        off += 4;
        write16le(p + 6, 0xc000 | ((off >> 13) & 8191));
        write16le(p + 8, 0xc000 | (off & 8191));
        write16le(p + 10, 0x30ff);              /* ld.w %r15,[%r15] */
        write16le(p + 12, 0x068e);              /* jp %r14 */
        write16le(p + 14, 0);                   /* nop */
        if (s1->output_type == TCC_OUTPUT_MEMORY) {
            uint32_t *fd = (uint32_t *)(uintptr_t)c33_elfsym(s1, i)->st_value;
            if (fd) {
                write32le(s1->got->data + attr->got_offset, fd[0]);
                write32le(s1->got->data + attr->got_offset + 4, fd[1]);
            }
        }
    }
}
#else
ST_FUNC void relocate_plt(TCCState *s) { }
#endif

ST_FUNC void relocate(TCCState *s1, ElfW_Rel *rel, int t, unsigned char *p,
                      addr_t addr, addr_t val)
{
#ifdef TARGETOS_Linux
    int32_t d;
    int sym_index = ELFW(R_SYM)(rel->r_info);
    int exe = s1->output_type == TCC_OUTPUT_EXE;
    int alloc = s1->c33_relsec && (s1->c33_relsec->sh_flags & SHF_ALLOC);

    if ((t == R_C33_32 || t == R_C33_FUNCDESC) && alloc && c33_dynamic(s1, sym_index)) {
        qrel->r_offset = rel->r_offset;
        qrel->r_info = ELFW(R_INFO)(get_sym_attr(s1, sym_index, 0)->dyn_index, t);
        qrel->r_addend = t == R_C33_32 ? rel->r_addend + read32le(p) : 0;
        qrel++;
        write32le(p, 0);
        return;
    }
#endif
    switch (t) {
    case R_C33_NONE: break;
    case R_C33_32:
        add32le(p, val);
#ifdef TARGETOS_Linux
        if (exe && alloc && c33_local(c33_elfsym(s1, sym_index)))
            c33_fixup(s1, addr);
#endif
        break;
    case R_C33_16: write16le(p, read16le(p) + val); break;
    case R_C33_8: *p += val; break;
    case R_C33_H: write16le(p, (read16le(p) & 0xe000) | ((val >> 19) & 8191)); break;
    case R_C33_M: write16le(p, (read16le(p) & 0xe000) | ((val >> 6) & 8191)); break;
    case R_C33_L: write16le(p, (read16le(p) & 0xfc0f) | ((val & 63) << 4)); break;
#ifdef TARGETOS_Linux
    case R_C33_FUNCDESC:
        if (c33_local(c33_elfsym(s1, sym_index))) {
            unsigned off = get_sym_attr(s1, sym_index, 0)->got_offset;
            write32le(s1->got->data + off, val);
            write32le(s1->got->data + off + 4, s1->c33_dp);
            write32le(p, s1->got->sh_addr + off);
            if (exe && alloc)
                c33_fixup(s1, addr);
        } else {
            /* tcc -run: dlsym returns the descriptor */
            write32le(p, val);
        }
        break;
    case R_C33_DH:
    case R_C33_DL:
        /* the offset from __dp: 26 bits in two ext prefixes */
        d = val - s1->c33_dp;
        if ((addr_t)d >= (addr_t)1 << 26) {
            tcc_error_noabort("C33: %%r15-relative reference outside the data segment");
            break;
        }
        write16le(p, (read16le(p) & 0xe000) | ((t == R_C33_DH ? d >> 13 : d) & 8191));
        break;
    /* PC-relative: the displacement is from the call or branch, which is
     * the halfword the ext prefixes precede: 32 bits with two prefixes, 22
     * with one and 9 with none. */
    case R_C33_RH:
    case R_C33_S_RH:
        d = val - (addr + 4);
        write16le(p, (read16le(p) & 0xe000) | ((d >> 19) & 0x1ff8));
        break;
    case R_C33_RM:
    case R_C33_S_RM:
        d = val - (addr + 2);
        if (!(rel->r_offset >= 2 && c33_is_ext(p - 2)) && (d < -(1 << 21) || d >= 1 << 21))
            tcc_error_noabort("C33: call target out of range");
        write16le(p, (read16le(p) & 0xe000) | ((d >> 9) & 8191));
        break;
    case R_C33_RL:
    case R_C33_S_RL:
    case R_C33_JP:
        d = val - addr;
        if ((d & 1) || (!(rel->r_offset >= 2 && c33_is_ext(p - 2)) && (d < -256 || d > 254)))
            tcc_error_noabort("C33: branch target out of range");
        write16le(p, (read16le(p) & 0xff00) | ((d >> 1) & 255));
        break;
#endif
    default: tcc_error_noabort("C33: unsupported ELF relocation %d", t);
    }
}
#endif
