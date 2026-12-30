#!/bin/sh
# Build the C33 LLVM toolchain -- clang, lld, llvm-mc, llvm-objdump and the
# binary tools -- from the llvm-project 23.1.8 tarball, files/ (the C33
# target and its clang and lld parts) and patches/ (its changes to
# upstream's files):
#
#   build.sh [WORK]
#
# WORK (default ../work) holds the tarball, the tree llvm-src and the build
# llvm-build; the tools are in WORK/llvm-build/bin.  Then runtimes.sh builds
# compiler-rt's builtins, libgrifo and mini-libc with them.
#
# llvm-src is a git checkout of the pristine tarball when it was made by
# hand for development: edit it, build, then update-port.py writes the
# changes back here.  This script keeps its .git.
set -eu

here=$(cd "$(dirname "$0")" && pwd)
mkdir -p "${1:-$here/../work}"
work=$(cd "${1:-$here/../work}" && pwd)
version=23.1.8
tarball=llvm-project-$version.src.tar.xz
src=$work/llvm-src
build=$work/llvm-build
jobs=${JOBS:-4}
# Links take the most memory: one at a time on a small machine.
link_jobs=${LINK_JOBS:-2}

"$here/../../fetch-verified.sh" \
	"https://github.com/llvm/llvm-project/releases/download/llvmorg-$version/$tarball" \
	"$work/$tarball" \
	3c29e3e3f31b01df916fabbbf3590bb1901e6e88f96daa1891f9722a33916433

PREPARE_SOURCE_MEMBERS="llvm clang lld compiler-rt runtimes libunwind libcxxabi libcxx cmake third-party libc" \
	"$here/../tools/prepare-source.sh" "$src" "$work/$tarball" \
	"$here/files" "$here/patches"

# The host's back end too, with the host as clang's default target: make
# LLVM= builds the kernel's own build programs (fixdep, kconfig) with this
# clang for the machine it runs on. The configure step runs every time, so
# that a changed option here reaches an existing build; -U drops an empty
# default triple cached by an earlier configure, and CMake then computes
# the host's.
mkdir -p "$build"
cmake -G Ninja -S "$src/llvm" -B "$build" \
	-ULLVM_DEFAULT_TARGET_TRIPLE \
	-DCMAKE_BUILD_TYPE=Release \
	-DLLVM_ENABLE_ASSERTIONS=ON \
	-DLLVM_ENABLE_PROJECTS='clang;lld' \
	-DLLVM_TARGETS_TO_BUILD=host \
	-DLLVM_EXPERIMENTAL_TARGETS_TO_BUILD=C33 \
	-DLLVM_PARALLEL_COMPILE_JOBS="$jobs" \
	-DLLVM_PARALLEL_LINK_JOBS="$link_jobs" \
	-DLLVM_INCLUDE_TESTS=OFF \
	-DLLVM_INCLUDE_BENCHMARKS=OFF \
	-DLLVM_INCLUDE_EXAMPLES=OFF \
	-DCLANG_INCLUDE_TESTS=OFF \
	-DLLVM_ENABLE_ZSTD=OFF \
	-DLLVM_ENABLE_ZLIB=OFF \
	-DLLVM_ENABLE_LIBXML2=OFF
ninja -C "$build" -j"$jobs" clang libclang lld llc llvm-config llvm-mc llvm-objdump llvm-ar \
	llvm-objcopy llvm-readelf llvm-nm llvm-ranlib llvm-strip llvm-size \
	llvm-strings llvm-symbolizer
