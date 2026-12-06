#!/bin/sh
# Build musl with c33-linux-musl-gcc and install it, with the kernel's UAPI
# headers, into that compiler's sysroot.
#
#   build.sh [headers]
#
# C33_LINUX_TARGET=c33mmu-linux-musl builds it for Linux on the extended
# core instead, with that compiler, whose prefix C33_TOOLCHAIN_WORK names.
#
# "headers" installs only the headers, using the bare-metal compiler: the
# step linux/toolchain.sh needs before it can build c33-linux-musl-gcc.
set -eu

if [ "$(uname -s)" != Linux ]; then
	echo "musl/build.sh must run inside the wr-linux VM" >&2
	exit 1
fi

root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
guest_root=${WR_LINUX_GUEST_ROOT:-/home/$USER.guest/wr-linux}
linux_source=${WR_LINUX_SOURCE:-$guest_root/linux-src}
musl_source=${WR_MUSL_SOURCE:-$guest_root/musl}
tool_dir=${C33_TOOLCHAIN_WORK:-$guest_root/toolchain}
build_dir=${WR_MUSL_BUILD:-$guest_root/musl-build}
headers_build=${WR_LINUX_HEADERS_BUILD:-$guest_root/linux-headers-build-musl}
jobs=${JOBS:-$(getconf _NPROCESSORS_ONLN)}
target=${C33_LINUX_TARGET:-c33-linux-musl}
case $target in
c33mmu-*) ldso=ld-musl-c33mmu.so.1 ;;
*) ldso=ld-musl-c33.so.1 ;;
esac
sysroot=$tool_dir/install/$target/sysroot
mode=${1:-all}

if [ "$mode" = headers ]; then
	cross=$tool_dir/install/bin/c33-epson-elf-
else
	cross=$tool_dir/install/bin/$target-
fi
if [ ! -x "${cross}gcc" ]; then
	echo "C33 compiler not found at ${cross}gcc" >&2
	echo "Run make -C linux toolchain first." >&2
	exit 1
fi

if [ ! -d "$musl_source/.git" ]; then
	echo "musl source not found at $musl_source" >&2
	echo "Run make -C linux fetch first." >&2
	exit 1
fi

"$root/linux/sync-trees.sh" linux musl
rm -rf "$sysroot" "$headers_build" "$build_dir"
mkdir -p "$sysroot/usr" "$headers_build" "$build_dir"
make -C "$linux_source" O="$headers_build" ARCH=c33 CROSS_COMPILE="$cross" \
	INSTALL_HDR_PATH="$sysroot/usr" headers_install

# musl's own allocator, mallocng, falls back to mmap where no-MMU Linux has
# no brk and gives memory back by whole mappings, which no-MMU munmap takes.
# Unlike oldmalloc, which never returns its heap here, a process gives back
# what it frees.  It costs a little: about 1.5 ms an exec, 250 KB less
# available with X up, and realloc past 128 KB copies, since mremap cannot
# grow a mapping without an MMU (musl/bench).
cd "$build_dir"
"$musl_source/configure" --target=$target --prefix=/usr --syslibdir=/lib \
	--enable-debug CC="${cross}gcc" AR="${cross}ar" RANLIB="${cross}ranlib"

if [ "$mode" = headers ]; then
	make install-headers DESTDIR="$sysroot"
	printf '%s\n' "C33 kernel and musl headers installed in $sysroot"
	exit 0
fi

make -j"$jobs"
make install DESTDIR="$sysroot"
test -f "$sysroot/usr/lib/libc.a"
# ld.so is libc.so; musl links it by absolute path, which Buildroot cannot
# follow inside a sysroot.
ln -sf ../usr/lib/libc.so "$sysroot/lib/$ldso"
test -e "$sysroot/lib/$ldso"

if "${cross}readelf" -d "$sysroot/usr/lib/libc.so" | grep -q 'NEEDED'; then
	echo "libc.so unexpectedly needs another library" >&2
	exit 1
fi

libc_bytes=$(wc -c < "$sysroot/usr/lib/libc.so")
printf '%s\n' "C33 libc.so: $libc_bytes bytes"
printf '%s\n' "C33 musl installed in $sysroot"
