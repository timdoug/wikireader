#!/bin/sh
# Build the example, or a directory containing one Go main package, in wr-linux.
set -eu

here=$(cd "$(dirname "$0")" && pwd)
work=${WR_LINUX_WORK:-$HOME/wr-linux}/toolchain
build=$work/gcc-16.2.0/build-c33-linux-musl-go
runtime=$build/c33-linux-musl/libgo
package=$(cd "${1:-$here/hello}" && pwd)
output=$here/work/$(basename "$package").bin

export PATH="$work/install/bin:$PATH"
mkdir -p "$here/work"
"$build/gcc/gccgo" -B"$build/gcc/" -I"$runtime" -L"$runtime" -L"$runtime/.libs" \
	-O2 -mlong-calls -ffunction-sections -fdata-sections -static \
	-Wl,--gc-sections -Wl,-s "$package"/*.go -o "$output"
c33-linux-musl-readelf -h "$output" | sed -n '/Machine:/p; /Flags:/p'
echo "==> $output"
