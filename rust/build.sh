#!/bin/sh
# Build a Rust Grifo application with the C33 GCC or LLVM backend.
#
#   ./build.sh [crate-dir]      (default: hello)
#
# Needs the "c33" toolchain from build-rustc.sh, the backend built against
# it in work/rustc_codegen_gcc, and work/install/lib/libgccjit.so from
# build-gccjit.sh.  The application is linked as the C ones are
# (samo-lib/grifo/Mk/application-pre.mk): application.lds, libgrifo,
# mini-libc and the compiler's builtins, and lands in the crate as NAME.app.
# WR_RUST_BACKEND=llvm uses the c33-llvm toolchain and writes NAME-llvm.app.
# C sources in the crate's c/ use the same backend as the Rust code.
set -e

HERE=$(cd "$(dirname "$0")" && pwd)
ROOT="${HERE}/.."
CRATE=$(cd "${1:-${HERE}/hello}" && pwd)
NAME=$(basename "${CRATE}")
TCBIN="${ROOT}/host-tools/toolchain-c33/work/install/bin"
CG="${HERE}/work/rustc_codegen_gcc"

export RUSTUP_HOME="${HERE}/work/rustup"
export CARGO_HOME="${HERE}/work/cargo"
export PATH="${CARGO_HOME}/bin:${TCBIN}:${PATH}"

GRIFO="${ROOT}/samo-lib/grifo"

case ${WR_RUST_BACKEND:-gcc} in
gcc)
	TOOLCHAIN=c33
	TARGET_DIR=c33-epson-none
	export CG_GCCJIT_LIBRARY_PATH="${HERE}/work/install/lib/libgccjit.so"
	CC=c33-epson-elf-gcc
	CFLAGS="-mc33pe -mno-long-calls"
	OBJDUMP=c33-epson-elf-objdump
	BUILTINS=$("$CC" -mc33pe -print-libgcc-file-name)
	GRIFO_LIB=$GRIFO/lib/libgrifo.a
	LIBC=$ROOT/samo-lib/mini-libc/lib/libc.a
	RUSTFLAGS="-Zcodegen-backend=${CG}/target/release/librustc_codegen_gcc.dylib"
	RUSTFLAGS="$RUSTFLAGS -Cllvm-args=-mc33pe -Cllvm-args=-mno-long-calls -Cllvm-args=-fno-pic"
	LDFLAGS=--no-warn-rwx-segments
	OUTPUT=$NAME
	set --
	;;
llvm)
	TOOLCHAIN=c33-llvm
	TARGET=c33-epson-none-llvm
	TARGET_DIR=$TARGET
	LLVM_WORK=$ROOT/host-tools/toolchain-c33/work
	LLVM_BIN=${WR_RUST_LLVM_BIN:-$LLVM_WORK/llvm-build/bin}
	CC=$LLVM_BIN/clang
	CFLAGS="--target=c33-unknown-elf"
	OBJDUMP=$LLVM_BIN/llvm-objdump
	BUILTINS=$("$CC" $CFLAGS -print-libgcc-file-name)
	GRIFO_LIB=$LLVM_WORK/llvm-runtimes/libgrifo.a
	LIBC=$LLVM_WORK/llvm-runtimes/libc.a
	RUSTFLAGS="-Clinker=$LLVM_BIN/ld.lld"
	LDFLAGS="-m c33elf"
	OUTPUT=$NAME-llvm
	set -- --target "$TARGET"
	;;
*)
	echo "WR_RUST_BACKEND must be gcc or llvm" >&2
	exit 1
	;;
esac

# The crate's C, with the C applications' flags (samo-lib/Mk/rules.mk).
COBJ="${CRATE}/target/$TARGET_DIR/c"
mkdir -p "${COBJ}"
COBJS=
for c in "${CRATE}"/c/*.c; do
	[ -e "${c}" ] || continue
	o="${COBJ}/$(basename "${c}" .c).o"
	"$CC" $CFLAGS -O2 -fno-builtin -ffreestanding \
		-Wall -Werror -I"${GRIFO}/include" -I"${ROOT}/samo-lib/mini-libc/include" -c "${c}" -o "${o}"
	COBJS="${COBJS} ${o}"
done

for a in -static --strip-all -N $LDFLAGS \
	 -T "${GRIFO}/lds/application.lds" -Map "${CRATE}/${OUTPUT}.map" ${COBJS} \
	 "$GRIFO_LIB" "$LIBC" "$BUILTINS"; do
	RUSTFLAGS="${RUSTFLAGS} -Clink-arg=${a}"
done
export RUSTFLAGS

cd "${CRATE}"
cargo "+$TOOLCHAIN" build --release "$@"
cp "target/$TARGET_DIR/release/$NAME" "${OUTPUT}.app"
"$OBJDUMP" -D "${OUTPUT}.app" > "${OUTPUT}.dump"
echo "==> ${CRATE}/${OUTPUT}.app"
