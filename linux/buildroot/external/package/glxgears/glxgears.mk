################################################################################
#
# glxgears
#
################################################################################

GLXGEARS_VERSION = 863fe08da393ad5c6376f26e0ec88fcff4fe7f91
GLXGEARS_SITE = https://gitlab.freedesktop.org/mesa/demos.git
GLXGEARS_SITE_METHOD = git
GLXGEARS_LICENSE = MIT
GLXGEARS_LICENSE_FILES = src/xdemos/glxgears.c
GLXGEARS_DEPENDENCIES = mesa7 xlib_libX11

define GLXGEARS_BUILD_CMDS
	$(TARGET_CC) $(TARGET_CFLAGS) $(@D)/src/xdemos/glxgears.c \
		-o $(@D)/glxgears $(TARGET_LDFLAGS) -lGL -lX11 -lm
endef

define GLXGEARS_INSTALL_TARGET_CMDS
	$(INSTALL) -D -m 0755 $(@D)/glxgears $(TARGET_DIR)/usr/bin/glxgears
endef

$(eval $(generic-package))
