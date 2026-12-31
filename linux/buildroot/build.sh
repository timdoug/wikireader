#!/bin/sh
# Build the WikiReader root filesystem with Buildroot, using the
# c33-linux-musl toolchain from linux/toolchain.sh, and leave it as the
# ext4 image linux/artifacts/linux.img, which goes on the SD card beside
# linux.app.  WR_BUILDROOT_FRAGMENT names configuration lines applied over
# the defconfig (llvm.fragment: linux/llvm-toolchain.sh's toolchain), and
# WR_ARTIFACTS moves the results out of linux/artifacts.
set -eu

if [ "$(uname -s)" != Linux ]; then
	echo "buildroot/build.sh must run inside the wr-linux VM" >&2
	exit 1
fi

root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
guest_root=${WR_LINUX_GUEST_ROOT:-/home/$USER.guest/wr-linux}
source_dir=${WR_BUILDROOT_SOURCE:-$guest_root/buildroot}
build_dir=${WR_BUILDROOT_BUILD:-$guest_root/buildroot-build}
tool_dir=${C33_TOOLCHAIN_WORK:-$guest_root/toolchain}
external=$root/linux/buildroot/external
artifacts=${WR_ARTIFACTS:-$root/linux/artifacts}

# c33-linux-musl- for the WikiReader, c33mmu-linux-musl- for the KV260's
# extended core (linux/toolchain-mmu.sh).
found=
for t in "$tool_dir"/install/bin/c33*-linux-musl-gcc \
	 "$tool_dir"/install/bin/c33*-linux-musl-clang; do
	[ -x "$t" ] && found=1
done
if [ -z "$found" ]; then
	echo "c33-linux-musl-gcc or -clang not found under $tool_dir/install" >&2
	echo "Run make -C linux toolchain libc first." >&2
	exit 1
fi
if [ ! -d "$source_dir/.git" ]; then
	echo "Buildroot source not found at $source_dir" >&2
	echo "Run make -C linux fetch first." >&2
	exit 1
fi
"$root/linux/sync-trees.sh" buildroot

# Buildroot does not notice a rebuilt C library or edited local package
# sources, so every target package is built afresh each time.  The host
# tools (Meson, Ninja, Python, bison and the rest, built with the VM's own
# compiler) depend on nothing of the C33's, so they are kept: host/ and the
# host-* build directories stay, and everything built for the target goes,
# the staging sysroot included.  --full starts from nothing, as a change to
# a host package's options needs. So does another Buildroot revision: a new
# host Python does not find the modules installed for the old one. Downloads
# are kept in the source tree's dl/.
revision=$(git -C "$source_dir" rev-parse HEAD)
stamp=$build_dir/.wr-buildroot-revision
if [ "${1:-}" = --full ] || [ ! -d "$build_dir/host" ] ||
   [ "$(cat "$stamp" 2>/dev/null)" != "$revision" ]; then
	rm -rf "$build_dir"
	mkdir -p "$build_dir"
	echo "$revision" > "$stamp"
else
	for d in "$build_dir"/build/*; do
		case ${d##*/} in
		host-*|packages-file-list-host.txt) ;;
		*) rm -rf "$d" ;;
		esac
	done
	rm -rf "$build_dir/target" "$build_dir/images" \
		"$build_dir/host/c33-buildroot-linux-musl/sysroot"
fi
make -C "$source_dir" O="$build_dir" BR2_EXTERNAL="$external" \
	wikireader_defconfig
if [ -n "${WR_BUILDROOT_FRAGMENT:-}" ]; then
	cat "$WR_BUILDROOT_FRAGMENT" >> "$build_dir/.config"
fi
# Use the same compiler we checked above. The defconfig and fragments
# name the standard installs, which can predate an isolated toolchain.
if [ -n "${C33_TOOLCHAIN_WORK:-}" ]; then
	prefix=$(cd "$tool_dir/install" && pwd)
	sed -i '/^BR2_TOOLCHAIN_EXTERNAL_PATH=/d' "$build_dir/.config"
	printf '\nBR2_TOOLCHAIN_EXTERNAL_PATH="%s"\n' "$prefix" >> "$build_dir/.config"
fi
if [ -n "${WR_BUILDROOT_FRAGMENT:-}${C33_TOOLCHAIN_WORK:-}" ]; then
	make -C "$build_dir" olddefconfig
fi
# The trees of the local packages the configuration enables.
for t in tinycc pcc; do
	if grep -qi "^BR2_PACKAGE_$t=y" "$build_dir/.config"; then
		"$root/linux/sync-trees.sh" $t
	fi
done
# Buildroot's Meson rules launch Ninja independently of BR2_JLEVEL.
# Give both builders the same limit. Ninja treats -j0 as unlimited.
if [ "${JOBS:-0}" -gt 0 ]; then
	make -C "$build_dir" BR2_JLEVEL="$JOBS" NINJA_OPTS="-j$JOBS"
else
	make -C "$build_dir"
fi

mkdir -p "$artifacts"
cp "$build_dir/images/rootfs.ext4" "$artifacts/linux.img"
rm -rf "$artifacts/symbols"
cp -R "$build_dir/images/symbols" "$artifacts/symbols"
printf '%s\n' "WikiReader root filesystem installed at $artifacts/linux.img"
