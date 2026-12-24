################################################################################
#
# wr-xorg
#
################################################################################

# The X session on the panel: Buildroot's xorg-server, configured below,
# with its modesetting driver and libinput; startx, which writes the server's
# configuration (there is no udev to find the devices) and starts twm,
# xeyes and an xterm with the on-screen keyboard; and the keymap.  The
# server's patches, modesetting's one-bit support among them, are in
# patches/xserver_xorg-server.
WR_XORG_VERSION = local
WR_XORG_SITE = $(BR2_EXTERNAL_WIKIREADER_PATH)/package/wr-xorg
WR_XORG_SITE_METHOD = local
WR_XORG_LICENSE = MIT
# After the server and xkeyboard-config, whose keyboard data this replaces
# with the one keymap the server loads.
WR_XORG_DEPENDENCIES = host-xapp_xkbcomp xkeyboard-config xserver_xorg-server \
	xdriver_xf86-input-libinput xlib_libX11

WR_XORG_KEYMAP = /usr/share/X11/xkb/wikireader.xkm

ifeq ($(BR2_c33_mmu),y)
WR_XORG_DEPENDENCIES += host-xlib_libX11
WR_XORG_COMPOSE_KEY = key <MENU> { type[Group1]="TWO_LEVEL", [ Menu, Multi_key ] };
define WR_XORG_BUILD_COMPOSE
	python3 $(@D)/compose-cache.py $(HOST_DIR) $(TARGET_DIR) $(@D)/compose-cache
endef
define WR_XORG_INSTALL_COMPOSE
	for f in $(@D)/compose-cache/l4_*; do \
		if test -f "$$f"; then \
			$(INSTALL) -D -m 0644 "$$f" $(TARGET_DIR)/usr/share/X11/compose-cache/$${f##*/}; \
		fi; \
	done
endef
endif

# The extensions are off because the programs on the desktop never call
# them. DRI2 is off too: in the modesetting driver of 26.1, the DRI2 code
# compiles only with glamor, which needs OpenGL. On the KV260, MIT-SHM
# lets clients such as Mesa share an image with Xorg. Composite
# supplies backing store for Fluxbox frames. Keep both off on the one-bit
# panel through patch 0008. The additional 32-bit visual can exhaust the
# WikiReader's RAM. Without pciaccess, drivers would call a removed API.
# Record, DBE, client IDs and XFree86-VidMode are always built, since meson
# lacks a switch for them. The keymap is compiled at build time. Without an
# MMU, the stack of a program is the size set at link time, so the link sets
# the size the recursion in the server uses.
# The later -D options override the ones from Buildroot, and the CFLAGS
# replace the -O2 from Buildroot with -Os from TARGET_CFLAGS.
ifeq ($(BR2_PACKAGE_WR_XORG),y)
XSERVER_XORG_SERVER_CONF_OPTS += \
	-Dxres=false -Dxv=false -Dxvmc=false -Dscreensaver=false \
	-Ddpms=false -Dxace=false -Dmitshm=$(if $(BR2_c33_mmu),true,false) \
	-Dxdmcp=false -Dxdm-auth-1=false \
	-Dxselinux=false -Dxcsecurity=false -Dxinerama=false \
	-Dcomposite=$(if $(BR2_c33_mmu),true,false) -Ddga=false \
	-Ddri1=false -Ddri2=false -Ddri3=false -Dglamor=false -Dglx=false \
	-Dudev=false -Dudev_kms=false -Dvgahw=false \
	-Dint10=false -Dlinux_acpi=false -Dlinux_apm=false -Dagp=false \
	-Dsuid_wrapper=false \
	-Dinput_thread=false -Dlibunwind=false -Dipv6=false \
	-Dlisten_tcp=false -Dlisten_unix=true -Dlisten_local=false \
	-Ddocs=false -Ddevel-docs=false -Dxvfb=false -Dxephyr=false \
	-Dxf86-input-inputtest=false \
	-Ddefault_font_path=built-ins -Dxkb_output_dir=/tmp
XSERVER_XORG_SERVER_CFLAGS = $(TARGET_CFLAGS) \
	-DXKB_COMPILED_KEYMAP=$(WR_XORG_KEYMAP)
XSERVER_XORG_SERVER_LDFLAGS = $(TARGET_LDFLAGS) -Wl,-z,stack-size=131072
endif

# A US keyboard, compiled here from xkeyboard-config's sources: the target
# carries only the result.
define WR_XORG_BUILD_CMDS
	printf '%s\n' 'xkb_keymap {' \
		'	xkb_keycodes { include "evdev+aliases(qwerty)" };' \
		'	xkb_types { include "complete" };' \
		'	xkb_compat { include "complete" };' \
		'	xkb_symbols { include "pc+us+inet(evdev)" $(WR_XORG_COMPOSE_KEY) };' \
		'	xkb_geometry { include "pc(pc105)" };' \
		'};' > $(@D)/wikireader.xkb
	$(HOST_DIR)/bin/xkbcomp -w 0 -I$(XKEYBOARD_CONFIG_DIR) -xkm \
		$(@D)/wikireader.xkb $(@D)/wikireader.xkm
	$(WR_XORG_BUILD_COMPOSE)
endef

# libinput keeps its generic quirks; those for named vendors' USB and
# Bluetooth devices and for other machines, which libinput parses at every
# start, 4 s here, cannot match the WikiReader's own input devices.
define WR_XORG_INSTALL_TARGET_CMDS
	find $(TARGET_DIR)/usr/share/libinput -name '[35]0-*.quirks' -delete
	rm -rf $(TARGET_DIR)/usr/share/X11/xkb
	$(INSTALL) -D -m 0644 $(@D)/wikireader.xkm $(TARGET_DIR)$(WR_XORG_KEYMAP)
	$(INSTALL) -D -m 0755 $(@D)/startx $(TARGET_DIR)/usr/bin/startx
	$(INSTALL) -D -m 0644 $(@D)/wikireader.twmrc \
		$(TARGET_DIR)/usr/share/X11/twm/wikireader.twmrc
	$(INSTALL) -D -m 0755 $(@D)/xkeyboard $(TARGET_DIR)/usr/bin/xkeyboard
	$(INSTALL) -D -m 0644 $(@D)/XVkbd-wikireader \
		$(TARGET_DIR)/usr/share/X11/app-defaults/XVkbd-wikireader
	python3 $(@D)/prepare-locale.py \
		$(TARGET_DIR)/usr/share/X11/locale/en_US.UTF-8/XLC_LOCALE
	$(WR_XORG_INSTALL_COMPOSE)
endef

# xorg-server selects the misc and cursor font files, 5.9 MB, which a
# libXfont2 of built-in fonts only cannot read.
define WR_XORG_REMOVE_FONT_FILES
	rm -rf $(TARGET_DIR)/usr/share/fonts/X11
endef
WR_XORG_TARGET_FINALIZE_HOOKS += WR_XORG_REMOVE_FONT_FILES

$(eval $(generic-package))
