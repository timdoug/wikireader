#!/bin/sh
# Fetch MiSTer's Template_MiSTer at a pinned commit into rtl/build/mister/.
# Its sys/ directory is the MiSTer framework every core builds against,
# kept unmodified. The board model uses sys/sd_card.sv from it.
set -eu
commit=d6324f239f43d3b357ddcd82326e10533e32af6e
rtl=$(cd "$(dirname "$0")/../.." && pwd)
dest=$rtl/build/mister/Template_MiSTer

if [ -d "$dest/.git" ] && [ "$(git -C "$dest" rev-parse HEAD)" = "$commit" ]; then
    exit 0
fi
rm -rf "$dest"
mkdir -p "$dest"
git -C "$dest" init -q
git -C "$dest" fetch -q --depth 1 https://github.com/MiSTer-devel/Template_MiSTer.git "$commit"
git -C "$dest" checkout -q FETCH_HEAD
