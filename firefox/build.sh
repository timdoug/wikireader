#!/bin/sh
# Cross-build Firefox for the KV260 (c33mmu-unknown-linux-musl) on macOS.
#
#   ./build.sh [configure options...]
#
# The browser is work/obj/dist/bin. Needs the source that
# ../spidermonkey/fetch.sh unpacks, the clang, sysroot and Rust toolchain that
# ../spidermonkey/build.sh names, and work/sysroot, which sysroot.sh makes
# from a root image build with GTK 3. JOBS sets the parallel jobs (2), and
# OBJ=NAME builds in work/NAME.
set -eu

here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/.." && pwd)
src=$root/spidermonkey/work/src
tc=$root/host-tools/toolchain-c33/work
llvm=$tc/llvm-build/bin
sysroot=$here/work/sysroot
triple=c33mmu-unknown-linux-musl
obj=$here/work/${OBJ:-obj}
extra=$#

export RUSTUP_HOME="$root/rust/work/rustup"
export CARGO_HOME="$root/rust/work/cargo"
export RUSTUP_TOOLCHAIN=c33-llvm
export PATH="$CARGO_HOME/bin:$PATH"
export CARGO_TARGET_C33MMU_UNKNOWN_LINUX_MUSL_LINKER="$llvm/clang"
export MOZCONFIG=/dev/null
export MOZBUILD_STATE_PATH="$here/work/mozbuild"
export CC="$llvm/clang --target=$triple --sysroot=$sysroot"
export CXX="$llvm/clang++ --target=$triple --sysroot=$sysroot"
export AR="$llvm/llvm-ar" RANLIB="$llvm/llvm-ranlib" NM="$llvm/llvm-nm"
export READELF="$llvm/llvm-readelf" OBJCOPY="$llvm/llvm-objcopy"
export STRIP="$llvm/llvm-strip" LLVM_PROFDATA="$llvm/llvm-profdata"
export CBINDGEN="$root/spidermonkey/work/tools/bin/cbindgen"
export HOST_CC="$(xcrun -f clang)" HOST_CXX="$(xcrun -f clang++)"
export PKG_CONFIG=pkg-config
export PKG_CONFIG_LIBDIR="$sysroot/usr/lib/pkgconfig:$sysroot/usr/share/pkgconfig"
export PKG_CONFIG_SYSROOT_DIR="$sysroot"

export CARGO_BUILD_JOBS="${JOBS:-2}"
# With LTO the code is generated in lld, by default on every processor.
export LDFLAGS="-Wl,--thinlto-jobs=${JOBS:-2}"

mkdir -p "$obj" "$MOZBUILD_STATE_PATH"
cd "$obj"
if [ ! -f config.status ] || [ "$extra" -gt 0 ] || [ "${RECONFIGURE:-}" ]; then
	nice -n 19 sh "$src/configure" --target=$triple \
		--enable-application=browser \
		--enable-default-toolkit=cairo-gtk3-x11-only \
		--enable-linker=lld --enable-optimize=-O2 --enable-jit \
		--disable-bootstrap --disable-debug --disable-debug-symbols \
		--disable-tests --enable-jemalloc \
		--disable-crashreporter --disable-sandbox --disable-updater \
		--disable-webrtc --without-wasm-sandboxed-libraries \
		--disable-audio-backends \
		--disable-webspeech --disable-necko-wifi --disable-accessibility \
		--disable-geckodriver --disable-printing \
		--with-libclang-path="$tc/llvm-build/lib" "$@"
fi
[ "${CONFIGURE_ONLY:-}" ] || nice -n 19 make -j"${JOBS:-2}"
