#!/bin/sh
# GCC's C, C++, libstdc++ and libatomic testsuites for the extended core's
# toolchains, in the build VM, with qemu-c33 executing the programs:
# c33mmu-linux-gnu of linux/toolchain-gnu.sh by default, or with
# C33Q_TARGET=c33mmu-linux-musl, c33mmu-linux-musl of linux/toolchain-mmu.sh.
#
#   linux/gcc-test/qemu/run.sh [make check targets]
#
# C33Q_RUNTESTFLAGS adds runtest arguments, such as "execute.exp=2000*".
# The summaries go to linux/artifacts/gcc-test-gnu or gcc-test-mmu-musl.
# A run without C33Q_RUNTESTFLAGS is compared with expected/TOOL.txt for
# glibc and expected-musl/TOOL.txt for musl. The C++ suites run at one
# standard (C++17) unless GXX_TESTSUITE_STDS is set.
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/../../.." && pwd)
work=${WR_LINUX_GUEST_ROOT:-/home/$USER.guest/wr-linux}
target=${C33Q_TARGET:-c33mmu-linux-gnu}
case $target in
c33mmu-linux-gnu)
	tools=$work/toolchain-gnu out=$root/linux/artifacts/gcc-test-gnu
	expected=$root/linux/gcc-test/qemu/expected ;;
c33mmu-linux-musl)
	tools=$work/toolchain-mmu out=$root/linux/artifacts/gcc-test-mmu-musl
	expected=$root/linux/gcc-test/qemu/expected-musl
	# By default the static qemu-c33 resolves absolute paths in the glibc
	# sysroot.
	export QEMU_LD_PREFIX=$tools/install/$target/sysroot ;;
*)
	echo "run.sh: unknown C33Q_TARGET $target" >&2
	exit 1 ;;
esac
build=$tools/gcc-16.2.0/build-$target
export PATH=$tools/install/bin:$PATH
export C33Q_QEMU=$work/qemu-c33-work/qemu-11.1.4/build-static/qemu-c33
export DEJAGNU=$root/linux/gcc-test/qemu/site.exp
export GXX_TESTSUITE_STDS=${GXX_TESTSUITE_STDS:-17}
[ "$#" -gt 0 ] || set -- check-gcc check-target-libstdc++-v3 \
	check-target-libatomic
mkdir -p "$out"
nice -n 19 make -C "$build" -k -j"${JOBS:-4}" "$@" \
	RUNTESTFLAGS="--target_board=c33mmu-qemu ${C33Q_RUNTESTFLAGS:-}" || true
for sum in "$build"/gcc/testsuite/*/*.sum \
	"$build"/$target/*/testsuite/*.sum; do
	[ -f "$sum" ] || continue
	cp "$sum" "${sum%.sum}.log" "$out/"
	grep "^# of\|^=== .* Summary" "$sum"
	list=$expected/$(basename "${sum%.sum}").txt
	[ -n "${C33Q_RUNTESTFLAGS:-}" ] || [ ! -f "$list" ] ||
		python3 "$root/linux/gcc-test/check-expected.py" "$sum" "$list" ||
		true
done
