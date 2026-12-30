#!/bin/sh
# Build mmutest for Linux on the extended core: mmutest-mmu.bin, a static PIE,
# mmutest-shared-mmu.bin, dynamically linked, and libplugin-mmu.bin, the
# shared library that the second one loads.
set -eu

HERE=$(cd "$(dirname "$0")/.." && pwd)
CRATE=$HERE/mmutest
TARGET=c33mmu-unknown-linux-musl
export WR_RUST_BACKEND=llvm-mmu

RUSTFLAGS=-Ctarget-feature=-crt-static "$HERE/build-linux.sh" "$CRATE"
mv "$CRATE/mmutest-mmu.bin" "$CRATE/mmutest-shared-mmu.bin"

. "$HERE/llvm-linux-env.sh"
(cd "$CRATE" &&
	RUSTUP_HOME=$HERE/work/rustup CARGO_HOME=$HERE/work/cargo \
	RUSTFLAGS="-Ctarget-feature=-crt-static $LLVM_RUSTFLAGS" \
	"$HERE/work/cargo/bin/cargo" +c33-llvm build --release -p plugin)
cp "$CRATE/target/$TARGET/release/libplugin.so" "$CRATE/libplugin-mmu.bin"

"$HERE/build-linux.sh" "$CRATE"
