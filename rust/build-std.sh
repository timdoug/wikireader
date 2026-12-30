#!/bin/sh
# Install the c33-unknown-linux-musl target in the "c33" toolchain: the
# standard library, built with rustc_codegen_gcc, in
# lib/rustlib/c33-unknown-linux-musl/lib, and beside the host's libraries the
# backend the target names (codegen-backends/librustc_codegen_gcc.dylib) and
# the libgccjit it loads for the target
# (codegen-backends/lib/c33-unknown-linux-musl/libgccjit.so).  Then
#
#     cargo +c33 build --target c33-unknown-linux-musl
#
# builds a program for C33 Linux with neither -Zbuild-std nor
# -Zcodegen-backend.
#
#   WR_RUST_BACKEND=llvm ./build-std.sh   (after build-rustc-llvm.sh)
#   WR_RUST_BACKEND=llvm-mmu ./build-std.sh   (the same, for the MMU system)
#   ./build-std.sh      (after build-rustc.sh, which replaces work/toolchain,
#                        the backend's build and
#                        C33_TARGET=c33-linux-musl ./build-gccjit.sh)
set -e

HERE=$(cd "$(dirname "$0")" && pwd)
export RUSTUP_HOME="${HERE}/work/rustup"
export CARGO_HOME="${HERE}/work/cargo"
export PATH="${CARGO_HOME}/bin:${HERE}/../host-tools/toolchain-c33/work/install/bin:${PATH}"

case ${WR_RUST_BACKEND:-gcc} in
gcc)
	TOOLCHAIN=c33
	TARGET=c33-unknown-linux-musl
	TC="${HERE}/work/toolchain"
	HOST=$("${TC}/bin/rustc" -vV | sed -n 's/^host: //p')
	BACKENDS="${TC}/lib/rustlib/${HOST}/codegen-backends"
	mkdir -p "${BACKENDS}/lib/${TARGET}"
	cp "${HERE}/work/rustc_codegen_gcc/target/release/librustc_codegen_gcc.dylib" "${BACKENDS}/"
	cp "${HERE}/work/install-c33-linux-musl/lib/libgccjit.so" "${BACKENDS}/lib/${TARGET}/"
	set --
	;;
llvm|llvm-mmu)
	TOOLCHAIN=c33-llvm
	TARGET=c33-unknown-linux-musl-llvm
	[ "$WR_RUST_BACKEND" = llvm ] || TARGET=c33mmu-unknown-linux-musl
	TC=$(rustc "+${TOOLCHAIN}" --print sysroot)
	. "${HERE}/llvm-linux-env.sh"
	# The prebuilt libraries of Rust hold bitcode too, which -Clto reads.
	LLVM_RUSTFLAGS="$LLVM_RUSTFLAGS -Cembed-bitcode=yes"
	# Use the same per-crate panic strategy as Rust's prebuilt sysroot.
	set -- -Zbuild-std-features=backtrace,panic-unwind,system-llvm-libunwind \
		-Zprofile-rustflags --config 'profile.release.package.panic_abort.rustflags=["-Cpanic=abort"]'
	;;
*)
	echo "WR_RUST_BACKEND must be gcc, llvm or llvm-mmu" >&2
	exit 1
	;;
esac

# A program that uses std, so that cargo builds all of it: its dependencies
# are the target's library.  The sysroot's crates are unstable unless marked
# (-Zforce-unstable-if-unmarked), so a program's own `libc` is never
# confused with std's.
CRATE="${HERE}/work/std-${TARGET}"
# Cargo cannot tell the outputs of two builds of this rustc apart, since the
# version string is the same, so std is always built anew, without the
# installed one, which rustc would find in the toolchain.
LIB="${TC}/lib/rustlib/${TARGET}/lib"
rm -rf "${CRATE}" "${LIB}"
mkdir -p "${CRATE}/src"
cat > "${CRATE}/Cargo.toml" <<EOF
[package]
name = "std-${TARGET}"
version = "0.0.0"
edition = "2024"
EOF
echo 'fn main() { println!("std"); }' > "${CRATE}/src/main.rs"
cd "${CRATE}"
RUSTFLAGS="${LLVM_RUSTFLAGS:-} -Zforce-unstable-if-unmarked" \
	cargo "+${TOOLCHAIN}" build --release --target "${TARGET}" \
	-Zbuild-std=std,panic_abort,panic_unwind,proc_macro,test \
	--message-format=json-render-diagnostics "$@" > artifacts.jsonl

# Install the current rlibs and their metadata from Cargo's artifact list.
# The build directory can also contain libraries from earlier configurations.
mkdir -p "$(dirname "$LIB")"
INSTALL=$(mktemp -d "${LIB}.XXXXXX")
trap 'rm -rf "$INSTALL"' EXIT
python3 - "${CRATE}/target/${TARGET}/release" "$INSTALL" <<'PY'
import json
from pathlib import Path
from shutil import copyfile
import sys

target_dir, install_dir = map(Path, sys.argv[1:])
with open("artifacts.jsonl") as artifacts:
    for line in artifacts:
        message = json.loads(line)
        if message["reason"] == "compiler-artifact":
            for artifact in map(Path, message["filenames"]):
                if artifact.suffix in (".rlib", ".rmeta") and target_dir in artifact.parents:
                    copyfile(artifact, install_dir / artifact.name)
if not list(install_dir.glob("libstd-*.rlib")):
    raise SystemExit("Cargo did not report the target's standard library")
PY
mv "$INSTALL" "$LIB"
ls "${LIB}"
