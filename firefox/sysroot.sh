#!/bin/sh
# Make work/sysroot, on macOS: the C and C++ libraries of the clang sysroot
# with the libraries of the root image (GTK 3, X11 and the libraries that
# those use) from the Buildroot staging directory in the VM.
set -eu

here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/.." && pwd)
vm=${WR_VM:-wr-linux}
build=${WR_BUILDROOT_BUILD:-wr-linux/buildroot-build}
sysroot=$here/work/sysroot

rm -rf "$sysroot.new"
mkdir -p "$sysroot.new"
# The C library, the C++ libraries and libatomic are those of clang.
limactl shell --workdir / "$vm" sh -c 'cd ~/'"$build"'/host/c33*/sysroot &&
	tar -cf - --exclude="libstdc++*" --exclude="libc.*" \
		--exclude="crt*.o" --exclude="?crt1.o" --exclude="libatomic*" \
		--exclude=usr/lib/python* usr/include usr/lib usr/share/pkgconfig' |
	tar -xf - -C "$sysroot.new"
rm -rf "$sysroot.new/usr/include/c++"
cp -R "$root/host-tools/toolchain-c33/work/llvm-sysroot-mmu/." "$sysroot.new/"
rm -rf "$sysroot"
mv "$sysroot.new" "$sysroot"
echo "$sysroot: $(ls "$sysroot"/usr/lib/pkgconfig | wc -l) packages"
