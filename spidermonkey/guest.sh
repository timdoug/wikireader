#!/bin/sh
# Run commands with a built shell on the MMU kernel in wremu-kv260.
#
#   ./guest.sh VARIANT COMMAND...      js is on PATH, tests/ is /root/tests
#
# WR_KV260 is the directory of vmlinux, linux.img and kv260.dtb.
set -eu
here=$(cd "$(dirname "$0")" && pwd)
root=$here/..
tc=$root/host-tools/toolchain-c33/work
lib=$tc/llvm-sysroot-mmu
dir=${WR_KV260:-$root/linux/artifacts/kv260-mmu/quad-160-vector}
variant=$1
shift
"$tc/llvm-build/bin/llvm-strip" -o "$here/work/js-$variant" \
	"$here/work/obj-$variant/dist/bin/js"
exec python3 "$root/kv260/tools/guest-run.py" --disk "$dir/linux.img" \
	--kernel "$dir/vmlinux" --dtb "$dir/kv260.dtb" --grow 128 --ram 512 \
	--core-time --fast-poweroff --timeout "${TIMEOUT:-300}" \
	--install "$here/work/js-$variant:/usr/bin/js" \
	--install "$here/tests:/root/tests" \
	--install "$lib/usr/lib/libc++.so.1:/usr/lib/libc++.so.1" \
	--install "$lib/usr/lib/libc++abi.so.1:/usr/lib/libc++abi.so.1" \
	--install "$lib/usr/lib/libunwind.so.1:/usr/lib/libunwind.so.1" \
	--install "$lib/lib/libclang_rt.atomic.so:/usr/lib/libclang_rt.atomic.so" \
	"$@"
