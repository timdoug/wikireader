#!/bin/sh
# Build the glibc toolchain for Linux on the KV260's extended core
# (kv260/MMU.md): c33mmu-linux-gnu-, the C33 Linux ELF ABI
# (host-tools/toolchain-c33/gcc/ABI.md) with glibc (glibc/), into its own
# prefix beside the musl toolchain's:
#
#   binutils, then GCC's first pass without C library headers, then the
#   kernel's UAPI headers and glibc, then the final GCC with C++ and the
#   shared runtimes.
#
#   toolchain-gnu.sh [all|glibc|final]
#
# "glibc" rebuilds glibc with the installed compiler, and "final" only the
# final compiler. The kernel headers come from WR_LINUX_SOURCE, by default
# the KV260 worktree's own copy of the kernel tree in the VM.
set -eu

if [ "$(uname -s)" != Linux ]; then
	echo "toolchain-gnu.sh must run inside the wr-linux VM" >&2
	exit 1
fi

here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "${here}/.." && pwd)
work=${WR_LINUX_WORK:-${HOME}/wr-linux}
toolwork=${C33_GNU_TOOLCHAIN_WORK:-${work}/toolchain-gnu}
prefix=${toolwork}/install
target=c33mmu-linux-gnu
sysroot=${prefix}/${target}/sysroot
which=${1:-all}

if [ "${which}" = all ]; then
	C33_TARGET=${target} C33_BINUTILS_CONFIGURE="--with-sysroot=${sysroot}" \
		"${root}/host-tools/toolchain-c33/binutils/build.sh" "${toolwork}"
	C33_TARGET=${target} \
		"${root}/host-tools/toolchain-c33/gcc/rebuild.sh" "${toolwork}"
fi
if [ "${which}" != final ]; then
	C33_TOOLCHAIN_WORK=${toolwork} \
	WR_LINUX_SOURCE=${WR_LINUX_SOURCE:-${work}/kv260/linux-src} \
		"${here}/glibc/build.sh"
fi
C33_TARGET=${target} \
	"${root}/host-tools/toolchain-c33/gcc/rebuild.sh" "${toolwork}" final
"${prefix}/bin/${target}-gcc" --version | head -1
