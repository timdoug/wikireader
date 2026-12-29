#!/bin/sh
# Cross-build the Linux C++ runtimes after musl and compiler-rt. The
# headers and libraries go into the same sysroot used to build them.
# C33_LINUX_TRIPLE is the target, c33-unknown-linux-musl by default or
# c33mmu-unknown-linux-musl.
set -eu

work=$(cd "$1" && pwd)
bin=${LLVM_BIN:-$work/llvm-build/bin}
sysroot=${SYSROOT:?set SYSROOT to the installed C33 musl sysroot}
triple=${C33_LINUX_TRIPLE:-c33-unknown-linux-musl}
build=$work/cxx-runtimes-${triple%%-*}

cmake -G Ninja -S "$work/llvm-src/runtimes" -B "$build" \
	-DCMAKE_BUILD_TYPE=MinSizeRel -DCMAKE_SYSTEM_NAME=Linux \
	-DCMAKE_SYSTEM_PROCESSOR="${triple%%-*}" -DCMAKE_SYSROOT="$sysroot" \
	-DCMAKE_INSTALL_PREFIX="$sysroot/usr" -DCMAKE_INSTALL_LIBDIR=lib \
	-DCMAKE_C_COMPILER="$bin/clang" -DCMAKE_CXX_COMPILER="$bin/clang++" \
	-DCMAKE_ASM_COMPILER="$bin/clang" \
	-DCMAKE_C_COMPILER_TARGET="$triple" \
	-DCMAKE_CXX_COMPILER_TARGET="$triple" \
	-DCMAKE_ASM_COMPILER_TARGET="$triple" \
	-DCMAKE_AR="$bin/llvm-ar" -DCMAKE_NM="$bin/llvm-nm" \
	-DCMAKE_RANLIB="$bin/llvm-ranlib" -DCMAKE_STRIP="$bin/llvm-strip" \
	-DCMAKE_CXX_FLAGS=-nostdlib++ \
	-DLLVM_ENABLE_RUNTIMES='libunwind;libcxxabi;libcxx' \
	-DLLVM_INCLUDE_TESTS=OFF -DLLVM_INCLUDE_BENCHMARKS=OFF \
	-DLIBUNWIND_USE_COMPILER_RT=ON -DLIBCXXABI_USE_COMPILER_RT=ON \
	-DLIBCXX_USE_COMPILER_RT=ON -DLIBCXX_HAS_MUSL_LIBC=ON \
	-DLIBCXX_ENABLE_ABI_LINKER_SCRIPT=OFF \
	-DLIBCXX_ENABLE_EXPERIMENTAL_LIBRARY=OFF
cmake --build "$build" --parallel "${JOBS:-4}"
cmake --install "$build"
