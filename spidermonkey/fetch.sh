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
# The web platform tests and the mobile browsers are about half of the tree.
# The build reads only the tools of the tests.
tar -xJf "$work/$tarball" -C "$work/unpack" --strip-components 1 \
	--exclude '*/testing/web-platform/meta' \
	--exclude '*/testing/web-platform/tests/[!t]*' \
	--exclude '*/testing/web-platform/mozilla' \
	--exclude '*/mobile/android' --exclude '*/mobile/ios'
for p in "$here"/patches/*.patch; do
	[ -e "$p" ] || continue
	patch -d "$work/unpack" -p1 --no-backup-if-mismatch <"$p"
done
mv "$work/unpack" "$work/src"
