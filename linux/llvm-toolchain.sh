#!/bin/sh
# Make the all-LLVM C33 toolchain in the wr-linux VM, with no GNU tool:
#
#   linux/llvm-toolchain.sh
#
# LLVM from host-tools/toolchain-c33/llvm, built natively by build.sh there
# and installed into $guest_root/llvm/install: clang, lld and the LLVM
# binary tools. The sysroot, c33-linux-musl/sysroot, holds the kernel's
# UAPI headers and musl, built with them, and clang's resource directory
# holds compiler-rt (runtimes.sh). Cross builds call the compilers by the
# target's names, c33-linux-musl-clang, -clang++ and -cpp, and
# c33-unknown-linux-musl.cfg in the same directory sets the sysroot; the
# LLVM binary tools are c33-linux-musl-ar, -nm and so on. The kernel builds
# with make LLVM=$guest_root/llvm/install/bin/ (linux/build.sh with WR_LLVM
# set).
#
# C33_LINUX_TARGET=c33mmu-linux-musl makes the toolchain for Linux on the
# extended core instead, with c33mmu in place of c33 in those names. The
# targets share a prefix, and each has a sysroot and runtimes of its own.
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
install=$llvm/install
bin=$install/bin
target=${C33_LINUX_TARGET:-c33-linux-musl}
arch=${target%%-*}
triple=$arch-unknown-linux-musl
sysroot=$install/$target/sysroot
jobs=${JOBS:-4}

# LLVM itself, brought up to this checkout's port (a rebuild of an unchanged
# tree is empty), one link at a time: the VM has 8 GB.
JOBS=$jobs LINK_JOBS=1 "$root/host-tools/toolchain-c33/llvm/build.sh" "$llvm"

"$root/linux/sync-trees.sh" linux musl
rm -rf "$install/$target" "$llvm/linux-headers" "$llvm/musl-build"
mkdir -p "$sysroot/usr" "$llvm/musl-build"

# The toolchain's programs, installed by LLVM's install components.
for c in clang clang-resource-headers lld llvm-ar llvm-ranlib llvm-nm \
	llvm-objcopy llvm-strip llvm-objdump llvm-readobj llvm-readelf \
	llvm-size llvm-strings llvm-symbolizer llvm-mc; do
	cmake --install "$llvm/llvm-build" --prefix "$install" --component "$c" \
		>/dev/null
done

# The target's names. The part of the name before -clang or -cpp (the
# preprocessor) selects clang's target, and the configuration file named
# after the normalized triple, $triple.cfg, read from the
# directory of the clang binary, adds the sysroot.
for t in clang cpp; do
	ln -sf clang "$bin/$target-$t"
done
printf '%s\n' "--sysroot=<CFGDIR>/../$target/sysroot" >"$bin/$triple.cfg"
ln -sf ld.lld "$bin/$target-ld"
for t in ar nm objcopy objdump ranlib readelf strip size strings; do
	ln -sf "llvm-$t" "$bin/$target-$t"
done
ln -sf llvm-symbolizer "$bin/$target-addr2line"

make -C "$linux_source" O="$llvm/linux-headers" ARCH=c33 LLVM="$bin/" \
	INSTALL_HDR_PATH="$sysroot/usr" headers_install

cd "$llvm/musl-build"
musl_configure() {
	"$musl_source/configure" --target=$target --prefix=/usr --syslibdir=/lib \
		--enable-debug CC="$bin/$target-clang" CROSS_COMPILE="$bin/$target-"
}
# compiler-rt's builtins compile against musl's headers, and libc.so links
# them: headers, then the runtimes, then the library, configured again so
# that configure finds the builtins.
musl_configure
make install-headers DESTDIR="$sysroot"
LLVM_BIN=$bin SYSROOT=$sysroot C33_LINUX_TRIPLE=$triple \
	"$root/host-tools/toolchain-c33/llvm/runtimes.sh" "$llvm"
musl_configure
make -j"$jobs"
make install DESTDIR="$sysroot"
ln -sf ../usr/lib/libc.so "$sysroot/lib/ld-musl-$arch.so.1"

# The atomics wider than a word, called from code clang compiles: compiler-rt's
# shared library, in the sysroot for programs to load, and linked by
# -latomic.
rtdir=$(dirname "$("$bin/$target-clang" -print-libgcc-file-name)")
cp "$rtdir/libclang_rt.atomic.so" "$sysroot/lib/"
ln -sf ../../lib/libclang_rt.atomic.so "$sysroot/usr/lib/libatomic.so"

LLVM_BIN=$bin SYSROOT=$sysroot C33_LINUX_TRIPLE=$triple \
	"$root/host-tools/toolchain-c33/llvm/cxx-runtimes.sh" "$llvm"
ln -sf clang "$bin/$target-clang++"

printf '%s\n' "LLVM toolchain installed in $install"
