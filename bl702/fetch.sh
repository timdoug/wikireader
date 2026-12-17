#!/bin/sh
# Fetch the upstream trees the BL702 firmware builds against and apply the
# changes kept here.
#
# The repository carries only the changes: patches/ holds diffs against the
# revisions named in revisions, overlay/ holds files that do not exist
# upstream. The trees are rebuilt in the work directory (default
# /tmp/bl702-fw, override with BL702_WORK):
#
#     bouffalo_sdk      bouffalolab/bouffalo_sdk  + patches/bouffalo_sdk.patch
#     bl616_dirtyjtag   pepijndevos/bl616_dirtyjtag
#                                 + patches/bl616_dirtyjtag.patch
#                                 + overlay/bl616_dirtyjtag
#     picolibc          picolibc/picolibc (the C library of the SDK)
#
# Re-running is safe: an applied patch is detected and skipped. A tree with
# local edits is left alone unless --force is given.

set -e

here=$(cd "$(dirname "$0")" && pwd)
work=${BL702_WORK:-/tmp/bl702-fw}
force=no

case "${1:-}" in
--force) force=yes ;;
"")      ;;
*)       echo "usage: $0 [--force]" >&2; exit 2 ;;
esac

note() { printf '==> %s\n' "$*"; }

sed -e 's/#.*//' "${here}/revisions" | awk 'NF == 3 { print }' |
while read -r name url rev; do
	dir="${work}/${name}"
	patch="${here}/patches/${name}.patch"

	if [ ! -d "${dir}/.git" ]; then
		# BL702_GIT_MIRROR_DIR/<name> is a local clone to copy instead
		# (the SDK is over a gigabyte); origin still names upstream.
		src="${url}"
		[ -n "${BL702_GIT_MIRROR_DIR:-}" ] && [ -d "${BL702_GIT_MIRROR_DIR}/${name}/.git" ] &&
			src="${BL702_GIT_MIRROR_DIR}/${name}"
		note "cloning ${name} from ${src}"
		mkdir -p "${work}"
		git -c advice.detachedHead=false clone --quiet "${src}" "${dir}"
		git -C "${dir}" remote set-url origin "${url}"
		git -C "${dir}" checkout --quiet --detach "${rev}"
	elif [ "$(git -C "${dir}" rev-parse HEAD)" != "${rev}" ]; then
		note "${name}: at $(git -C "${dir}" rev-parse HEAD), want ${rev}"
		[ "${force}" = yes ] || { echo "  re-run with --force to move it" >&2; exit 1; }
		git -C "${dir}" fetch --quiet origin
		git -C "${dir}" checkout --quiet --force --detach "${rev}"
	fi

	if [ -f "${patch}" ]; then
		if git -C "${dir}" apply --reverse --check "${patch}" 2>/dev/null; then
			note "${name}: patch already applied"
		elif ! git -C "${dir}" diff --quiet && [ "${force}" = no ]; then
			note "${name}: work tree has other local edits, leaving it alone (--force discards them)"
			exit 1
		else
			[ "${force}" = yes ] && git -C "${dir}" checkout --quiet -- .
			note "${name}: applying $(basename "${patch}")"
			git -C "${dir}" apply "${patch}"
		fi
	fi

	if [ -d "${here}/overlay/${name}" ]; then
		note "${name}: copying overlay"
		( cd "${here}/overlay/${name}" && tar cf - . ) | ( cd "${dir}" && tar xf - )
	fi
done

note "work trees ready in ${work}"
