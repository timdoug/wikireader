#!/bin/sh
# Register qemu-c33 with binfmt_misc, so that C33 Linux programs of the
# extended core run when executed, and so that a program under qemu-c33
# can execute others. Run with sudo; the entry lasts until the next boot.
#
#   binfmt.sh [QEMU]       register QEMU, by default build.sh's static one
#   binfmt.sh --remove     remove the entry
#
# The magic matches 32-bit little-endian ELF executables and shared
# objects with e_machine 107 (EM_SE_C33). The flags are F, the
# interpreter being opened now, and P, the program's argv[0] being kept.
set -eu
entry=/proc/sys/fs/binfmt_misc/qemu-c33
if [ "${1:-}" = --remove ]; then
	[ ! -e "$entry" ] || echo -1 | sudo tee "$entry" > /dev/null
	exit 0
fi
qemu=${1:-$HOME/wr-linux/qemu-c33-work/qemu-11.1.4/build-static/qemu-c33}
[ -x "$qemu" ] || { echo "binfmt.sh: $qemu is not executable" >&2; exit 1; }
[ ! -e "$entry" ] || echo -1 | sudo tee "$entry" > /dev/null
magic='\x7fELF\x01\x01\x01\x00\x00\x00\x00\x00\x00\x00\x00\x00\x02\x00\x6b\x00'
mask='\xff\xff\xff\xff\xff\xff\xff\x00\xff\xff\xff\xff\xff\xff\xff\xff\xfe\xff\xff\xff'
printf ':qemu-c33:M::%s:%s:%s:FP\n' "$magic" "$mask" "$qemu" |
	sudo tee /proc/sys/fs/binfmt_misc/register > /dev/null
cat "$entry"
