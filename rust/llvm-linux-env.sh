# Shared SDK settings for the LLVM builds of Rust's Linux std and applications.
# Sourced by build-std.sh and build-linux.sh with HERE set to rust/.
LLVM_WORK=$HERE/../host-tools/toolchain-c33/work
LLVM_BIN=${WR_RUST_LLVM_BIN:-$LLVM_WORK/llvm-build/bin}
LLVM_SYSROOT=${WR_RUST_LLVM_SYSROOT:-$LLVM_WORK/llvm-sysroot}
if [ ! -x "$LLVM_BIN/clang" ] || [ ! -f "$LLVM_SYSROOT/usr/lib/libunwind.a" ]; then
	echo "Set WR_RUST_LLVM_BIN and WR_RUST_LLVM_SYSROOT to the C33 LLVM and musl SDK with libunwind" >&2
	exit 1
fi

export CARGO_TARGET_C33_UNKNOWN_LINUX_MUSL_LLVM_LINKER="$LLVM_BIN/clang"
LLVM_RUSTFLAGS="-Clink-arg=--sysroot=$LLVM_SYSROOT"
