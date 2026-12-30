#!/bin/sh
# Write patches/ from the changes in work/src. The text above the first
# "diff" line of each patch is kept.
set -e
here=$(cd "$(dirname "$0")" && pwd)
cd "$here/work/src"
# The new files.
git add -N third_party/rust/libc/src/unix/linux_like/linux/musl/b32/c33.rs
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

regen 0001-build-add-the-C33.patch build/moz.configure python/mozbuild config
regen 0002-js-mfbt-the-C33.patch js mfbt
regen 0003-libc-the-C33.patch third_party/rust/libc
git reset -q
