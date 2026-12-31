#!/bin/sh
# Run a program of work/obj/dist/bin under qemu-c33, in the Linux VM.
#
#   limactl shell wr-linux /path/to/firefox/qemu.sh COMMAND...
#
# The root is the Buildroot target directory with the C++ libraries of clang
# and the browser in /opt/firefox. A binfmt_misc entry starts qemu-c33 for the
# processes that the browser starts. With NOSYNC=1 the root stays as it is, and
# with DIST=firefox it gets the browser that package.sh stages. OBJ=NAME takes
# the browser from work/NAME.
set -eu
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/.." && pwd)
work=${WR_LINUX_GUEST_ROOT:-/home/$USER.guest/wr-linux}
qemu=${WR_QEMU:-$work/qemu-c33-work/qemu-11.2.0/build-static/qemu-c33}
r=$work/firefox-root
lib=$root/host-tools/toolchain-c33/work/llvm-sysroot-mmu

if [ -z "${NOSYNC:-}" ]; then
sudo rsync -a --delete --exclude /opt --exclude /tmp --exclude /dev \
	--exclude /root --exclude /out --exclude /proc \
	"$work/buildroot-build/target/" "$r/"
sudo chown -R "$(id -u)" "$r"
mkdir -p "$r/opt/firefox" "$r/tmp" "$r/dev" "$r/root" "$r/out" "$r/proc"
cp -L "$lib"/usr/lib/libc++.so.1 "$lib"/usr/lib/libc++abi.so.1 \
	"$lib"/usr/lib/libunwind.so.1 "$lib"/lib/libclang_rt.atomic.so "$r/usr/lib/"
cp -L --remove-destination "$lib"/lib/ld-musl-c33mmu.so.1 "$r/lib/"
rsync -rLt --delete "$here/work/${OBJ:-obj}/dist/${DIST:-bin}/" "$r/opt/firefox/"
fi
# The address of the resolver of the VM.
mkdir -p "$r/run"
cp -L --remove-destination /etc/resolv.conf "$r/run/resolv.conf"
# The F flag keeps the interpreter open across chroot. Refresh it after
# rebuilding QEMU so child processes see the same ISA as their parent.
entry=/proc/sys/fs/binfmt_misc/qemu-c33
if [ ! -f "$entry" ] || [ "$qemu" -nt "$entry" ] ||
   ! grep -Fxq "interpreter $qemu" "$entry"; then
	"$root/host-tools/qemu-c33/binfmt.sh" "$qemu"
fi
exec sudo unshare -m sh -c '
	mount --rbind /dev "$0/dev"; mount -t proc proc "$0/proc"
	mount -t tmpfs tmpfs "$0/tmp"
	chown 0:0 "$0/root"
	exec chroot "$0" /usr/bin/env -i HOME=/root PATH=/usr/bin:/bin:/opt/firefox \
		LD_LIBRARY_PATH=/opt/firefox "$@"' "$r" "$@"
