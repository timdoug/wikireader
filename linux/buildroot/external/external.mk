include $(sort $(wildcard $(BR2_EXTERNAL_WIKIREADER_PATH)/package/*/*.mk))

# libtool links a target program or library with a run path to every
# library directory it used outside the system ones: the sysroot's, and a
# library of the same package's build tree.  fix-rpath empties each on the
# target, but the string's length, the build directory's, stays in the
# binary, so the image depended on where it was built.  No target binary
# needs a run path, so link none: the change Fedora makes to every
# package's libtool script, made at the end of each target configure.
define WR_LIBTOOL_NO_RUN_PATH
	$(if $(filter end,$(1)),$(if $(filter configure,$(2)),\
		$(if $(filter target,$($(PKG)_TYPE)),\
			for f in $$(find $($(PKG)_DIR) -name libtool -type f); do \
				grep -q '^hardcode_libdir_flag_spec=' $$f || continue; \
				$(SED) 's/^hardcode_libdir_flag_spec=.*/hardcode_libdir_flag_spec=""/' \
					-e 's/^runpath_var=.*/runpath_var=/' $$f; \
			done)))
endef
GLOBAL_INSTRUMENTATION_HOOKS += WR_LIBTOOL_NO_RUN_PATH

# Without an MMU a program's stack is the size its link asks for, 32 KB by
# default, and nothing grows it.  cage and foot each reach 44 KB starting
# a session (wremu, high-water mark of the zeroed stack).
CAGE_LDFLAGS += -Wl,-z,stack-size=65536
FOOT_LDFLAGS += -Wl,-z,stack-size=65536

# Mesa 7 emulates GLX in the client, so the X server is built without it.
XSERVER_XORG_SERVER_CONF_OPTS += -Ddri1=false -Dglx=false

# Fluxbox without translated messages.
FLUXBOX_CONF_OPTS += --disable-nls

# Let the C33 compiler inline across Dillo's parser and layout libraries.
# The archives contain LTO objects, so build their indexes with GCC's tools.
ifeq ($(BR2_c33_mmu),y)
DILLO_CONF_ENV += \
	CFLAGS="$(TARGET_CFLAGS) -flto=auto -fno-semantic-interposition" \
	CXXFLAGS="$(TARGET_CXXFLAGS) -flto=auto -fno-semantic-interposition" \
	AR="$(TARGET_CROSS)gcc-ar" RANLIB="$(TARGET_CROSS)gcc-ranlib"
endif

# Without an MMU the stack of a program has the size set at the link, 32 KB
# by default. The HTML parser and the layout of Dillo recurse with the
# nesting of a page: 38 KB on the front page of Hacker News (wremu,
# high-water mark of the zeroed stack).
ifeq ($(BR2_USE_MMU),)
DILLO_CONF_ENV += LDFLAGS="$(TARGET_LDFLAGS) -Wl,-z,stack-size=262144"
endif

# The images are without the certificate bundle (post-build.sh), so curl
# verifies against the hashed directory, /etc/ssl/certs, alone.
LIBCURL_CONF_OPTS += --without-ca-bundle

# The public key operations of a TLS handshake take seconds with less.
LIBOPENSSL_CFLAGS += -O3

# Without an MMU fork() of musl links and then fails with ENOSYS. With
# HAVE_FORK undefined Dropbear starts the proxy command of dbclient and the
# ssh of scp with vfork().
ifeq ($(BR2_USE_MMU),)
DROPBEAR_CONF_ENV += ac_cv_func_fork=no
endif

# The ML-KEM-768 code of Dropbear keeps its matrices on the stack: dbclient
# reaches 52 KB in a mlkem768x25519-sha256 key exchange (wremu, high-water
# mark of the zeroed stack), past the default 32 KB.
DROPBEAR_CONF_ENV += LDFLAGS="$(TARGET_LDFLAGS) -Wl,-z,stack-size=65536"

# The client sends the key pair of the first key exchange in its list with
# the first packet. For sntrup761x25519-sha512 that key pair takes 34 s
# on the 60 MHz S1C33, in every connection, whichever exchange the server
# picks. Without it mlkem768x25519-sha256 is first, 0.8 s.
define WR_DROPBEAR_NO_SNTRUP761
	echo '#define DROPBEAR_SNTRUP761 0' >> $(@D)/localoptions.h
endef
DROPBEAR_POST_EXTRACT_HOOKS += WR_DROPBEAR_NO_SNTRUP761
