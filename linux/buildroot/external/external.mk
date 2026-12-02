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

# strace decodes structures as its own bundled kernel headers, Linux 7.3,
# have them, and configure takes those only when the toolchain's are older.
# Headers from Linux 7.4 change some (struct io_uring_rsrc_update2,
# struct bpf_link_info), and strace 7.3 fails to build against them; the
# bundled ones build with any toolchain's headers.
STRACE_CONF_OPTS += --enable-bundled=yes
