#!/bin/sh
# Build a program with no C library as a static FDPIC ELF: its own entry
# point and syscall veneers in START.S, the rest in C.  The entry relocates
# the program with self-reloc.c, as musl's crt1 does.
#
#   build-freestanding.sh CC OUTPUT START.S C_FILE [CFLAGS...]
#
# CC is the Linux compiler, e.g. .../bin/c33-linux-musl-gcc or
# c33-linux-musl-clang; the program links the compiler's own runtime.
set -eu

if [ "$#" -lt 4 ]; then
	echo "usage: $0 CC OUTPUT START.S C_FILE [CFLAGS...]" >&2
	exit 2
fi

cc=$1
out=$2
start=$3
source=$4
shift 4

"$cc" -Os -ffreestanding -fno-builtin -fno-stack-protector \
	-fno-unwind-tables -fno-asynchronous-unwind-tables \
	-ffunction-sections -fdata-sections "$@" \
	-static -nostdlib -s -Wl,--gc-sections -o "$out" "$start" "$source" \
	"$(dirname "$0")/self-reloc.c" "$("$cc" -print-libgcc-file-name)"
