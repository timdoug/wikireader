################################################################################
#
# pcc
#
################################################################################

# The pinned PCC with its C33 back end (pcc/ in the repository), which
# linux/sync-trees.sh keeps in the VM.
PCC_VERSION = local
PCC_SITE = $(HOME)/wr-linux/pcc
PCC_SITE_METHOD = local
PCC_LICENSE = BSD-2-Clause, BSD-3-Clause, BSD-4-Clause (Caldera)
PCC_LICENSE_FILES = LICENSE.md

# Programs link the compiler runtime the system was built with
# (os/linux/ccconfig.h): compiler-rt from clang, GCC's libgcc otherwise.
ifeq ($(BR2_TOOLCHAIN_EXTERNAL_CLANG),y)
PCC_RUNTIME_CFLAGS = -DC33_COMPILER_RT
endif

# mkext runs on the build machine to make the instruction tables. ccom
# recurses through expression trees, so it gets more than the default
# 32 KB of stack.
PCC_CONF_ENV = \
	CC_FOR_BUILD="$(HOSTCC)" \
	CFLAGS="-O2 $(PCC_RUNTIME_CFLAGS)" \
	LDFLAGS="$(TARGET_LDFLAGS) -Wl,-z,stack-size=262144"
PCC_CONF_OPTS = \
	--target=$(GNU_TARGET_NAME) --disable-multiarch \
	--with-assembler=as --with-linker=ld \
	--with-incdir=/usr/include --with-libdir=/usr/lib

define PCC_INSTALL_TARGET_CMDS
	$(INSTALL) -D -m 0755 $(@D)/cc/cc/cc $(TARGET_DIR)/usr/bin/pcc
	$(INSTALL) -D -m 0755 $(@D)/cc/ccom/ccom $(TARGET_DIR)/usr/libexec/ccom
	$(INSTALL) -D -m 0755 $(@D)/cc/cpp/cpp $(TARGET_DIR)/usr/libexec/cpp
endef

$(eval $(autotools-package))
