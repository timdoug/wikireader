################################################################################
#
# wr-xterm
#
################################################################################

WR_XTERM_VERSION = local
WR_XTERM_SITE = $(BR2_EXTERNAL_WIKIREADER_PATH)/package/wr-xterm
WR_XTERM_SITE_METHOD = local
WR_XTERM_DEPENDENCIES = xterm

# Bitmap fonts from the server, no session manager, luit or Tektronix terminal.
XTERM_CONF_OPTS += --disable-session-mgt --disable-tek4014 --disable-luit \
	--disable-setuid --disable-setgid
# No FreeType on the WikiReader: xorg-server's libXft brings it into the build,
# and xterm would load it and fontconfig, 680 KB of text and 280 KB of heap,
# to draw 5x8. The desktop of the KV260 system has outline fonts.
ifneq ($(BR2_c33_mmu),y)
XTERM_CONF_OPTS += --disable-freetype
# Under -S the terminfo entry changes nothing (patches/xterm/0003), and
# libncursesw, loaded whole, is 248 KB of text and 20 KB of data in every
# xterm. With the calls compiled out, --as-needed leaves the library out
# of xterm.
XTERM_CONF_ENV += CPPFLAGS="$(TARGET_CPPFLAGS) -DOPT_TCAP_LIBRARY=0"
WR_XTERM_LDFLAGS = -Wl,--as-needed
endif
# No run path to the sysroot: see external.mk.
XTERM_CONF_OPTS += --disable-rpath-hack
# UTF-8 bring-up overflowed 32 and 64 KiB fixed NOMMU stacks; give it
# 128 KiB like Xorg rather than the default 32 KiB.
XTERM_CONF_ENV += LDFLAGS="$(TARGET_LDFLAGS) $(WR_XTERM_LDFLAGS) -Wl,-z,stack-size=131072"

define WR_XTERM_BUILD_CMDS
	$(TARGET_CC) $(TARGET_CFLAGS) -Wall -Wextra -Werror \
		$(@D)/wr-xterm.c -o $(@D)/wr-xterm $(TARGET_LDFLAGS)
endef

define WR_XTERM_INSTALL_TARGET_CMDS
	$(INSTALL) -D -m 0755 $(XTERM_DIR)/xterm \
		$(TARGET_DIR)/usr/libexec/xterm
	$(INSTALL) -m 0755 $(@D)/wr-xterm $(TARGET_DIR)/usr/bin/xterm
endef

$(eval $(generic-package))
