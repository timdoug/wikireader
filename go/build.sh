#!/bin/bash
# Build gccgo and libgo in the wr-linux VM, beside its C and C++ toolchain.
set -euo pipefail

here=$(cd "$(dirname "$0")" && pwd)
work=${WR_LINUX_WORK:-$HOME/wr-linux}/toolchain
prefix=$work/install
source=$work/gcc-16.2.0
base=$source/build-c33-linux-musl
build=$source/build-c33-linux-musl-go
jobs=${JOBS:-3}

if [[ ! -f $base/.c33-configure-args ]]; then
	echo "Run linux/toolchain.sh final in the wr-linux VM first" >&2
	exit 1
fi

for patch in "$here"/patches/*.patch; do
	if ! git -C "$source" apply --reverse --check "$patch" 2>/dev/null; then
		git -C "$source" apply "$patch"
	fi
done

if [[ ! -d $build ]]; then
	cp -a --reflink=auto "$base" "$build"
fi

export PATH="$prefix/bin:$PATH"
read -r -a config < "$base/.c33-configure-args"
for i in "${!config[@]}"; do
	if [[ ${config[i]} == --enable-languages=* ]]; then
		config[i]=--enable-languages=c,c++,go
	fi
done
config+=(--without-libffi)

cd "$build"
if [[ $(cat .wr-go-configure-args 2>/dev/null || true) != "${config[*]}" ]]; then
	"$source/configure" "${config[@]}"
	# Regenerate the GCC makefile for the Go frontend and retain its objects.
	rm -f gcc/Makefile
	printf '%s\n' "${config[*]}" > .wr-go-configure-args
fi

nice -n 15 make -j"$jobs" all-gcc
if [[ ${1:-} != compiler ]]; then
	flags='-O2 -g -mlong-calls -ffunction-sections -fdata-sections'
	if [[ -f c33-linux-musl/libgo/Makefile && $(cat .wr-go-runtime-flags 2>/dev/null || true) != "$flags" ]]; then
		make -C c33-linux-musl/libgo clean
	fi
	printf '%s\n' "$flags" > .wr-go-runtime-flags
	# Reuse the C/C++ runtimes from the copied build and leave libffi disabled.
	nice -n 15 make -j"$jobs" -o configure-target-libffi -o all-target-libffi \
		-o configure-target-libgcc -o all-target-libgcc \
		-o configure-target-libatomic -o all-target-libatomic \
		-o configure-target-libstdc++-v3 -o all-target-libstdc++-v3 \
		CFLAGS_FOR_TARGET="$flags" GOCFLAGS_FOR_TARGET="$flags" \
		LDFLAGS_FOR_TARGET=-static all-target-libgo
fi
