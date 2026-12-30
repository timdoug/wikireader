#!/bin/sh
# Fetch the Firefox ESR source and unpack into work/src what the
# standalone SpiderMonkey build reads, with patches/ applied.
set -eu

VERSION=153.9.0esr
SHA256=ddfc6ee6a3c1ee1af70630a09e1273325dfaec3de3ee42dd56e0c5397b04fd56

here=$(cd "$(dirname "$0")" && pwd)
work=$here/work
tarball=firefox-$VERSION.source.tar.xz
url=https://archive.mozilla.org/pub/firefox/releases/$VERSION/source/$tarball

mkdir -p "$work"
if [ ! -f "$work/$tarball" ]; then
	curl -fL --retry 3 -o "$work/$tarball.part" "$url"
	mv "$work/$tarball.part" "$work/$tarball"
fi
echo "$SHA256  $work/$tarball" | shasum -a 256 -c -

[ ! -e "$work/src" ] || {
	echo "$work/src exists; remove it to unpack again" >&2
	exit 1
}
rm -rf "$work/unpack"
mkdir "$work/unpack"
# The web platform tests, the mobile browsers and WebRTC are more than half
# of the tree and are not read by the shell's build.
tar -xJf "$work/$tarball" -C "$work/unpack" --strip-components 1 \
	--exclude '*/testing/web-platform' --exclude '*/mobile/android' \
	--exclude '*/mobile/ios' --exclude '*/third_party/libwebrtc'
for p in "$here"/patches/*.patch; do
	[ -e "$p" ] || continue
	patch -d "$work/unpack" -p1 --no-backup-if-mismatch <"$p"
done
mv "$work/unpack" "$work/src"
