################################################################################
#
# wr-devfiles
#
################################################################################

# The files a compiler running on the device needs from the toolchain,
# shared by tinycc and pcc.
WR_DEVFILES_VERSION = 1
WR_DEVFILES_SITE = $(WR_DEVFILES_PKGDIR)
WR_DEVFILES_SITE_METHOD = local
WR_DEVFILES_LICENSE = MIT, GPL-3.0+ with GCC-exception-3.1, Apache-2.0 with LLVM-exception

# The toolchain's own sysroot: the C library and the kernel's UAPI
# headers, without the headers of every other package in staging. Found
# through libc.a, which GCC and clang both name.
WR_DEVFILES_CC = $(TOOLCHAIN_EXTERNAL_CC)
WR_DEVFILES_SYSROOT = $(patsubst %/usr/lib/libc.a,%,$(shell $(WR_DEVFILES_CC) -print-file-name=libc.a))
# The compiler's runtime, under its own names: GCC's libgcc.a, crtbegin.o
# and crtend.o, with the libgcc_s link names, or compiler-rt's builtins and
# clang_rt.crtbegin.o and clang_rt.crtend.o (tinycc and pcc link those with
# C33_COMPILER_RT).
WR_DEVFILES_RTLIB = $(shell $(WR_DEVFILES_CC) -print-libgcc-file-name)
WR_DEVFILES_RTDIR = $(dir $(WR_DEVFILES_RTLIB))
ifeq ($(BR2_TOOLCHAIN_EXTERNAL_CLANG),y)
define WR_DEVFILES_INSTALL_RUNTIME
	$(INSTALL) -m 0644 $(WR_DEVFILES_RTDIR)clang_rt.crtbegin.o \
		$(WR_DEVFILES_RTDIR)clang_rt.crtend.o $(@D)/root/usr/lib
	$(TARGET_OBJCOPY) --strip-debug $(WR_DEVFILES_RTLIB) \
		$(@D)/root/usr/lib/$(notdir $(WR_DEVFILES_RTLIB))
endef
else
define WR_DEVFILES_INSTALL_RUNTIME
	$(INSTALL) -m 0644 $(WR_DEVFILES_RTDIR)crtbegin.o \
		$(WR_DEVFILES_RTDIR)crtend.o $(@D)/root/usr/lib
	$(TARGET_OBJCOPY) --strip-debug $(WR_DEVFILES_RTLIB) $(@D)/root/usr/lib/libgcc.a
	$(INSTALL) -m 0644 $(shell $(WR_DEVFILES_CC) -print-file-name=libgcc_s_asneeded.so) \
		$(@D)/root/usr/lib
	ln -sf /lib/libgcc_s.so.1 $(@D)/root/usr/lib/libgcc_s.so
endef
endif

define WR_DEVFILES_BUILD_CMDS
	rm -rf $(@D)/root
	mkdir -p $(@D)/root/usr/lib
	$(INSTALL) -m 0644 $(addprefix $(WR_DEVFILES_SYSROOT)/usr/lib/,crt1.o crti.o crtn.o) \
		$(@D)/root/usr/lib
	$(WR_DEVFILES_INSTALL_RUNTIME)
	$(WR_DEVFILES_PKGDIR)/install-headers.sh "$(WR_DEVFILES_CC)" \
		$(WR_DEVFILES_SYSROOT)/usr/include $(@D)/root/usr/include
endef

# target-finalize removes /usr/include and every .a from the target, which
# a compiler on it needs: put them into the root image after it.
define WR_DEVFILES_INSTALL
	cp -R $(WR_DEVFILES_DIR)/root/. $(TARGET_DIR)/
endef
WR_DEVFILES_ROOTFS_PRE_CMD_HOOKS += WR_DEVFILES_INSTALL

$(eval $(generic-package))
