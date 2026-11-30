#!/bin/sh
# install-headers.sh CC INCLUDE DEST: install musl's headers from INCLUDE,
# the toolchain sysroot's, into DEST, with the kernel UAPI headers that they
# include and that programs drawing on the LCD or reading the keys need
# (<linux/fb.h>, <linux/input.h>), and only those: the whole UAPI tree is
# 7 MB, more than the root image's free space.
set -eu
cc=$1 inc=$2 dest=$3

# musl's: every header at the top, those in its own directories, and its
# three in scsi/, which it shares with the kernel. The other directories
# are the kernel's.
musl=$(cd "$inc" && find . -type f -name '*.h' | sed 's|^\./||' |
	grep -E '^([^/]*|(arpa|bits|net|netinet|netpacket|sys)/.*)$'
	printf '%s\n' scsi/scsi.h scsi/scsi_ioctl.h scsi/sg.h)

# Every header those include, as the preprocessor finds them.
deps=$(for h in $musl linux/fb.h linux/input.h; do
	echo "#include <$h>" | "$cc" -M -nostdinc -isystem "$inc" -x c - 2>/dev/null || true
done | tr ' \\' '\n\n' | grep "^$inc/" | sed "s|^$inc/||" | sort -u)

for h in $(printf '%s\n' $musl $deps | sort -u); do
	mkdir -p "$dest/$(dirname "$h")"
	cp "$inc/$h" "$dest/$h"
done
