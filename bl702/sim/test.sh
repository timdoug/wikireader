#!/bin/sh
# Run every simulation without a board (../fetch.sh, ../build.sh and
# ./build.sh first):
#
#   1. flasher SHA-256 against Python hashlib
#   2. CDC bridge: upstream uart_bridge.c must fail the console model, the
#      patched one must pass it
#   3. openFPGALoader --detect through the simulated dirtyjtag finds the GW2A-18
#   4. an SRAM load of FS shifts exactly the bitstream bits (FS defaults to
#      rtl/build/primer-open-ddr3/wikireader.fs; build it or point FS at another .fs)
#   5. flash/run.sh: ROM model -> flasher -> backup -> write -> reset
set -e
here=$(cd "$(dirname "$0")" && pwd)
work=${BL702_WORK:-/tmp/bl702-fw}
sim="${work}/sim"
FS=${FS:-${here}/../../rtl/build/primer-open-ddr3/wikireader.fs}

note() { printf '==> %s\n' "$*"; }

note "SHA-256"
"${sim}/sha_check" | python3 -I -c '
import hashlib, sys
buf = bytes((((i * 2654435761) & 0xffffffff) >> 13) & 0xff for i in range(200000))
n = 0
for line in sys.stdin:
    length, digest = line.split()
    assert hashlib.sha256(buf[:int(length)]).hexdigest() == digest, length
    n += 1
print(f"{n} lengths match hashlib")'

note "CDC bridge against the 57600 8N1 console model"
if "${sim}/uart_test_orig" > "${sim}/uart_test_orig.log"; then
	echo "upstream uart_bridge.c passed; the model no longer detects the upstream bugs" >&2
	exit 1
fi
echo "upstream: $(tail -1 "${sim}/uart_test_orig.log")"
"${sim}/uart_test_fixed" | tail -2

note "openFPGALoader --detect"
"${here}/ofl.sh" -c dirtyJtag --detect 2>&1 | grep -E 'idcode|model'
"${here}/ofl.sh" -c dirtyJtag --detect 2>&1 | grep -q 'idcode 0x81b' ||
	{ echo "GW2A-18 not detected" >&2; exit 1; }

note "SRAM load of $(basename "${FS}")"
[ -f "${FS}" ] || { echo "${FS} is missing" >&2; exit 1; }
rm -f "${sim}/bits.txt"
SIM_BITLOG="${sim}/bits.txt" "${here}/ofl.sh" -c dirtyJtag -m "${FS}" 2>&1 |
	tr '\r' '\n' | grep -oE 'sim: .*' || true
grep -v '^//' "${FS}" | tr -d '\r\n' > "${sim}/fsbits.txt"
cmp "${sim}/fsbits.txt" "${sim}/bits.txt"
echo "bit-exact: $(wc -c < "${sim}/bits.txt" | tr -d ' ') bits"

note "flashing through the ROM model"
"${here}/flash/run.sh"
