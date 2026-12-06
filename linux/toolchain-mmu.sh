#!/bin/sh
# Build the toolchain for Linux on the KV260's extended core (kv260/MMU.md):
# c33mmu-linux-musl-, the C33 Linux ELF ABI (host-tools/toolchain-c33/gcc/
# ABI.md), with musl, into its own prefix beside the no-MMU toolchain's:
#
#   binutils, then GCC's first pass against the kernel's UAPI headers and
#   musl's, then musl, then the final GCC with C++ and the shared runtimes.
#
#   toolchain-mmu.sh [all|final]
#
# The kernel headers come from WR_LINUX_SOURCE, by default the KV260
# worktree's own copy of the kernel tree in the VM.
set -eu

if [ "$(uname -s)" != Linux ]; then
	echo "toolchain-mmu.sh must run inside the wr-linux VM" >&2
	exit 1
fi

here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "${here}/.." && pwd)
work=${WR_LINUX_WORK:-${HOME}/wr-linux}
toolwork=${C33_MMU_TOOLCHAIN_WORK:-${work}/toolchain-mmu}
prefix=${toolwork}/install
target=c33mmu-linux-musl
sysroot=${prefix}/${target}/sysroot
which=${1:-all}

musl() {
	C33_LINUX_TARGET=${target} C33_TOOLCHAIN_WORK=${toolwork} \
	WR_MUSL_SOURCE=${WR_MUSL_SOURCE:-${toolwork}/musl} \
	WR_MUSL_BUILD=${toolwork}/musl-build \
	WR_LINUX_HEADERS_BUILD=${toolwork}/linux-headers-build \
	WR_LINUX_SOURCE=${WR_LINUX_SOURCE:-${work}/kv260/linux-src} \
		"${here}/musl/build.sh" "$@"
}

if [ "${which}" != final ]; then
	C33_TARGET=${target} C33_BINUTILS_CONFIGURE="--with-sysroot=${sysroot}" \
		"${root}/host-tools/toolchain-c33/binutils/build.sh" "${toolwork}"
	# musl's own tree for this toolchain, so the no-MMU build's is left
	# alone.
	if [ ! -d "${toolwork}/musl/.git" ]; then
		git clone -q "${work}/musl" "${toolwork}/musl"
	fi
	# The first pass's libgcc needs the headers, which musl installs with
	# the compiler it is configured for; the no-MMU sysroot's serve until
	# then, since musl installs the same headers for both variants.
	if [ ! -d "${sysroot}/usr/include" ]; then
		mkdir -p "${sysroot}/usr"
		cp -a "${work}/toolchain/install/c33-linux-musl/sysroot/usr/include" \
			"${sysroot}/usr/"
	fi
	C33_TARGET=${target} \
		"${root}/host-tools/toolchain-c33/gcc/rebuild.sh" "${toolwork}"
	musl
fi
C33_TARGET=${target} \
	"${root}/host-tools/toolchain-c33/gcc/rebuild.sh" "${toolwork}" final
"${prefix}/bin/${target}-gcc" --version | head -1
