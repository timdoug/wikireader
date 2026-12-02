#!/bin/sh
# Make the all-LLVM C33 toolchain in the wr-linux VM, with no GNU tool:
#
#   linux/llvm-toolchain.sh
#
# clang, lld and the LLVM binary tools from host-tools/toolchain-c33/llvm,
# built natively into $guest_root/llvm by its build.sh; the kernel's UAPI
# headers and musl, built by clang and lld, in a sysroot; compiler-rt's
# builtins and crtbegin/crtend in clang's resource directory, and the
# bare-metal builtins the kernel links; and c33-linux-musl-* names in
# $guest_root/llvm/install/bin for Buildroot.  The kernel builds with
# make LLVM=$guest_root/llvm/llvm-build/bin/ (linux/build.sh with
# WR_LLVM set).
set -eu

if [ "$(uname -s)" != Linux ]; then
	echo "llvm-toolchain.sh must run inside the wr-linux VM" >&2
	exit 1
fi

root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
guest_root=${WR_LINUX_GUEST_ROOT:-/home/$USER.guest/wr-linux}
linux_source=${WR_LINUX_SOURCE:-$guest_root/linux-src}
musl_source=${WR_MUSL_SOURCE:-$guest_root/musl}
llvm=${WR_LLVM_WORK:-$guest_root/llvm}
bin=$llvm/llvm-build/bin
install=$llvm/install
target=c33-linux-musl
sysroot=$install/$target/sysroot
jobs=${JOBS:-4}

# LLVM itself, brought up to this checkout's port (an unchanged tree builds
# nothing), one link at a time: the VM has 8 GB.
JOBS=$jobs LINK_JOBS=1 "$root/host-tools/toolchain-c33/llvm/build.sh" "$llvm"

"$root/linux/sync-trees.sh" linux musl
rm -rf "$install" "$llvm/linux-headers" "$llvm/musl-build"
mkdir -p "$sysroot/usr" "$install/bin" "$llvm/musl-build"

# kbuild's own programs (fixdep, kconfig) run on the VM, built by its
# compiler: this clang has only the C33 back end.
make -C "$linux_source" O="$llvm/linux-headers" ARCH=c33 LLVM="$bin/" \
	HOSTCC=gcc HOSTCXX=g++ HOSTLDFLAGS=-fuse-ld=bfd \
	INSTALL_HDR_PATH="$sysroot/usr" headers_install

cc="$bin/clang --target=$target"
cd "$llvm/musl-build"
"$musl_source/configure" --target=$target --prefix=/usr --syslibdir=/lib \
	--enable-debug CC="$cc" AR="$bin/llvm-ar" RANLIB="$bin/llvm-ranlib"
# compiler-rt's builtins compile against musl's headers, and libc.so links
# them: headers, then the runtimes, then the library.
make install-headers DESTDIR="$sysroot"
SYSROOT=$sysroot "$root/host-tools/toolchain-c33/llvm/runtimes.sh" "$llvm"
# Again, now that configure finds the builtins for libc.so.
"$musl_source/configure" --target=$target --prefix=/usr --syslibdir=/lib \
	--enable-debug CC="$cc" AR="$bin/llvm-ar" RANLIB="$bin/llvm-ranlib"
make -j"$jobs"
make install DESTDIR="$sysroot"
ln -sf ../usr/lib/libc.so "$sysroot/lib/ld-musl-c33.so.1"

# libatomic, which Buildroot links wherever a GCC toolchain has it: the
# atomics wider than a word, from compiler-rt's atomic.c (a word or less is
# inline).
"$bin/clang" --target=$target --sysroot="$sysroot" -O2 \
	-c "$llvm/llvm-src/compiler-rt/lib/builtins/atomic.c" -o "$llvm/atomic.o"
rm -f "$sysroot/usr/lib/libatomic.a"
"$bin/llvm-ar" rcs "$sysroot/usr/lib/libatomic.a" "$llvm/atomic.o"
# And shared, libatomic.so.1, which GCC's programs on the image load.
"$bin/clang" --target=$target --sysroot="$sysroot" -shared \
	-Wl,-soname,libatomic.so.1 "$llvm/atomic.o" -o "$sysroot/lib/libatomic.so.1"
ln -sf ../../lib/libatomic.so.1 "$sysroot/usr/lib/libatomic.so"

# libgcc_s.so.1: compiler-rt's builtins as a shared library, under GCC's
# name for it, which TinyCC's programs on the device load and PCC links
# (with GCC's libgcc_s_asneeded.so script).  The helpers have the same
# names in both.
builtins=$("$bin/clang" --target=$target -print-libgcc-file-name)
"$bin/clang" --target=$target --sysroot="$sysroot" -shared -nostartfiles \
	-Wl,-soname,libgcc_s.so.1 -Wl,--whole-archive "$builtins" \
	-Wl,--no-whole-archive -o "$sysroot/lib/libgcc_s.so.1"
ln -sf ../../lib/libgcc_s.so.1 "$sysroot/usr/lib/libgcc_s.so"
printf '%s\n' '/* GNU ld script' \
	'   Add DT_NEEDED entry for libgcc_s.so only if needed.  */' \
	'INPUT ( AS_NEEDED ( -lgcc_s ) )' > "$sysroot/usr/lib/libgcc_s_asneeded.so"

# The names Buildroot's external toolchain takes.  Its version check reads
# -dumpversion, which clang answers with its own version; the wrapper gives
# the GCC version the configuration declares, whose C and ABI clang follows.
# Buildroot's wrapper passes its -Wl options to compiles too, which GCC
# ignores and clang reports as unused, an error under the -Werror of a
# configure probe (meson's); -Qunused-arguments makes clang ignore them.
# clang passes a language it lacks (Ada, for binutils' configure) to
# $target-gcc, which is this script again: that call fails here instead of
# starting another clang.
cat > "$install/bin/$target-gcc" <<EOF
#!/bin/sh
case "\$*" in
-dumpversion|-dumpfullversion) echo 16.2.0; exit 0 ;;
esac
if [ -n "\${C33_LLVM_WRAPPER:-}" ]; then
	echo "$target-gcc: a language clang lacks, and there is no GCC" >&2
	exit 1
fi
C33_LLVM_WRAPPER=1 exec "$bin/clang" --target=$target --sysroot="$sysroot" -Qunused-arguments "\$@"
EOF
cat > "$install/bin/$target-cpp" <<EOF
#!/bin/sh
exec "$bin/clang" --target=$target --sysroot="$sysroot" -E "\$@"
EOF
# The kernel's compiler: kbuild runs $CC bare (scripts/cc-version.sh),
# and this clang, with only the C33 back end, has no default target.
cat > "$install/bin/c33-elf-clang" <<EOF
#!/bin/sh
exec "$bin/clang" --target=c33-unknown-elf "\$@"
EOF
chmod +x "$install/bin/$target-gcc" "$install/bin/$target-cpp" \
	"$install/bin/c33-elf-clang"
ln -sf "$target-gcc" "$install/bin/$target-cc"
ln -sf "$bin/ld.lld" "$install/bin/$target-ld"
for t in ar nm objcopy objdump ranlib readelf strip size strings addr2line; do
	if [ -x "$bin/llvm-$t" ]; then
		ln -sf "$bin/llvm-$t" "$install/bin/$target-$t"
	fi
done
# GCC's LTO-aware archive tools, which some builds name: the LLVM tools
# read bitcode themselves.
for t in ar nm ranlib; do
	ln -sf "$bin/llvm-$t" "$install/bin/$target-gcc-$t"
done

printf '%s\n' "LLVM toolchain installed in $install"
