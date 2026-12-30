#!/bin/sh
# Build qemu-c33, QEMU's user-mode emulator for Linux programs of the
# Epson C33's extended core (c33mmu-linux-*), and the lockstep plugin, from
# a pristine upstream tarball plus this directory's sources.
#
#   ./build.sh [workdir]
#
# files/ holds the port's own files, target/c33 and linux-user/c33, and
# patches/ the changes to upstream's files. The decoder tables,
# emulator/c33_forms.h and c33_pe_valid.h, and the vector operations,
# emulator/src/c33_vector.h, are copied into target/c33. The
# lockstep plugin, lockstep/, runs wremu's core (emulator/src/c33.c) beside
# the translated code and compares the two after every instruction.
#
# Produces $workdir/qemu-11.2.0/build/qemu-c33, which loads plugins, the
# same linked statically in build-static/, and in $workdir the plugins
# libc33-lockstep.so and libc33-profile.so (profile/).
# The static one is the one for binfmt_misc and glibc's tests: the
# guest's LD_PRELOAD and LD_LIBRARY_PATH reach the qemu of each program it
# starts, and only a static qemu ignores them.
#
# Absolute paths in the guest are looked up first under QEMU_C33_SYSROOT,
# by default the sysroot of linux/toolchain-gnu.sh, so that a program
# finds /lib/ld-linux-c33mmu.so.1 there (QEMU_LD_PREFIX or -L at run time
# overrides it). JOBS sets the parallel jobs (4).
set -eu

QEMU_VERSION=11.2.0
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
work=${1:-$HOME/wr-linux/qemu-c33-work}
mkdir -p "$work"
work=$(cd "$work" && pwd)
sysroot=${QEMU_C33_SYSROOT:-$HOME/wr-linux/toolchain-gnu/install/c33mmu-linux-gnu/sysroot}
tarball=qemu-$QEMU_VERSION.tar.xz
src=$work/qemu-$QEMU_VERSION

cd "$work"
"$root/host-tools/fetch-verified.sh" \
	"https://download.qemu.org/$tarball" "$tarball" \
	baae6eac4a6dbeffaff194e23f0fe7f72514480071bb2d0f0e9b70c3b4aaded5

mkdir -p "$work/forms/target/c33"
for file in c33_forms.h c33_pe_valid.h src/c33_vector.h src/c33_float.h; do
	copy=$work/forms/target/c33/${file#src/}
	cmp -s "$root/emulator/$file" "$copy" || cp "$root/emulator/$file" "$copy"
done
"$root/host-tools/toolchain-c33/tools/prepare-source.sh" "$src" \
	"$work/$tarball" "$here/files:$work/forms" "$here/patches"

for variant in build build-static; do
	mkdir -p "$src/$variant"
	cd "$src/$variant"
	case $variant in
	build) options=--enable-plugins ;;
	*) options="--static --disable-plugins" ;;
	esac
	# shellcheck disable=SC2086
	[ -f config.status ] || ../configure --target-list=c33-linux-user \
		--interp-prefix="$sysroot" --disable-docs --disable-tools \
		--disable-werror $options
	nice -n 19 make -j"${JOBS:-4}" qemu-c33
done

echo "==> building the lockstep plugin"
emu=$root/emulator
# shellcheck disable=SC2046
nice -n 19 cc -O2 -g -Wall -Wextra -Wno-unused-parameter -shared -fPIC \
	-I"$src/include/plugins" -I"$emu/src" -I"$emu" \
	$(pkg-config --cflags glib-2.0) \
	-o "$work/libc33-lockstep.so" "$here/lockstep/c33-lockstep.c" \
	"$emu/src/c33.c" "$emu/src/frontend.c" "$emu/src/model.c" \
	$(pkg-config --libs glib-2.0)

echo "==> building the profile plugin"
# shellcheck disable=SC2046
nice -n 19 cc -O2 -Wall -Wextra -Wno-unused-parameter -shared -fPIC \
	-I"$src/include/plugins" $(pkg-config --cflags glib-2.0) \
	-o "$work/libc33-profile.so" "$here/profile/c33-profile.c" \
	$(pkg-config --libs glib-2.0)

echo
echo "Done: $src/build/qemu-c33, $src/build-static/qemu-c33,"
echo "$work/libc33-lockstep.so and $work/libc33-profile.so"
