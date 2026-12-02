#!/bin/sh
# Build the bare-metal runtimes with the C33 LLVM toolchain, no GNU tool:
#
#   runtimes.sh [WORK]
#
#   compiler-rt's builtins   libclang_rt.builtins-c33.a, in libgcc's place
#   samo-lib/grifo/stubs     libgrifo.a, Grifo's system calls
#   samo-lib/mini-libc       libc.a
#
# into WORK/llvm-runtimes (WORK defaults to ../work).  The toolchain is
# WORK/llvm-build/bin (build.sh).
#
# With a C33 Linux sysroot in $SYSROOT (default WORK/musl-sysroot/sysroot),
# it also builds the FDPIC builtins and compiler-rt's crtbegin and crtend
# for c33-unknown-linux-musl into clang's resource directory, where the
# driver looks for them.
set -eu

here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../../.." && pwd)
work=$(cd "${1:-$here/../work}" && pwd)
bin=$work/llvm-build/bin
src=$work/llvm-project-23.1.7
[ -d "$src" ] || src=$work/llvm-src
out=$work/llvm-runtimes
target=--target=c33-unknown-elf
jobs=${JOBS:-4}

mkdir -p "$out/builtins" "$out/grifo" "$out/mini-libc"

# Compile each SRC (relative to DIR) to OBJDIR in parallel, JOBS at a time,
# with $CFLAGS.
compile_all() {
	dir=$1 objdir=$2
	shift 2
	printf '%s\n' "$@" | CC="$bin/clang" TARGET="$target" DIR="$dir" \
		OBJDIR="$objdir" CFLAGS="$CFLAGS" xargs -n 1 -P "$jobs" sh -c '
		o="$OBJDIR/$(echo "${1%.*}" | tr / _).o"
		exec "$CC" $TARGET $CFLAGS -c "$DIR/$1" -o "$o"
	' compile
}

echo "==> compiler-rt builtins"
builtins=$src/compiler-rt/lib/builtins
# The generic C sources; those for Apple and trampolines do not apply, and
# c33/ replaces the 32-bit division (the core lacks a divide instruction).
c33_sources=$(cd "$builtins" && ls c33/*.c c33/*.S)
sources=$(awk '/^set\(GENERIC_SOURCES/,/^\)/' "$builtins/CMakeLists.txt" |
	tr -d ' ' | grep '\.c$' |
	grep -v -e '^apple_versioning\.c$' -e '^os_version_check\.c$' \
		-e '^trampoline_setup\.c$' -e '^u\{0,1\}divsi3\.c$' \
		-e '^u\{0,1\}modsi3\.c$' -e '^u\{0,1\}divmodsi4\.c$')
sources="$sources $c33_sources"
rm -f "$out"/builtins/*.o
CFLAGS="-O2 -ffreestanding -fno-builtin -fomit-frame-pointer -w"
compile_all "$builtins" "$out/builtins" $sources
rm -f "$out/libclang_rt.builtins-c33.a"
"$bin/llvm-ar" rcs "$out/libclang_rt.builtins-c33.a" "$out"/builtins/*.o
# Also where clang finds it for c33-unknown-elf (-print-libgcc-file-name),
# which the kernel links.
baremetal=$("$bin/clang" -print-resource-dir)/lib/c33-unknown-unknown-elf
mkdir -p "$baremetal"
cp "$out/libclang_rt.builtins-c33.a" "$baremetal/libclang_rt.builtins.a"

echo "==> libgrifo"
rm -f "$out"/grifo/*.o
for s in "$root"/samo-lib/grifo/stubs/*.s; do
	"$bin/llvm-mc" -triple=c33-unknown-elf -filetype=obj "$s" \
		-o "$out/grifo/$(basename "${s%.s}").o"
done
rm -f "$out/libgrifo.a"
"$bin/llvm-ar" rcs "$out/libgrifo.a" "$out"/grifo/*.o

echo "==> mini-libc"
libc=$root/samo-lib/mini-libc
# The objects mini-libc's own Makefile builds.
objs=$(sed -n 's/^[[:space:]]*\(src\/[^[:space:]]*\)\.o[[:space:]\\]*$/\1.c/p' \
	"$libc/Makefile")
rm -f "$out"/mini-libc/*.o
CFLAGS="-O2 -Wall -fgnu89-inline -fno-builtin -I$libc -I$libc/include"
compile_all "$libc" "$out/mini-libc" $objs
rm -f "$out/libc.a"
"$bin/llvm-ar" rcs "$out/libc.a" "$out"/mini-libc/*.o

sysroot=${SYSROOT:-$work/musl-sysroot/sysroot}
if [ -d "$sysroot" ]; then
	echo "==> compiler-rt for c33-unknown-linux-musl"
	rtdir=$("$bin/clang" -print-resource-dir)/lib/c33-unknown-linux-musl
	mkdir -p "$rtdir" "$out/linux-builtins"
	rm -f "$out"/linux-builtins/*.o
	CFLAGS="--sysroot=$sysroot -O2 -fno-builtin -fomit-frame-pointer -w"
	target=--target=c33-unknown-linux-musl
	compile_all "$builtins" "$out/linux-builtins" $sources
	rm -f "$rtdir/libclang_rt.builtins.a"
	"$bin/llvm-ar" rcs "$rtdir/libclang_rt.builtins.a" "$out"/linux-builtins/*.o
	for c in crtbegin crtend; do
		"$bin/clang" --target=c33-unknown-linux-musl --sysroot="$sysroot" \
			-O2 -std=c11 -DCRT_HAS_INITFINI_ARRAY \
			-fno-lto -c "$builtins/$c.c" -o "$rtdir/clang_rt.$c.o"
	done
	printf '%-28s %3d objects\n' "linux builtins" \
		"$("$bin/llvm-ar" t "$rtdir/libclang_rt.builtins.a" | wc -l)"
fi

for a in libclang_rt.builtins-c33.a libgrifo.a libc.a; do
	printf '%-28s %3d objects\n' "$a" "$("$bin/llvm-ar" t "$out/$a" | wc -l)"
done
