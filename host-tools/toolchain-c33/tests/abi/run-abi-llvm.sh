#!/bin/bash
# ABI cross-link test of the C33 LLVM toolchain against GCC 16:
#
#   ./run-abi-llvm.sh
#
# abi-callee.c and abi-caller.c built by the two compilers in all four
# combinations; run-abi.sh is the same test for GCC 3.3.2 and GCC 16. The
# ext-*.c pair does the same for vectors, complex numbers and bit-fields.
# gcc/gcc is the reference.  A clang caller links with ld.lld and LLVM's
# runtimes, a GCC caller with GNU ld and libgcc, so each linker also reads
# the other compiler's objects.  Every program boots through FLASH, Grifo and init.app
# in wremu (emulator/difftest/run.py).
set -u

HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$(cd "${HERE}/../../../.." && pwd)
DT="${ROOT}/emulator/difftest"
GCC=${GCC:-${ROOT}/host-tools/toolchain-c33/work/install/bin}
LLVM=${LLVM:-${ROOT}/host-tools/toolchain-c33/work/llvm-build/bin}
RUNTIMES=${RUNTIMES:-${ROOT}/host-tools/toolchain-c33/work/llvm-runtimes}
WORK=${WORK:-/tmp/c33abi-llvm}
OPTS=${OPTS:--O2}

mkdir -p "${WORK}"

gcccc() { "${GCC}/c33-epson-elf-gcc" -mc33pe -mno-long-calls -w ${OPTS} "$@"; }
clangcc() { "${LLVM}/clang" --target=c33-unknown-elf -w ${OPTS} "$@"; }

build() {                       # build <name> <callee-cc> <caller-cc>
	local name=$test-$1 cee=$2 cer=$3
	${cee} -I"${DT}/runtime" -I"${HERE}" -c "${HERE}/${test}-callee.c" -o "${WORK}/${name}-callee.o" \
		2>"${WORK}/${name}.log" || { echo "${name}: callee compile failed"; return 1; }
	local mode=()
	if [ "$cer" = clangcc ]; then
		mode=(--llvm "${LLVM}" --llvm-runtimes "${RUNTIMES}")
	else
		mode=(--toolchain "${GCC}" --target-flags=-mno-long-calls
		      --extra-library "$(gcccc -print-libgcc-file-name)")
	fi
	DT_OPTS="${OPTS}" python3 "${DT}/run.py" --source "${HERE}/${test}-caller.c" \
		--target-only --work "${WORK}/${name}-grifo" "${mode[@]}" \
		--extra-object "${WORK}/${name}-callee.o" --output "${WORK}/${name}.out" \
		>>"${WORK}/${name}.log" 2>&1 \
		|| { echo "${name}: Grifo application failed (${WORK}/${name}.log)"; return 1; }
}

fail=0
for test in ${TESTS:-abi ext}; do
	build gccgcc gcccc gcccc || fail=1
	build clangclang clangcc clangcc || fail=1
	build gcccee-clangcer gcccc clangcc || fail=1
	build clangcee-gcccer clangcc gcccc || fail=1

	ref="${WORK}/${test}-gccgcc.out"
	n=$(wc -l < "${ref}" 2>/dev/null | tr -d ' ')
	echo "${test} reference (GCC 16 both halves): ${n:-0} values"
	[ "${n:-0}" -eq 0 ] && { echo "reference produced nothing -- harness is broken"; exit 2; }

	for name in clangclang gcccee-clangcer clangcee-gcccer; do
		if diff -q "${ref}" "${WORK}/${test}-${name}.out" >/dev/null 2>&1; then
			echo "  ${test} ${name}: ok"
		else
			echo "  ${test} ${name}: MISMATCH"
			diff "${ref}" "${WORK}/${test}-${name}.out" 2>&1 | head -10 | sed 's/^/      /'
			fail=1
		fi
	done
done

exit ${fail}
