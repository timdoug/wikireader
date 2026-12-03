#!/bin/sh
# Build rustc against the C33 LLVM from host-tools/toolchain-c33/llvm/build.sh.
# Run fetch.sh first. The c33-llvm toolchain uses its own bootstrap build directory.
set -eu

here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
work=$here/work
source=$work/rust
build=$work/build-llvm
llvm_bin=${WR_RUST_LLVM_BIN:-$here/../host-tools/toolchain-c33/work/llvm-build/bin}
llvm_bin=$(cd "$llvm_bin" && pwd)

if [ ! -x "$llvm_bin/llvm-config" ] ||
   ! "$llvm_bin/llvm-config" --targets-built | grep -qw C33; then
	echo "llvm-config must come from an LLVM build with C33 enabled" >&2
	exit 1
fi

export RUSTUP_HOME=$work/rustup CARGO_HOME=$work/cargo
nightly=$(sed -n 's/^channel = "\(.*\)"/\1/p' "$work/rustc_codegen_gcc/rust-toolchain.toml")
host=$("$CARGO_HOME/bin/rustc" "+$nightly" -vV | sed -n 's/^host: //p')
config=$work/bootstrap-llvm.toml
cat >"$config" <<EOF
change-id = "ignore"

[llvm]
download-ci-llvm = false

[build]
build-dir = "$build"
jobs = 3
docs = false
extended = false

[rust]
channel = "nightly"
debug = false
debug-assertions = false
incremental = false
download-rustc = false
llvm-tools = false

[target.$host]
llvm-config = "$llvm_bin/llvm-config"
EOF

cd "$source"
nice -n 15 ./x build --config "$config" --stage 1 library ${JOBS:+-j "$JOBS"}

toolchain=$build/$host/stage1
ln -sf "$RUSTUP_HOME/toolchains/$nightly-$host/bin/cargo" "$toolchain/bin/cargo"
mkdir -p "$toolchain/lib/rustlib/$host/bin"
ln -sf "$llvm_bin/llvm-objcopy" "$toolchain/lib/rustlib/$host/bin/rust-objcopy"
mkdir -p "$toolchain/lib/rustlib/src"
ln -sfn "$source" "$toolchain/lib/rustlib/src/rust"
ln -sfn "$work/libc" "$toolchain/lib/rustlib/src/libc"
"$CARGO_HOME/bin/rustup" toolchain link c33-llvm "$toolchain"
"$CARGO_HOME/bin/rustc" +c33-llvm -vV
