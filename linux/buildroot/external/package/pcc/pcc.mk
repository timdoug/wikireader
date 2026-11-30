################################################################################
#
# pcc
#
################################################################################

# The pinned PCC with its C33 back end (pcc/ in the repository), which
# linux/sync-trees.sh keeps in the VM. The compiler is in the tree's pcc/.
PCC_VERSION = local
PCC_SITE = $(HOME)/wr-linux/pcc
PCC_SITE_METHOD = local
PCC_SUBDIR = pcc
PCC_LICENSE = BSD-2-Clause, BSD-3-Clause, BSD-4-Clause (Caldera)
PCC_LICENSE_FILES = pcc/mip/reader.c pcc/cc/ccom/pftn.c

# mkext runs on the build machine to make the instruction tables. PCC
# names a variable "true", a keyword in C23.  ccom recurses through
# expression trees, so it gets more than the default 32 KB of stack.
PCC_CONF_ENV = \
	CC_FOR_BUILD="$(HOSTCC)" \
	CFLAGS="-O2 -std=gnu11" \
	LDFLAGS="$(TARGET_LDFLAGS) -Wl,-z,stack-size=262144"
PCC_CONF_OPTS = \
	--target=$(GNU_TARGET_NAME) --disable-multiarch \
	--with-assembler=as --with-linker=ld \
	--with-incdir=/usr/include --with-libdir=/usr/lib

define PCC_INSTALL_TARGET_CMDS
	$(INSTALL) -D -m 0755 $(@D)/pcc/cc/cc/cc $(TARGET_DIR)/usr/bin/pcc
	$(INSTALL) -D -m 0755 $(@D)/pcc/cc/ccom/ccom $(TARGET_DIR)/usr/libexec/ccom
	$(INSTALL) -D -m 0755 $(@D)/pcc/cc/cpp/cpp $(TARGET_DIR)/usr/libexec/cpp
endef

$(eval $(autotools-package))
