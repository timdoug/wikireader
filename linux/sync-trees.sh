#!/bin/sh
# sync-trees.sh [linux] [musl] [glibc] [buildroot] [tinycc] [pcc]: make each pinned upstream tree
# in the VM exactly its revision plus this repository's patches and overlay
# (sync-tree.py), so that nothing in the VM is a source.  fetch.sh fetches
# the revisions; every build syncs the trees it reads first.
set -eu
here=$(cd "$(dirname "$0")" && pwd)
work=${WR_LINUX_GUEST_ROOT:-${WR_LINUX_WORK:-${HOME}/wr-linux}}
linux_src=${WR_LINUX_SOURCE:-$work/linux-src}
musl_src=${WR_MUSL_SOURCE:-$work/musl}
glibc_src=${WR_GLIBC_SOURCE:-$work/glibc}
buildroot_src=${WR_BUILDROOT_SOURCE:-$work/buildroot}
tinycc_src=${WR_TINYCC_SOURCE:-$work/tinycc}
pcc_src=${WR_PCC_SOURCE:-$work/pcc}

# Patches are grouped by kind (patches/README.md) and applied in number
# order across the groups: a later patch may build on an earlier one.
ordered() {
	for p in "$@"; do
		[ -e "$p" ] && echo "${p##*/} $p"
	done | sort | cut -d' ' -f2
}

[ $# -gt 0 ] || set -- linux musl glibc buildroot tinycc pcc
for t in "$@"; do
		case $t in
		linux)
			python3 "$here/sync-tree.py" "$linux_src" \
				--overlay "$here/overlay" \
				$(ordered "$here"/patches/*/*.patch) ;;
		musl)
			python3 "$here/sync-tree.py" "$musl_src" \
				--overlay "$here/musl/overlay" \
				$(ordered "$here"/musl/patches/*/*.patch) ;;
		glibc)
			python3 "$here/sync-tree.py" "$glibc_src" \
				--overlay "$here/glibc/overlay" \
				$(ordered "$here"/glibc/patches/*.patch) ;;
		buildroot)
			# Downloaded source tarballs in dl/ are kept.
			python3 "$here/sync-tree.py" "$buildroot_src" --keep /dl \
				$(ordered "$here"/buildroot/patches/*.patch) ;;
		tinycc)
			# The C33 port, shared with NuttX.
			python3 "$here/sync-tree.py" "$tinycc_src" \
				--overlay "$here/../tinycc/overlay" \
				"$here/../tinycc/patches/tinycc.patch" ;;
		pcc)
			# The C33 back end and its changes to PCC.
			python3 "$here/sync-tree.py" "$pcc_src" \
				--overlay "$here/../pcc/overlay" \
				"$here/../pcc/patches/pcc.patch" ;;
		*)
			echo "sync-trees.sh: no tree $t" >&2
			exit 1 ;;
		esac
done
