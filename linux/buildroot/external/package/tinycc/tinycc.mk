################################################################################
#
# tinycc
#
################################################################################

# The pinned TinyCC with its C33 port (tinycc/ in the repository, shared
# with NuttX), which linux/sync-trees.sh keeps in the VM.
TINYCC_VERSION = local
TINYCC_SITE = $(HOME)/wr-linux/tinycc
TINYCC_SITE_METHOD = local
TINYCC_LICENSE = LGPL-2.1+
TINYCC_LICENSE_FILES = COPYING

# The toolchain's own sysroot: the C library and the kernel's UAPI
# headers, without the headers of every other package in staging.
TINYCC_SYSROOT = $(shell $(TOOLCHAIN_EXTERNAL_CROSS)gcc -print-sysroot)

TINYCC_CONF_OPTS = \
	--cpu=c33 --targetos=Linux --cross-prefix=$(TARGET_CROSS) \
	--config-musl --prefix=/usr --config-bcheck=no --config-backtrace=no \
	--sysincludepaths="{B}/include:/usr/include" \
	--libpaths="{B}:/usr/lib:/lib" --crtprefix=/usr/lib \
	--extra-cflags="$(TARGET_CFLAGS)" \
	--extra-ldflags="$(TARGET_LDFLAGS) -Wl,-z,stack-size=131072"

# tcc's runtime (libtcc1.a, runmain.o) is compiled by tcc, so a C33
# compiler for the build machine comes first. c2str converts tccdefs.h
# during the build, so it is the build machine's too.
define TINYCC_BUILD_CMDS
	mkdir -p $(@D)/host
	cd $(@D)/host && ../configure --cc="$(HOSTCC)" \
		--config-bcheck=no --config-backtrace=no
	$(HOST_MAKE_ENV) $(MAKE) -C $(@D)/host c33-tcc
	$(HOSTCC) -DC2STR $(@D)/conftest.c -o $(@D)/c2str.exe
	cd $(@D) && ./configure $(TINYCC_CONF_OPTS)
	$(TARGET_MAKE_ENV) $(MAKE) -C $(@D) tcc
	$(TARGET_MAKE_ENV) $(MAKE) -C $(@D)/lib XTCC=$(@D)/host/c33-tcc
endef

define TINYCC_INSTALL_TARGET_CMDS
	$(INSTALL) -D -m 0755 $(@D)/tcc $(TARGET_DIR)/usr/bin/tcc
	$(INSTALL) -d $(TARGET_DIR)/usr/lib/tcc/include
	$(INSTALL) -m 0644 $(@D)/include/*.h $(TARGET_DIR)/usr/lib/tcc/include
	$(INSTALL) -m 0644 $(@D)/runmain.o $(TARGET_DIR)/usr/lib/tcc
	$(INSTALL) -m 0644 $(addprefix $(TINYCC_SYSROOT)/usr/lib/,crt1.o crti.o crtn.o) \
		$(TARGET_DIR)/usr/lib
	rm -rf $(@D)/devfiles
	$(INSTALL) -D -m 0644 $(@D)/libtcc1.a $(@D)/devfiles/usr/lib/tcc/libtcc1.a
	$(TINYCC_PKGDIR)/install-headers.sh "$(TOOLCHAIN_EXTERNAL_CROSS)gcc" \
		$(TINYCC_SYSROOT)/usr/include $(@D)/devfiles/usr/include
endef

# target-finalize removes /usr/include and every .a from the target, which
# a compiler on it needs: put them into the root image after it.
define TINYCC_INSTALL_DEVFILES
	cp -R $(TINYCC_DIR)/devfiles/. $(TARGET_DIR)/
endef
TINYCC_ROOTFS_PRE_CMD_HOOKS += TINYCC_INSTALL_DEVFILES

$(eval $(generic-package))
