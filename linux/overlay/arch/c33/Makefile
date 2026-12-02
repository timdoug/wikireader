# SPDX-License-Identifier: GPL-2.0
KBUILD_DEFCONFIG := wikireader_defconfig

KBUILD_CFLAGS += -pipe -D__linux__ -D__ELF__
KBUILD_CFLAGS += -fno-builtin -fno-optimize-sibling-calls
# A short call reaches 2 MB, and with ext4 the kernel's code is larger.
KBUILD_CFLAGS += -mlong-calls
# GCC's choice of the PE core and of absolute data addressing.  clang's
# c33-unknown-elf target (scripts/Makefile.clang) generates only that.
ifdef CONFIG_CC_IS_GCC
KBUILD_CFLAGS += -mc33pe -medda32
KBUILD_AFLAGS += -mc33pe -medda32
endif
# lld otherwise loads the ELF headers in a segment from the lowest section
# address, A0 RAM's, up to SDRAM: a 256 MB file.  -N leaves them unloaded,
# as GNU ld does here.
ifdef CONFIG_LD_IS_LLD
LDFLAGS_vmlinux += -N
endif

# The compiler's runtime for the kernel's target: under clang the target is
# in KBUILD_CPPFLAGS (scripts/Makefile.clang).
libs-y += arch/c33/lib/ \
	$(shell $(CC) $(KBUILD_CPPFLAGS) $(KBUILD_CFLAGS) -print-libgcc-file-name)

all: vmlinux

define archhelp
  echo  '* vmlinux        - ELF image loadable by Grifo'
endef
