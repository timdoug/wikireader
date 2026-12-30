#!/bin/sh
# Check that a compiler for the extended core loads and stores an unaligned
# halfword or word in one instruction:
#
#   unaligned.sh COMPILER [OPTION]...
set -eu
asm=$("$@" -O2 -S -o - -x c - <<'C'
unsigned load4(const char *p) { unsigned v; __builtin_memcpy(&v, p, 4); return v; }
unsigned short load2(const char *p) { unsigned short v; __builtin_memcpy(&v, p, 2); return v; }
void store4(char *p, unsigned v) { __builtin_memcpy(p, &v, 4); }
void store2(char *p, unsigned short v) { __builtin_memcpy(p, &v, 2); }
struct __attribute__((packed)) packed { char c; int i; };
int member(struct packed *p) { return p->i; }
C
)
check() {
	found=$(printf '%s\n' "$asm" | sed -n "/^$1:/,/^[[:space:]]*\.size/p" |
		awk '$1 ~ /^x?ld\./ && /\[/ { sub(/^x/, "", $1); printf "%s ", $1 }')
	# GCC leaves the high half of a halfword result undefined.
	[ "$1" != load2 ] || found=$(echo "$found" | sed 's/ld\.h /ld.uh /')
	[ "$found" = "$2 " ] || { echo "$1: \"$found\", expected $2" >&2; exit 1; }
}
check load4 ld.w
check load2 ld.uh
check store4 ld.w
check store2 ld.h
check member ld.w
echo "unaligned accesses: one instruction each"
