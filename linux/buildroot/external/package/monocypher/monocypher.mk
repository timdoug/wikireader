################################################################################
#
# monocypher
#
################################################################################

MONOCYPHER_VERSION = 4.0.3
MONOCYPHER_SITE = https://monocypher.org/download
MONOCYPHER_LICENSE = BSD-2-Clause or CC0-1.0
MONOCYPHER_LICENSE_FILES = LICENCE.md
MONOCYPHER_INSTALL_STAGING = YES
MONOCYPHER_INSTALL_TARGET = NO

define MONOCYPHER_BUILD_CMDS
	$(TARGET_MAKE_ENV) $(MAKE) -C $(@D) CC="$(TARGET_CC)" AR="$(TARGET_AR)" \
		CFLAGS="$(TARGET_CFLAGS)" lib/libmonocypher.a
endef

define MONOCYPHER_INSTALL_STAGING_CMDS
	$(INSTALL) -D -m 0644 $(@D)/lib/libmonocypher.a \
		$(STAGING_DIR)/usr/lib/libmonocypher.a
	$(INSTALL) -D -m 0644 $(@D)/src/monocypher.h \
		$(STAGING_DIR)/usr/include/monocypher.h
	$(INSTALL) -D -m 0644 $(@D)/src/optional/monocypher-ed25519.h \
		$(STAGING_DIR)/usr/include/monocypher-ed25519.h
endef

$(eval $(generic-package))
