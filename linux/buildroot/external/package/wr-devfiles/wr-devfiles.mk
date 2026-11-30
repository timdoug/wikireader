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
WR_DEVFILES_LICENSE = MIT, GPL-3.0+ with GCC-exception-3.1

# The toolchain's own sysroot: the C library and the kernel's UAPI
# headers, without the headers of every other package in staging.
WR_DEVFILES_SYSROOT = $(shell $(TOOLCHAIN_EXTERNAL_CROSS)gcc -print-sysroot)
WR_DEVFILES_GCCLIB = $(dir $(shell $(TOOLCHAIN_EXTERNAL_CROSS)gcc -print-libgcc-file-name))

define WR_DEVFILES_BUILD_CMDS
	rm -rf $(@D)/root
	mkdir -p $(@D)/root/usr/lib
	$(INSTALL) -m 0644 $(addprefix $(WR_DEVFILES_SYSROOT)/usr/lib/,crt1.o crti.o crtn.o) \
		$(addprefix $(WR_DEVFILES_GCCLIB),crtbegin.o crtend.o) $(@D)/root/usr/lib
	$(TARGET_OBJCOPY) --strip-debug $(WR_DEVFILES_GCCLIB)libgcc.a \
		$(@D)/root/usr/lib/libgcc.a
	$(INSTALL) -m 0644 $(WR_DEVFILES_GCCLIB)/../../../../c33-linux-musl/lib/libgcc_s_asneeded.so \
		$(@D)/root/usr/lib
	ln -sf /lib/libgcc_s.so.1 $(@D)/root/usr/lib/libgcc_s.so
	$(WR_DEVFILES_PKGDIR)/install-headers.sh "$(TOOLCHAIN_EXTERNAL_CROSS)gcc" \
		$(WR_DEVFILES_SYSROOT)/usr/include $(@D)/root/usr/include
endef

# target-finalize removes /usr/include and every .a from the target, which
# a compiler on it needs: put them into the root image after it.
define WR_DEVFILES_INSTALL
	cp -R $(WR_DEVFILES_DIR)/root/. $(TARGET_DIR)/
endef
WR_DEVFILES_ROOTFS_PRE_CMD_HOOKS += WR_DEVFILES_INSTALL

$(eval $(generic-package))
