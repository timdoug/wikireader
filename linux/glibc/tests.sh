#!/bin/sh
# Build linux/glibc/tests/ with c33mmu-linux-gnu-gcc and -g++, once as PIEs
# linked to ld-linux-c33mmu.so.1 and once with -static, and copy them with
# the shared runtime, stripped, to $WR_ARTIFACTS for
# kv260/tools/glibc-test.py:
#
#   bin/                      the test programs
#   lib/ld-linux-c33mmu.so.1  glibc's dynamic linker
#   lib/c33mmu-linux-gnu/     libc, libm, libgcc_s and libstdc++
#
# The libraries go to the multiarch directory /lib/c33mmu-linux-gnu, apart
# from the musl image's own libgcc_s and libstdc++ in /lib. DT_RPATH in
# the programs names it, and dlopen searches DT_RPATH too, which covers
# glibc's load of libgcc_s for cancellation.
#
#   tests.sh
#
# C33_TOOLCHAIN_WORK names the toolchain's work directory.
set -eu

root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
guest_root=${WR_LINUX_GUEST_ROOT:-/home/$USER.guest/wr-linux}
tool_dir=${C33_TOOLCHAIN_WORK:-$guest_root/toolchain-gnu}
out=${WR_ARTIFACTS:-$root/linux/artifacts/kv260-glibc}
target=c33mmu-linux-gnu
cross=$tool_dir/install/bin/$target-
sysroot=$tool_dir/install/$target/sysroot
libdir=/lib/$target
rpath="-Wl,--disable-new-dtags,-rpath=$libdir"

rm -rf "$out/bin" "$out/lib"
mkdir -p "$out/bin" "$out/lib/$target"
for source in "$root"/linux/glibc/tests/*.c "$root"/linux/glibc/tests/*.cc; do
	case "$source" in
	*.c) cc=${cross}gcc name=$(basename "$source" .c) ;;
	*) cc=${cross}g++ name=$(basename "$source" .cc) ;;
	esac
	"$cc" -O2 -Wall -Wextra -pthread $rpath -o "$out/bin/$name" \
		"$source" -lm
	"$cc" -O2 -Wall -Wextra -pthread -static -DSTATIC_TEST \
		-o "$out/bin/$name-static" "$source" -lm
done
"${cross}strip" --strip-unneeded -o "$out/lib/ld-linux-c33mmu.so.1" \
	"$sysroot/lib/ld-linux-c33mmu.so.1"
for lib in "$sysroot/lib/libc.so.6" "$sysroot/lib/libm.so.6" \
	"$tool_dir/install/$target/lib/libgcc_s.so.1" \
	"$tool_dir/install/$target/lib/libstdc++.so.6"; do
	"${cross}strip" --strip-unneeded -o "$out/lib/$target/$(basename "$lib")" \
		"$(readlink -f "$lib")"
done
"${cross}strip" "$out"/bin/*
