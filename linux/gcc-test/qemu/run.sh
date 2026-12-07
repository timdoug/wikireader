#!/bin/sh
# GCC's C, C++, libstdc++ and libatomic testsuites for the c33mmu-linux-gnu
# toolchain of linux/toolchain-gnu.sh, in the build VM, with qemu-c33
# executing the programs:
#
#   linux/gcc-test/qemu/run.sh [make check targets]
#
# C33Q_RUNTESTFLAGS adds runtest arguments, such as "execute.exp=2000*".
# The summaries go to linux/artifacts/gcc-test-gnu. A run without
# C33Q_RUNTESTFLAGS is compared with expected/TOOL.txt. The C++ suites
# run at one standard (C++17) unless GXX_TESTSUITE_STDS is set.
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/../../.." && pwd)
work=${WR_LINUX_GUEST_ROOT:-/home/$USER.guest/wr-linux}
build=$work/toolchain-gnu/gcc-16.2.0/build-c33mmu-linux-gnu
out=$root/linux/artifacts/gcc-test-gnu
export PATH=$work/toolchain-gnu/install/bin:$PATH
export C33Q_QEMU=$work/qemu-c33-work/qemu-11.1.4/build-static/qemu-c33
export DEJAGNU=$root/linux/gcc-test/qemu/site.exp
export GXX_TESTSUITE_STDS=${GXX_TESTSUITE_STDS:-17}
[ "$#" -gt 0 ] || set -- check-gcc check-target-libstdc++-v3 \
	check-target-libatomic
mkdir -p "$out"
nice -n 19 make -C "$build" -k -j"${JOBS:-4}" "$@" \
	RUNTESTFLAGS="--target_board=c33mmu-qemu ${C33Q_RUNTESTFLAGS:-}" || true
for sum in "$build"/gcc/testsuite/*/*.sum \
	"$build"/c33mmu-linux-gnu/*/testsuite/*.sum; do
	[ -f "$sum" ] || continue
	cp "$sum" "${sum%.sum}.log" "$out/"
	grep "^# of\|^=== .* Summary" "$sum"
	list=$root/linux/gcc-test/qemu/expected/$(basename "${sum%.sum}").txt
	[ -n "${C33Q_RUNTESTFLAGS:-}" ] || [ ! -f "$list" ] ||
		python3 "$root/linux/gcc-test/check-expected.py" "$sum" "$list" ||
		true
done
