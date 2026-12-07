#!/bin/bash
# glibc's test-wrapper for running the glibc tests on the build machine with
# qemu-c33 (host-tools/qemu-c33). check.sh passes it to make:
#
#   qemu-test-wrapper.sh PROGRAM [ARG]...
#   qemu-test-wrapper.sh env [-i] [VAR=VALUE]... PROGRAM [ARG]...
#
# The second form is test-wrapper-env and test-wrapper-env-only, with -i
# for an empty environment. The testsuite also runs host programs, such
# as cp, through the wrapper.
#
# C33 programs run through binfmt_misc (host-tools/qemu-c33/binfmt.sh),
# so the program and every program started by it run under the static
# qemu-c33. qemu-c33 passes the environment on to the guest, and the
# guest's LD_PRELOAD and LD_LIBRARY_PATH are not applied to qemu-c33.
#
# QEMU_C33_OPTIONS, such as "-plugin .../libc33-lockstep.so", instead
# runs a C33 PROGRAM itself with QEMU_C33 (build.sh's qemu-c33 that loads
# plugins) and those options, the assignments going to the guest's
# environment through -E. The programs it starts still run through
# binfmt_misc.
set -eu

assignments=()
empty=
if [ "${1:-}" = env ]; then
	shift
	if [ "${1:-}" = -i ]; then
		empty=1
		shift
	fi
	while [[ "${1:-}" == *=* ]]; do
		assignments+=("$1")
		shift
	done
fi

# A 32-bit little-endian ELF file with e_machine 107.
is_c33() {
	local path
	path=$(command -v -- "$1") || return 1
	[ "$(head -c 20 "$path" 2>/dev/null | od -An -tx1 | tr -d ' \n')" = \
		7f454c4601010100000000000000000002006b00 ] ||
		[ "$(head -c 20 "$path" 2>/dev/null | od -An -tx1 | tr -d ' \n')" = \
		7f454c4601010100000000000000000003006b00 ]
}

if [ -n "${QEMU_C33_OPTIONS:-}" ] && is_c33 "$1"; then
	qemu=${QEMU_C33:-$HOME/wr-linux/qemu-c33-work/qemu-11.1.4/build/qemu-c33}
	options=()
	for a in ${assignments[@]+"${assignments[@]}"}; do
		# qemu splits -E at commas.
		case $a in
		*,*) echo "qemu-test-wrapper: $a holds a comma" >&2; exit 1 ;;
		esac
		options+=(-E "$a")
	done
	# shellcheck disable=SC2206
	options+=($QEMU_C33_OPTIONS)
	exec env ${empty:+-i} "$qemu" "${options[@]}" "$(command -v -- "$1")" \
		"${@:2}"
fi
exec env ${empty:+-i} ${assignments[@]+"${assignments[@]}"} "$@"
