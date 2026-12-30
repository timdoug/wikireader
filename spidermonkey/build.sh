#!/bin/sh
# Cross-build the SpiderMonkey shell for the extended core
# (c33mmu-unknown-linux-musl) on macOS.
#
#   ./build.sh [interp|pbl|jit|jit-debug] [configure options...]
#
# interp  the C++ interpreter alone
# pbl     the portable baseline interpreter as well
# jit     the baseline interpreter, compiler and inline caches, and native
#         code for regular expressions
# jit-debug  the same with the SpiderMonkey assertions
#
# The shell is work/obj-VARIANT/dist/bin/js. Needs work/src (fetch.sh), the
# clang and lld of host-tools/toolchain-c33/llvm/build.sh, the sysroot
# work/llvm-sysroot-mmu and the c33-llvm Rust toolchain with the
# c33mmu-unknown-linux-musl target (rust/README.md).
set -eu

here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/.." && pwd)
variant=${1:-interp}
[ $# -eq 0 ] || shift
extra=$#
debug="--disable-debug --disable-debug-symbols"
case $variant in
interp) ;;
pbl) set -- --enable-portable-baseline-interp --enable-portable-baseline-interp-force "$@" ;;
jit) set -- --enable-jit "$@" ;;
jit-debug)
	set -- --enable-jit "$@"
	debug=--enable-debug
	export MOZ_DEBUG_FLAGS=-g1
	;;
*)
	echo "usage: $0 [interp|pbl|jit|jit-debug] [configure options...]" >&2
	exit 1
	;;
esac

tc=$root/host-tools/toolchain-c33/work
llvm=$tc/llvm-build/bin
sysroot=${SYSROOT:-$tc/llvm-sysroot-mmu}
triple=c33mmu-unknown-linux-musl
obj=$here/work/obj-$variant

export RUSTUP_HOME="$root/rust/work/rustup"
export CARGO_HOME="$root/rust/work/cargo"
export RUSTUP_TOOLCHAIN=c33-llvm
export PATH="$CARGO_HOME/bin:$PATH"
export CARGO_TARGET_C33MMU_UNKNOWN_LINUX_MUSL_LINKER="$llvm/clang"
export MOZCONFIG=/dev/null
export CC="$llvm/clang --target=$triple --sysroot=$sysroot"
export CXX="$llvm/clang++ --target=$triple --sysroot=$sysroot"
export AR="$llvm/llvm-ar" RANLIB="$llvm/llvm-ranlib" NM="$llvm/llvm-nm"
export READELF="$llvm/llvm-readelf" OBJCOPY="$llvm/llvm-objcopy"
export STRIP="$llvm/llvm-strip"
export CBINDGEN="$here/work/tools/bin/cbindgen"
export HOST_CC="$(xcrun -f clang)" HOST_CXX="$(xcrun -f clang++)"

if [ ! -x "$CBINDGEN" ]; then
	RUSTUP_TOOLCHAIN=nightly-2026-12-07-aarch64-apple-darwin CARGO_TARGET_DIR="$here/work/tools-build" \
		nice -n 19 cargo install --locked --root "$here/work/tools" \
		-j"${JOBS:-2}" cbindgen --version 0.29.4
fi
mkdir -p "$obj"
cd "$obj"
if [ ! -f config.status ] || [ "$extra" -gt 0 ] || [ "${RECONFIGURE:-}" ]; then
	nice -n 19 sh "$here/work/src/js/src/configure" --target=$triple \
		--enable-linker=lld --enable-optimize $debug --disable-tests --disable-bootstrap \
		--without-system-zlib --disable-jemalloc "$@"
elif [ -n "$(find "$here/work/src/js/src" -name moz.build -newer backend.mk | head -1)" ]; then
	# The make rules are generated from the moz.build files.
	nice -n 19 ./config.status
fi
nice -n 19 make -j"${JOBS:-2}"
"$llvm/llvm-readelf" -hl dist/bin/js | grep -E 'Type|Flags|LOAD|INTERP'
