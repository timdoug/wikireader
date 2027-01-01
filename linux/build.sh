#!/bin/sh
# Build the kernel, linux/artifacts/linux.app, with GCC from linux/toolchain.sh,
# or with LLVM when WR_LLVM names the bin directory of linux/llvm-toolchain.sh's
# install: make LLVM=$WR_LLVM/, the LLVM binary tools, and its
# Linux clang for the initramfs. WR_ARTIFACTS moves the results out
# of linux/artifacts. WR_LINUX_CONFIG_FRAGMENT adds options to the defconfig:
# one file, or several separated by spaces.
set -eu

root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
guest_root=${WR_LINUX_GUEST_ROOT:-/home/$USER.guest/wr-linux}
source_dir=${WR_LINUX_SOURCE:-$guest_root/linux-src}
tool_dir=${C33_TOOLCHAIN_WORK:-$guest_root/toolchain}
build_dir=${WR_LINUX_BUILD:-$guest_root/linux-build}
jobs=${JOBS:-$(getconf _NPROCESSORS_ONLN)}
cross=$tool_dir/install/bin/c33-epson-elf-
ucc=$tool_dir/install/bin/c33-linux-musl-gcc
# The prefix of linux/toolchain-mmu.sh has one compiler, for the extended core. It
# builds the MMU kernel and the initramfs.
if [ -x "$tool_dir/install/bin/c33mmu-linux-musl-gcc" ]; then
	cross=$tool_dir/install/bin/c33mmu-linux-musl-
	ucc=${cross}gcc
fi
artifacts=${WR_ARTIFACTS:-$root/linux/artifacts}
if [ -n "${WR_LLVM:-}" ]; then
	kmake="LLVM=$WR_LLVM/"
	objcopy=$WR_LLVM/llvm-objcopy size=$WR_LLVM/llvm-size
	cc=$WR_LLVM/clang
else
	kmake="CROSS_COMPILE=$cross"
	objcopy=${cross}objcopy size=${cross}size
	cc=${cross}gcc
fi

# The same sources build the same kernel.  Left alone, kbuild records who
# built it, on which host, when, and how many times (uname -v and the
# initramfs dates); fix all four, the date to the tree's last commit.
: "${SOURCE_DATE_EPOCH:=$(git -c safe.directory='*' -C "$root" log -1 --format=%ct)}"
export SOURCE_DATE_EPOCH
KBUILD_BUILD_TIMESTAMP=$(LC_ALL=C date -u -d "@$SOURCE_DATE_EPOCH")
export KBUILD_BUILD_TIMESTAMP
export KBUILD_BUILD_USER=wikireader KBUILD_BUILD_HOST=wikireader
export KBUILD_BUILD_VERSION=1

if [ ! -x "$cc" ]; then
	echo "C33 compiler not found at $cc" >&2
	echo "Run make -C linux toolchain first." >&2
	exit 1
fi

# The tree is the pinned kernel plus patches/ and overlay/, and nothing else.
"$root/linux/sync-trees.sh" linux

mkdir -p "$build_dir" "$artifacts"
make -C "$source_dir" O="$build_dir" ARCH=c33 $kmake wikireader_defconfig
if [ -n "${WR_LINUX_CONFIG_FRAGMENT:-}" ]; then
	(cd "$build_dir" && "$source_dir/scripts/kconfig/merge_config.sh" -m -O "$build_dir" \
		"$build_dir/.config" $WR_LINUX_CONFIG_FRAGMENT)
fi

# The system is linux.img on the SD card (make -C linux rootfs); the kernel's
# own initramfs holds only rootstart, which mounts it, and the device nodes
# rootstart needs before devtmpfs.
initramfs=$build_dir/c33-initramfs
here=$root/linux/initramfs
if [ -n "${WR_LLVM:-}" ]; then
	if grep -q '^CONFIG_C33_MMU=y' "$build_dir/.config"; then
		ucc=$WR_LLVM/c33mmu-linux-musl-clang
	else
		ucc=$WR_LLVM/c33-linux-musl-clang
	fi
fi
mkdir -p "$initramfs"
"$here/build-freestanding.sh" "$ucc" \
	"$initramfs/rootstart" "$here/rootstart.S" "$here/rootstart.c" -Wall -Werror
cat >"$initramfs.list" <<EOF
dir /dev 0755 0 0
nod /dev/console 0600 0 0 c 5 1
nod /dev/mmcblk0p1 0600 0 0 b 179 1
nod /dev/loop0 0600 0 0 b 7 0
nod /dev/urandom 0600 0 0 c 1 9
dir /mnt 0755 0 0
dir /newroot 0755 0 0
file /init $initramfs/rootstart 0755 0 0
EOF
"$source_dir/scripts/config" --file "$build_dir/.config" --enable \
	BLK_DEV_INITRD
"$source_dir/scripts/config" --file "$build_dir/.config" --set-str \
	INITRAMFS_SOURCE "$initramfs.list"
make -C "$source_dir" O="$build_dir" ARCH=c33 $kmake olddefconfig
make -C "$source_dir" O="$build_dir" ARCH=c33 $kmake -j"$jobs" vmlinux dtbs
cp "$build_dir/vmlinux" "$artifacts/vmlinux"
# The KV260's tree, which its loader passes to the kernel.
if grep -q '^CONFIG_C33_MMU=y' "$build_dir/.config"; then
	cp "$build_dir/arch/c33/boot/dts/kv260.dtb" "$artifacts/kv260.dtb"
fi
$objcopy -O binary "$build_dir/vmlinux" "$artifacts/vmlinux.bin"
cp "$build_dir/vmlinux.map" "$artifacts/vmlinux.map"
# Grifo loads the program headers' segments at their load addresses, so A0
# RAM's sections, linked where they run, go to SDRAM, from where head.S
# copies them.
$objcopy --strip-all "$build_dir/vmlinux" "$artifacts/linux.app"
python3 "$root/samo-lib/grifo/scripts/xpm2icon" \
	--icon="$artifacts/linux.ico" "$root/riscv/rvlinux.xpm"
$size "$build_dir/vmlinux"
printf '%s\n' "Grifo launcher image installed at $artifacts/linux.app"
