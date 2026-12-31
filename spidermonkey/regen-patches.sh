#!/bin/sh
# Write patches/ from the changes in work/src. The text above the first
# "diff" line of each patch is kept.
set -e
here=$(cd "$(dirname "$0")" && pwd)
cd "$here/work/src"
# The new files.
git add -N third_party/rust/libc/src/unix/linux_like/linux/musl/b32/c33.rs
git add -N -f xpcom/reflect/xptcall/md/unix/xptcinvoke_c33.cpp \
	xpcom/reflect/xptcall/md/unix/xptcstubs_c33.cpp \
	third_party/rust/authenticator/src/transport/linux/ioctl_c33.rs \
	mozglue/misc/C33JitRegisters.h mozglue/misc/C33JitRegisters.cpp
if [ -d js/src/jit/c33 ]; then git add -N js/src/jit/c33; fi

regen() {
	patch=$here/patches/$1
	shift
	{
		sed '/^diff --git/,$d' "$patch"
		git diff HEAD -- "$@"
	} > "$patch.new"
	mv "$patch.new" "$patch"
}

regen 0001-build-add-the-C33.patch build/moz.configure python/mozbuild \
	config/stl-headers.mozbuild config/system-headers.mozbuild \
	config/makefiles/rust.mk
regen 0002-js-mfbt-the-C33.patch js/public js/src/vm \
	':!js/src/vm/Iteration.h' \
	js/src/jit/shared/AtomicOperations-feeling-lucky-gcc.h mfbt
regen 0004-js-jit-the-C33.patch config/check_macroassembler_style.py \
	js/moz.configure js/src/jit js/src/shell js/src/util js/src/wasm \
	js/src/vm/Iteration.h \
	':!js/src/jit/shared/AtomicOperations-feeling-lucky-gcc.h'
regen 0003-libc-the-C33.patch third_party/rust/libc
regen 0005-browser-the-C33.patch . ':!build' ':!config' ':!js' ':!mfbt' \
	':!python' ':!third_party/rust/libc'
git reset -q
