#!/bin/sh
# Build glibc with c33mmu-linux-gnu-gcc and install it, with the kernel's
# UAPI headers, into that compiler's sysroot. linux/toolchain-gnu.sh runs
# this between GCC's two passes; the first pass has no C library headers,
# and glibc is the first thing it builds.
#
#   build.sh
#
# C33_TOOLCHAIN_WORK names the toolchain's work directory and
# WR_LINUX_SOURCE the kernel tree whose headers are installed.
set -eu

if [ "$(uname -s)" != Linux ]; then
	echo "glibc/build.sh must run inside the wr-linux VM" >&2
	exit 1
fi

root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
guest_root=${WR_LINUX_GUEST_ROOT:-/home/$USER.guest/wr-linux}
linux_source=${WR_LINUX_SOURCE:-$guest_root/kv260/linux-src}
glibc_source=${WR_GLIBC_SOURCE:-$guest_root/glibc}
tool_dir=${C33_TOOLCHAIN_WORK:-$guest_root/toolchain-gnu}
build_dir=${WR_GLIBC_BUILD:-$tool_dir/glibc-build}
headers_build=$tool_dir/linux-headers-build
jobs=${JOBS:-$(getconf _NPROCESSORS_ONLN)}
target=c33mmu-linux-gnu
sysroot=$tool_dir/install/$target/sysroot
cross=$tool_dir/install/bin/$target-

if [ ! -x "${cross}gcc" ]; then
	echo "C33 compiler not found at ${cross}gcc" >&2
	echo "Run linux/toolchain-gnu.sh first." >&2
	exit 1
fi
if [ ! -d "$glibc_source/.git" ]; then
	echo "glibc source not found at $glibc_source" >&2
	echo "Run make -C linux fetch first." >&2
	exit 1
fi

"$root/linux/sync-trees.sh" linux glibc
# The headers and glibc are installed into a new sysroot, which replaces
# the old one at the end. The C++ compiler of the final pass links its
# programs against the old one, so configure's C++ link test passes on a
# rebuild and glibc's C++ tests are built. The first build, by the first
# pass, has only C: the test fails and C++ is left out. An empty CXX would
# select the build machine's g++.
# glibc is built against the kernel headers in a directory of their own,
# which stays in place for later makes in the build tree, such as its
# tests, and a copy goes into the sysroot.
staging=$tool_dir/sysroot-new
headers=$tool_dir/linux-headers
rm -rf "$staging" "$headers" "$headers_build" "$build_dir"
mkdir -p "$staging/usr" "$headers" "$headers_build" "$build_dir"
make -C "$linux_source" O="$headers_build" ARCH=c33 CROSS_COMPILE="$cross" \
	INSTALL_HDR_PATH="$headers" headers_install
cp -R "$headers/include" "$staging/usr/"

cd "$build_dir"
"$glibc_source/configure" \
	--build="$("$glibc_source/scripts/config.guess")" \
	--host="$target" \
	--prefix=/usr \
	--with-headers="$headers/include" \
	--enable-shared \
	--disable-nscd \
	CC="${cross}gcc" CXX="${cross}g++" \
	AR="${cross}ar" RANLIB="${cross}ranlib"
make -j"$jobs"
make install install_root="$staging"
rm -rf "$sysroot"
mv "$staging" "$sysroot"
