#!/bin/sh
# Stage the built browser as Mozilla packages it, stripped and with the
# chrome files in omni.ja and with the preferences in defaults/, in
# work/obj/dist/firefox.
set -eu
here=$(cd "$(dirname "$0")" && pwd)
llvm=$here/../host-tools/toolchain-c33/work/llvm-build/bin
export PATH="$here/../rust/work/cargo/bin:$PATH"
export MOZCONFIG=/dev/null MOZBUILD_STATE_PATH="$here/work/mozbuild"
nice -n 19 make -C "$here/work/obj/browser/installer" stage-package \
	STRIP="$llvm/llvm-strip" MOZ_PACKAGER_FORMAT=omni "$@"
# This directory is read after the defaults of the browser in omni.ja.
prefs=$here/work/obj/dist/firefox/browser/defaults/preferences
mkdir -p "$prefs"
cp "$here/defaults/kv260.js" "$prefs/"
