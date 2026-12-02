#!/bin/sh
# The Linux image built by LLVM alone, in the wr-linux VM: clang, lld and
# compiler-rt from host-tools/toolchain-c33/llvm, musl built by them
# (linux/llvm-toolchain.sh), Buildroot's root image over that toolchain
# (linux/buildroot/llvm.fragment) and the kernel with make LLVM=.
#
#   linux/llvm-world.sh
#
# Everything goes to its own directories, $guest_root/llvm in the VM and
# linux/artifacts/llvm here, beside the GCC world's, which stays as it was.
# The VM's sources (make -C linux fetch) are shared.  Without a C++ runtime
# for LLVM yet, the image leaves out what needs C++: the modular X server
# (KDrive's Xfbdev takes its place) and gdbserver.  JOBS sets the
# parallelism, 4 by default; every step runs at the lowest priority.
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
cd "$root"
JOBS=${JOBS:-4}
vm_name=${WR_LINUX_VM:-wr-linux}
guest=/home/$USER.guest/wr-linux
llvm=$guest/llvm
step() {
	echo "=== $(date +%T) $*"
	"$@"
}
vm() {
	limactl shell --workdir "$root" "$vm_name" env JOBS="$JOBS" \
		WR_LLVM_WORK="$llvm" C33_TOOLCHAIN_WORK="$llvm" \
		WR_LLVM="$llvm/install/bin" \
		WR_LINUX_BUILD="$llvm/linux-build" WR_MUSL_BUILD="$llvm/musl-build" \
		WR_BUILDROOT_BUILD="$llvm/buildroot-build" \
		WR_BUILDROOT_FRAGMENT="$root/linux/buildroot/llvm.fragment" \
		WR_ARTIFACTS="$root/linux/artifacts/llvm" nice -n 19 "$@"
}

step vm ./linux/llvm-toolchain.sh
step vm ./linux/musl/tests.sh
step vm ./linux/buildroot/build.sh --full
step vm ./linux/build.sh
echo "=== $(date +%T) LLVM world done: linux/artifacts/llvm"
