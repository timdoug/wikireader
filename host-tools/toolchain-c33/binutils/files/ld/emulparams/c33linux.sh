# ELF for the C33 Linux ELF ABI of the extended core (kv260/MMU.md):
# executables, position-independent executables and shared libraries, each
# loaded as one block.  The generic ELF script with C33's one requirement:
# code reaches data as an unsigned offset from %r15, which holds __dp, so
# .got, where __dp is, opens the data segment.  A fixed executable starts
# at 0x10000, above the unmapped page 0.
SCRIPT_NAME=elf
OUTPUT_FORMAT="elf32-c33linux"
ARCH=c33
MACHINE=
TEXT_START_ADDR=0x10000
MAXPAGESIZE="CONSTANT (MAXPAGESIZE)"
COMMONPAGESIZE="CONSTANT (COMMONPAGESIZE)"
ENTRY=_start
TEMPLATE_NAME=elf
# Long-branch stubs for short calls out of range (bfd/elf32-c33.c).
EXTRA_EM_FILE=c33elf
GENERATE_SHLIB_SCRIPT=yes
GENERATE_PIE_SCRIPT=yes
ELF_INTERPRETER_NAME=\"/lib/ld-musl-c33mmu.so.1\"
NO_SMALL_DATA=" "
# .got is placed by INITIAL_DATA_SECTIONS, not where elf.sc puts a GOT.
# .got.plt, the words of the .plt entries, which glibc's ld.so writes when
# it binds a call lazily, follows the end of RELRO, past __dp; with -z now
# it is inside RELRO.
GOT=" "
SEPARATE_GOTPLT="SIZEOF (.got.plt) >= 12 ? 12 : 0"
GOTPLT=".got.plt      ${RELOCATING-0} : { *(.got.plt) }"
INITIAL_DATA_SECTIONS="
  .got          ${RELOCATING-0} :
  {
    ${RELOCATING+HIDDEN (__dp = .);}
    ${RELOCATING+HIDDEN (_GLOBAL_OFFSET_TABLE_ = .);}
    *(.got)
  }"
DATA_START_SYMBOLS="PROVIDE (__data_start = .);"
# Large data, more than 64 MB past __dp in all, is out of the reach of the
# direct form: GCC puts it in .ldata and .lbss (-mlarge-data-threshold),
# which follow the other data. The names are x86-64's.
LARGE_SECTIONS=yes
LARGE_BSS_AFTER_BSS=
