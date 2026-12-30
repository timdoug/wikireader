#!/bin/sh
# Build GDB for the Seiko Epson C33 (S1C33) from a pristine upstream tarball
# plus this directory's ported sources, to run on this host.
#
#   ./build.sh [workdir]
#
# Produces c33-linux-musl-gdb in $workdir/install: it reads C33 programs,
# their core files and FDPIC shared libraries.  C33_TARGET selects another
# triplet, such as c33-epson-elf for bare metal.  GDB's BFD and opcodes are
# binutils' C33 ones: ../binutils' files and its patches for config.sub,
# BFD and opcodes, which apply to GDB's copies.
#
# C33_GDBSERVER=1, in the Linux VM once the C library and the final
# compiler are installed (linux/toolchain.sh final), instead cross-builds
# gdbserver for C33 Linux into the toolchain's debug-root, where
# Buildroot's BR2_TOOLCHAIN_EXTERNAL_GDB_SERVER_COPY finds it.

set -e

GDB_VERSION=18.1
TARGET=${C33_TARGET:-c33-linux-musl}

HERE=$(cd "$(dirname "$0")" && pwd)
TOOLS="${HERE}/../tools"
WORK=${1:-${HERE}/../work}
# Absolute, since the paths below are used after cd.
mkdir -p "${WORK}"
WORK=$(cd "${WORK}" && pwd)
TARBALL="gdb-${GDB_VERSION}.tar.xz"
URL="https://ftp.gnu.org/gnu/gdb/${TARBALL}"
SHA256=cd9fc3fe2b47743840e42c1592d3d87f8302eb18639c0b8b4ba0898002e2348f
SRC="${WORK}/gdb-${GDB_VERSION}"

mkdir -p "${WORK}"
cd "${WORK}"

"${HERE}/../../fetch-verified.sh" "${URL}" "${TARBALL}" "${SHA256}"

BINUTILS="${HERE}/../binutils"
OVERLAYS="${HERE}/files"
for part in bfd opcodes include; do
	OVERLAYS="${OVERLAYS}:${BINUTILS}/files/${part}=${part}"
done
PATCHES="${HERE}/patches"
for p in "${BINUTILS}"/patches/port/000[123]-*.patch; do
	PATCHES="${PATCHES}:${p}"
done
# The part of the MMU target that is in BFD.
awk '/^diff /{on = / b\/bfd\//} on' \
	"${BINUTILS}"/patches/port/0009-*.patch > "${WORK}/gdb-bfd-c33mmu.patch"
PATCHES="${PATCHES}:${WORK}/gdb-bfd-c33mmu.patch"
"${TOOLS}/prepare-source.sh" "${SRC}" "${WORK}/${TARBALL}" "${OVERLAYS}" \
	"${PATCHES}"

if [ "${C33_GDBSERVER:-}" = 1 ]; then
	PREFIX="${WORK}/install"
	echo "==> configuring gdbserver"
	BUILD="${SRC}/build-gdbserver-${TARGET}"
	mkdir -p "${BUILD}"
	cd "${BUILD}"
	[ -f config.status ] || PATH="${PREFIX}/bin:${PATH}" ../configure \
		--host="${TARGET}" --target="${TARGET}" --prefix=/usr \
		--disable-nls --disable-werror --disable-gdb --disable-sim \
		--disable-binutils --disable-ld --disable-gas --disable-gprof \
		--disable-gprofng --enable-gdbserver --without-python
	echo "==> building gdbserver"
	PATH="${PREFIX}/bin:${PATH}" make -j"${JOBS:-4}" all-gdbserver
	debug_root="${PREFIX}/${TARGET}/debug-root"
	mkdir -p "${debug_root}/usr/bin"
	"${PREFIX}/bin/${TARGET}-strip" -o "${debug_root}/usr/bin/gdbserver" \
		gdbserver/gdbserver
	echo "gdbserver installed in ${debug_root}/usr/bin"
	exit 0
fi

# GDB needs GMP and MPFR; use Homebrew's if present.
CONFIG_MATH=
for lib in gmp mpfr; do
	prefix=$(brew --prefix "${lib}" 2>/dev/null || true)
	if [ -n "${prefix}" ] && [ -d "${prefix}" ]; then
		CONFIG_MATH="${CONFIG_MATH} --with-${lib}=${prefix}"
	fi
done

echo "==> configuring"
BUILD="${SRC}/build-${TARGET}"
mkdir -p "${BUILD}"
cd "${BUILD}"
[ -f config.status ] || ../configure \
	--target="${TARGET}" \
	--prefix="${WORK}/install" \
	--disable-nls --disable-werror --disable-sim --disable-gdbserver \
	--disable-binutils --disable-ld --disable-gas --disable-gprof \
	--disable-gprofng --without-python --without-guile \
	--with-system-zlib ${CONFIG_MATH}

echo "==> building"
make -j"${JOBS:-4}" all-gdb
make install-gdb

echo
echo "Done.  ${TARGET}-gdb is in ${WORK}/install/bin"
