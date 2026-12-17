#!/bin/sh
# End-to-end flashing test without a board: ROM model -> RAM flasher ->
# backup of the stock flash -> write of the open firmware -> reset.
# Needs ../../build.sh and ../build.sh; works in $BL702_WORK/sim/flash.
set -eu
here=$(cd "$(dirname "$0")" && pwd)
work=${BL702_WORK:-/tmp/bl702-fw}
dev=/tmp/bl702-simdev
tool="$here/../../tools/bl702_flash.py"
flasher="$work/out/bl702_flasher_bl702.bin"
image=${IMAGE:-$work/out/dirtyjtag_bl702_flash.bin}
out="$work/sim/flash"
rm -rf "$dev" "$out" && mkdir -p "$dev" "$out"
cd "$out"
# "Stock" flash: 512 KB of fixed pseudo-random bytes
python3 -I -c "import random; r=random.Random(702); open('flash.bin','wb').write(bytes(r.randrange(256) for _ in range(512*1024)))"
cp flash.bin stock.bin
python3 -I "$here/rom_sim.py" "$dev/usbmodemROM" flash.bin "$flasher" "$work/sim/isp_host" "$dev/usbmodemFLASHER" 2> sim.log &
sim=$!
trap 'kill $sim 2>/dev/null || true' EXIT
while [ ! -e "$dev/usbmodemROM" ]; do sleep 0.05; done
python3 -I "$tool" rom-info "$dev/usbmodemROM"
fport=$(python3 -I "$tool" load "$dev/usbmodemROM" "$flasher" --port-glob "$dev/usbmodem*" | tail -1)
echo "flasher on $fport"
python3 -I "$tool" info "$fport"
python3 -I "$tool" backup "$fport" backup.bin
cmp backup.bin stock.bin && echo "backup matches the stock flash"
python3 -I "$tool" write "$fport" "$image"
python3 -I "$tool" reset "$fport"
wait $sim || true
cat sim.log
n=$(stat -f %z "$image")
python3 -I -c "import sys; i=open(sys.argv[1],'rb').read(); assert open('flash.bin','rb').read()[:len(i)]==i" "$image" && echo "flash holds the image at 0x0"
end=$(( (n + 4095) / 4096 * 4096 ))
python3 -I -c "
import sys
f=open('flash.bin','rb').read(); s=open('stock.bin','rb').read(); end=$end; n=$n
assert all(b==0xff for b in f[n:end]), 'erased tail not 0xff'
assert f[end:]==s[end:], 'flash beyond the image changed'
print('erased tail is 0xff, flash beyond 0x%x untouched' % end)"
python3 -I "$here/../../tools/bl702_header.py" flash.bin | grep -E 'flash_crc_ok|clk_crc_ok|img_len'
