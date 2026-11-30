################################################################################
#
# c33-binutils
#
################################################################################

# The binutils of the cross toolchain, with its C33 port: the same tarball,
# the port's files and its patches, applied in file-name order as
# host-tools/toolchain-c33/tools/prepare-source.sh applies them.
C33_BINUTILS_VERSION = 2.47
C33_BINUTILS_SOURCE = binutils-$(C33_BINUTILS_VERSION).tar.xz
C33_BINUTILS_SITE = https://ftp.gnu.org/gnu/binutils
C33_BINUTILS_LICENSE = GPL-3.0+
C33_BINUTILS_LICENSE_FILES = COPYING3
C33_BINUTILS_PORT = $(BR2_EXTERNAL_WIKIREADER_PATH)/../../../host-tools/toolchain-c33/binutils

define C33_BINUTILS_APPLY_PORT
	cp -R $(C33_BINUTILS_PORT)/files/. $(@D)/
	for p in $$(for q in $(C33_BINUTILS_PORT)/patches/*/*.patch; do \
			echo "$${q##*/} $$q"; done | sort | cut -d' ' -f2); do \
		patch -d $(@D) -p1 --forward --silent < $$p || exit 1; \
	done
endef
C33_BINUTILS_POST_EXTRACT_HOOKS += C33_BINUTILS_APPLY_PORT

C33_BINUTILS_CONF_OPTS = \
	--target=$(GNU_TARGET_NAME) --disable-shared --disable-nls \
	--disable-werror --disable-gdb --disable-gdbserver --disable-sim \
	--disable-gprofng --disable-plugins --disable-gold --disable-libctf \
	--without-zstd --without-debuginfod --without-msgpack
C33_BINUTILS_CONF_ENV = MAKEINFO=true
C33_BINUTILS_MAKE_OPTS = MAKEINFO=true all-gas all-ld all-binutils

define C33_BINUTILS_INSTALL_TARGET_CMDS
	$(INSTALL) -D -m 0755 $(@D)/gas/as-new $(TARGET_DIR)/usr/bin/as
	$(INSTALL) -D -m 0755 $(@D)/ld/ld-new $(TARGET_DIR)/usr/bin/ld
	$(INSTALL) -D -m 0755 $(@D)/binutils/ar $(TARGET_DIR)/usr/bin/ar
	$(INSTALL) -D -m 0755 $(@D)/binutils/nm-new $(TARGET_DIR)/usr/bin/nm
	$(INSTALL) -D -m 0755 $(@D)/binutils/strip-new $(TARGET_DIR)/usr/bin/strip
	ln -sf ar $(TARGET_DIR)/usr/bin/ranlib
endef

$(eval $(autotools-package))
