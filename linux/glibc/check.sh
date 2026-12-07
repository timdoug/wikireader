#!/bin/sh
# Run glibc's own testsuite for c33mmu-linux-gnu in the Linux VM, each test
# program under qemu-c33 (host-tools/qemu-c33):
#
#   check.sh [MAKE-ARGUMENT]...
#
# The arguments go to make in the build tree of linux/toolchain-gnu.sh,
# after "check" by default: subdirs=string limits the run to a directory,
# and "test t=string/test-strlen" runs one test. Results are in the build
# tree: tests.sum, and each test's .out and .test-result.
#
# Before it, host-tools/qemu-c33/build.sh builds qemu-c33 and binfmt.sh
# registers it; every C33 program runs through binfmt_misc. QEMU_C33 and
# QEMU_C33_OPTIONS reach qemu-test-wrapper.sh and are documented there;
# TIMEOUTFACTOR (10) scales each test's timeout. C33_TOOLCHAIN_WORK
# names the toolchain's work directory; JOBS sets the parallel jobs (4).
set -eu

root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
guest_root=${WR_LINUX_GUEST_ROOT:-/home/$USER.guest/wr-linux}
tool_dir=${C33_TOOLCHAIN_WORK:-$guest_root/toolchain-gnu}
build=$tool_dir/glibc-build

[ -e /proc/sys/fs/binfmt_misc/qemu-c33 ] || {
	echo "check.sh: run host-tools/qemu-c33/binfmt.sh first" >&2
	exit 1
}
[ $# -gt 0 ] || set -- check
export TIMEOUTFACTOR=${TIMEOUTFACTOR:-10}
cd "$build"
exec nice -n 19 make -j"${JOBS:-4}" \
	test-wrapper="$root/linux/glibc/qemu-test-wrapper.sh" "$@"
