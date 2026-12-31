# SPDX-License-Identifier: GPL-2.0
KBUILD_DEFCONFIG := wikireader_defconfig

KBUILD_CFLAGS += -pipe -D__linux__ -D__ELF__
KBUILD_CFLAGS += -fno-builtin -fno-optimize-sibling-calls
# A short call reaches 2 MB, and with ext4 the kernel's code is larger.
KBUILD_CFLAGS += -mlong-calls
# The kernel for the extended core (CONFIG_MMU) is compiled for that core, and the
# other kernels are for the PE core. Data addresses are absolute.
ifdef CONFIG_CC_IS_GCC
c33-core-$(CONFIG_MMU) := -mc33mmu
KBUILD_CFLAGS += $(or $(c33-core-y),-mc33pe) -medda32
KBUILD_AFLAGS += $(or $(c33-core-y),-mc33pe) -medda32
else ifdef CONFIG_MMU
# Select the extended core for inline and standalone assembly. The vector
# registers belong to userspace, including during kernel copies.
KBUILD_CPPFLAGS += --target=c33mmu-unknown-elf
KBUILD_CFLAGS += -Xclang -no-implicit-float -fno-vectorize -fno-slp-vectorize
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
