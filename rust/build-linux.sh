#!/bin/sh
# Build a Rust program for C33 Linux (std, musl, FDPIC).
#
#   ./build-linux.sh [crate-dir]      (default: stdhello)
#
# Needs the "c33" toolchain with the target installed (build-std.sh, which
# also puts the backend and libgccjit in it) and the toolchain's
# c33-linux-musl GCC, which links.  The program lands in the crate as
# NAME.bin. WR_RUST_BACKEND=llvm uses the c33-llvm toolchain and writes
# NAME-llvm.bin; WR_RUST_BACKEND=llvm-mmu does the same for the ELF
# system of the extended core (kv260/) and writes NAME-mmu.bin. RUSTFLAGS
# are passed on. With LLVM, C sources in c/ and linux/ of the crate are
# linked in.
set -e

HERE=$(cd "$(dirname "$0")" && pwd)
ROOT="${HERE}/.."
CRATE=$(cd "${1:-${HERE}/stdhello}" && pwd)
NAME=$(basename "${CRATE}")
TCBIN="${ROOT}/host-tools/toolchain-c33/work/install/bin"

export RUSTUP_HOME="${HERE}/work/rustup"
export CARGO_HOME="${HERE}/work/cargo"
export PATH="${CARGO_HOME}/bin:${TCBIN}:${PATH}"

cd "${CRATE}"
case ${WR_RUST_BACKEND:-gcc} in
gcc)
	TOOLCHAIN=c33
	TARGET=c33-unknown-linux-musl
	READELF=c33-linux-musl-readelf
	BINARY=${NAME}.bin
	set --
	;;
llvm|llvm-mmu)
	TOOLCHAIN=c33-llvm
	TARGET=c33-unknown-linux-musl-llvm
	BINARY=${NAME}-llvm.bin
	if [ "$WR_RUST_BACKEND" = llvm-mmu ]; then
		TARGET=c33mmu-unknown-linux-musl
		BINARY=${NAME}-mmu.bin
	fi
	. "${HERE}/llvm-linux-env.sh"
	export RUSTFLAGS="${RUSTFLAGS:-} $LLVM_RUSTFLAGS"
	READELF=$LLVM_BIN/llvm-readelf
	COBJ=$CRATE/target/$TARGET/c
	mkdir -p "$COBJ"
	for c in c/*.c linux/*.c; do
		[ -e "$c" ] || continue
		o=$COBJ/$(basename "$c" .c).o
		"$LLVM_BIN/clang" --target="${TARGET%-llvm}" --sysroot="$LLVM_SYSROOT" \
			-O2 -Wall -Ilinux -c "$c" -o "$o"
		RUSTFLAGS="$RUSTFLAGS -Clink-arg=$o"
	done
	# A no_std crate does not name the C library itself.
	[ ! -d linux ] ||
		RUSTFLAGS="$RUSTFLAGS -Lnative=$LLVM_SYSROOT/usr/lib -lstatic:-bundle=c"
	set -- --target "$TARGET" --config 'unstable.build-std-features=["system-llvm-libunwind"]'
	;;
*)
	echo "WR_RUST_BACKEND must be gcc, llvm or llvm-mmu" >&2
	exit 1
	;;
esac

cargo "+${TOOLCHAIN}" build --release "$@"
cp "target/$TARGET/release/${NAME}" "$BINARY"
"$READELF" -h -l "$BINARY" | grep -E 'Type|Flags|LOAD|GNU_STACK'
echo "==> ${CRATE}/$BINARY"
