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

# Programs link the compiler runtime the system was built with (tcc.h,
# TCC_LIBGCC): compiler-rt's builtins from clang, GCC's libgcc_s otherwise.
ifeq ($(BR2_TOOLCHAIN_EXTERNAL_CLANG),y)
TINYCC_RUNTIME_CFLAGS = -DC33_COMPILER_RT
endif

# configure puts the cross prefix in front of --cc: gcc or clang.
TINYCC_CONF_OPTS = \
	--cpu=c33 --targetos=Linux --cross-prefix=$(TARGET_CROSS) \
	--cc=$(patsubst $(TARGET_CROSS)%,%,$(TARGET_CC)) \
	--config-musl --prefix=/usr --config-bcheck=no --config-backtrace=no \
	--sysincludepaths="{B}/include:/usr/include" \
	--libpaths="{B}:/usr/lib:/lib" --crtprefix=/usr/lib \
	--extra-cflags="$(TARGET_CFLAGS) $(TINYCC_RUNTIME_CFLAGS)" \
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
	rm -rf $(@D)/devfiles
	$(INSTALL) -D -m 0644 $(@D)/libtcc1.a $(@D)/devfiles/usr/lib/tcc/libtcc1.a
endef

# target-finalize removes every .a from the target: put libtcc1.a into the
# root image after it.  wr-devfiles does the same for the headers.
define TINYCC_INSTALL_DEVFILES
	cp -R $(TINYCC_DIR)/devfiles/. $(TARGET_DIR)/
endef
TINYCC_ROOTFS_PRE_CMD_HOOKS += TINYCC_INSTALL_DEVFILES

$(eval $(generic-package))
