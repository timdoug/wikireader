#!/bin/sh
# Run the shell's test suites under qemu-c33 in the wr-linux VM.
#
#   ./test.sh VARIANT smoke
#   ./test.sh VARIANT long       functions with megabytes of machine code
#   ./test.sh VARIANT jit-test [jit_test.py arguments...]
#   ./test.sh VARIANT jstests [jstests.py arguments...]
#
# binfmt_misc runs the C33 programs (host-tools/qemu-c33/binfmt.sh).
set -eu

here=$(cd "$(dirname "$0")" && pwd)
if [ "$(uname)" = Darwin ]; then
	exec limactl shell --workdir "$here" wr-linux ./test.sh "$@"
fi
variant=$1
suite=$2
shift 2
export QEMU_LD_PREFIX="$here/../host-tools/toolchain-c33/work/llvm-sysroot-mmu"
# The default buffer for translated code is small for a function with megabytes
# of machine code: each pass over it translates it again.
export QEMU_TB_SIZE=${QEMU_TB_SIZE:-256}
js=$here/work/obj-$variant/dist/bin/js
src=$here/work/src/js/src
jobs=${JOBS:-6}
case $suite in
smoke) exec "$js" "$here/tests/smoke.js" ;;
long) exec "$js" "$here/tests/long.js" ;;
jit-test)
	exec python3 "$src/jit-test/jit_test.py" -j"$jobs" --no-progress \
		--timeout="${TIMEOUT:-300}" "$js" "$@"
	;;
jstests)
	exec python3 "$src/tests/jstests.py" -j"$jobs" --no-progress \
		--timeout="${TIMEOUT:-300}" "$js" "$@"
	;;
*)
	echo "unknown suite: $suite" >&2
	exit 1
	;;
esac
