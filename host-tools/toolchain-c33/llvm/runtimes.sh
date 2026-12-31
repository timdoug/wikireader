#!/bin/sh
# Build the runtimes with the C33 LLVM toolchain, no GNU tool:
#
#   runtimes.sh [WORK]
#
#   compiler-rt's builtins   by compiler-rt's own CMake, for c33-unknown-elf,
#                            in clang's resource directory
#   samo-lib/grifo/stubs     libgrifo.a, Grifo's system calls
#   samo-lib/mini-libc       libc.a
#
# libgrifo and libc go to WORK/llvm-runtimes (WORK defaults to ../work).
# The toolchain is $LLVM_BIN, by default WORK/llvm-build/bin (build.sh); an
# installed toolchain takes compiler-rt into its own resource directory.
#
# With a C33 Linux sysroot in $SYSROOT (default WORK/musl-sysroot/sysroot),
# compiler-rt also builds for c33-unknown-linux-musl: the builtins,
# crtbegin/crtend and the shared atomics library, libclang_rt.atomic.so.
# C33_LINUX_TRIPLE=c33mmu-unknown-linux-musl selects the extended core
# and also builds the absolute-address builtins for its MMU kernel.
set -eu

here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../../.." && pwd)
work=$(cd "${1:-$here/../work}" && pwd)
bin=${LLVM_BIN:-$work/llvm-build/bin}
src=$work/llvm-project-23.1.8
[ -d "$src" ] || src=$work/llvm-src
out=$work/llvm-runtimes
target=--target=c33-unknown-elf
jobs=${JOBS:-4}
resource=$("$bin/clang" -print-resource-dir)
linux_triple=${C33_LINUX_TRIPLE:-c33-unknown-linux-musl}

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

# compiler-rt's builtins directory, a standalone CMake project, built for
# TRIPLE into BUILD and installed in clang's resource directory, under
# lib/TRIPLE, where the driver looks for it. Test programs are compiled,
# not linked: the libraries they would link are the ones being built.
compiler_rt() {
	triple=$1 build=$2
	shift 2
	rm -rf "$build"
	cmake -G Ninja -S "$src/compiler-rt/lib/builtins" -B "$build" \
		-DCMAKE_BUILD_TYPE=Release \
		-DCMAKE_C_COMPILER="$bin/clang" -DCMAKE_CXX_COMPILER="$bin/clang++" \
		-DCMAKE_ASM_COMPILER="$bin/clang" \
		-DCMAKE_C_COMPILER_TARGET="$triple" \
		-DCMAKE_CXX_COMPILER_TARGET="$triple" \
		-DCMAKE_ASM_COMPILER_TARGET="$triple" \
		-DCMAKE_AR="$bin/llvm-ar" -DCMAKE_NM="$bin/llvm-nm" \
		-DCMAKE_RANLIB="$bin/llvm-ranlib" \
		-DCMAKE_TRY_COMPILE_TARGET_TYPE=STATIC_LIBRARY \
		-DLLVM_CMAKE_DIR="$work/llvm-build/lib/cmake/llvm" \
		-DCOMPILER_RT_DEFAULT_TARGET_ONLY=ON \
		-DLLVM_ENABLE_PER_TARGET_RUNTIME_DIR=ON \
		-DCOMPILER_RT_INSTALL_PATH="$resource" "$@" >"$build.log"
	ninja -C "$build" -j"$jobs" install >>"$build.log"
}

# Everything for the bare-metal C33.
bare_metal() {
mkdir -p "$out/grifo" "$out/mini-libc"

echo "==> compiler-rt for c33-unknown-elf"
compiler_rt c33-unknown-elf "$work/compiler-rt-elf" \
	-DCMAKE_SYSTEM_NAME=Generic -DCOMPILER_RT_BAREMETAL_BUILD=ON \
	-DCOMPILER_RT_BUILTINS_ENABLE_PIC=OFF -DCOMPILER_RT_BUILD_CRT=OFF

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

for a in libgrifo.a libc.a; do
	printf '%-28s %3d objects\n' "$a" "$("$bin/llvm-ar" t "$out/$a" | wc -l)"
done
}

case $linux_triple in
c33mmu-*)
	# The MMU kernel uses the absolute-address bare-metal ABI.
	echo "==> compiler-rt for c33mmu-unknown-elf"
	compiler_rt c33mmu-unknown-elf "$work/compiler-rt-c33mmu-elf" \
		-DCMAKE_SYSTEM_NAME=Generic -DCOMPILER_RT_BAREMETAL_BUILD=ON \
		-DCOMPILER_RT_BUILTINS_ENABLE_PIC=OFF -DCOMPILER_RT_BUILD_CRT=OFF \
		-DCMAKE_C_FLAGS="-Xclang -no-implicit-float -fno-vectorize -fno-slp-vectorize"
	;;
*) bare_metal ;;
esac

sysroot=${SYSROOT:-$work/musl-sysroot/sysroot}
if [ -d "$sysroot" ]; then
	echo "==> compiler-rt for $linux_triple"
	# The atomics wider than a word come from compiler-rt's atomic.c in a
	# shared library, libclang_rt.atomic.so, so that every module of a
	# process takes the same locks. It is linked without start files,
	# since atomic.c defines neither constructors nor destructors.
	compiler_rt "$linux_triple" "$work/compiler-rt-${linux_triple%%-*}-linux" \
		-DCMAKE_SYSTEM_NAME=Linux -DCMAKE_SYSROOT="$sysroot" \
		-DCOMPILER_RT_BUILD_STANDALONE_LIBATOMIC=ON \
		-DCOMPILER_RT_LIBATOMIC_LINK_FLAGS=-nostartfiles

	# The runtime of -fprofile-generate, for the extended core.
	case $linux_triple in
	c33mmu-*)
		echo "==> the profile runtime for $linux_triple"
		profile=$work/profile-c33mmu
		mkdir -p "$profile"
		rm -f "$profile"/*.o
		target="--target=$linux_triple --sysroot=$sysroot"
		CFLAGS="-O2 -fPIC -fvisibility=hidden -DCOMPILER_RT_HAS_ATOMICS=1
			-DCOMPILER_RT_HAS_FCNTL_LCK=1 -DCOMPILER_RT_HAS_UNAME=1
			-I$src/compiler-rt/include -I$src/compiler-rt/lib/profile"
		compile_all "$src/compiler-rt/lib/profile" "$profile" \
			$(cd "$src/compiler-rt/lib/profile" && ls InstrProfiling*.c InstrProfilingRuntime.cpp)
		rm -f "$resource/lib/$linux_triple/libclang_rt.profile.a"
		"$bin/llvm-ar" rcs "$resource/lib/$linux_triple/libclang_rt.profile.a" \
			"$profile"/*.o
		;;
	esac
fi
