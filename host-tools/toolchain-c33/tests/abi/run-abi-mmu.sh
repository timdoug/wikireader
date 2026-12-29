#!/bin/bash
# ABI cross-link test of clang and GCC for the extended core's Linux ELF ABI:
#
#   CLANG='.../clang --target=c33mmu-unknown-linux-musl --sysroot=...' \
#   GCC=.../c33mmu-linux-musl-gcc run-abi-mmu.sh
#
# Two programs, each split into a caller and a callee: abi-*.c, the calling
# convention, and linux-*.c, floating point, TLS, atomics, large data and
# calls between modules. Each half is built by either compiler, the callee is
# an object or a shared library, and the caller's compiler links, so lld and
# GNU ld both read the objects of the other compiler. The output of the
# programs GCC builds alone is the reference. RUN is a prefix for running a
# program (a command that sets the library path), and WORK the directory.
set -u

here=$(cd "$(dirname "$0")" && pwd)
dt=$here/../../../../emulator/difftest/runtime
work=${WORK:-/tmp/c33abi-mmu}
CLANG=${CLANG:?} GCC=${GCC:?}
RUN=${RUN:-}
mkdir -p "$work"
fail=0 count=0

compile() {			# compile CC OPT SRC OUT
	$1 $2 -w -fPIC -DDT_HOST -I"$dt" -c "$here/$3" -o "$4"
}

for opt in ${OPTS:--O2 -O0 -Os}; do
	for t in abi linux; do
		for c in GCC CLANG; do
			for half in callee caller; do
				compile "${!c}" $opt $t-$half.c "$work/$t$opt-$c-$half.o" || exit 1
			done
			${!c} -shared "$work/$t$opt-$c-callee.o" \
				-Wl,-soname,lib$t$opt-$c.so -o "$work/lib$t$opt-$c.so" ||
				exit 1
		done
		for pair in GCC:GCC CLANG:CLANG GCC:CLANG CLANG:GCC; do
			cee=${pair%:*} cer=${pair#*:}
			for mode in static-pie pie shared static; do
				p=$t$opt-$cee-$cer-$mode
				# GNU ld leaves R_C33_TLS_DTPMOD32 in a static PIE, which
				# the startup code of musl does not apply.
				[ $cer-$mode != GCC-static-pie ] || continue
				callee=$work/$t$opt-$cee-callee.o flags=
				case $mode in
				static-pie) flags=-static-pie ;;
				static) flags=-static ;;
				shared) callee=$work/lib$t$opt-$cee.so ;;
				esac
				${!cer} $flags "$work/$t$opt-$cer-caller.o" "$callee" -lm \
					-o "$work/$p" || { echo "$p: link failed"; fail=1; continue; }
				echo "$p"
			done
		done
	done
done >"$work/programs"

while read -r p; do
	case $p in *failed) echo "$p"; fail=1; continue ;; esac
	(cd "$work" && LD_LIBRARY_PATH=$work $RUN "./$p") \
		>"$work/$p.out" 2>&1 </dev/null
	echo "exit $?" >>"$work/$p.out"
	ref=$work/${p%%-*}-O2-GCC-GCC-static.out
	[ "$p" = "$(basename "${ref%.out}")" ] || [ -f "$ref" ] || ref=/dev/null
	count=$((count + 1))
done <"$work/programs"
while read -r p; do
	case $p in *failed) continue ;; esac
	ref=$work/${p%%-*}-O2-GCC-GCC-static.out
	if ! cmp -s "$ref" "$work/$p.out"; then
		echo "$p: MISMATCH"
		diff "$ref" "$work/$p.out" | head -10
		fail=1
	fi
done <"$work/programs"
[ -s "$work/linux-O2-GCC-GCC-static.out" ] || fail=1
echo "$count programs, reference:"
cat "$work/linux-O2-GCC-GCC-static.out"
exit $fail
