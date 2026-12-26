#!/bin/sh
# Builds the OneChipBook-12 bitstream with Quartus II 11.0 in the quartus11
# VM (quartus/setup-vm.sh) and prints the resource use and timing:
#   board.sh        synthesis, fit, timing and the EPCS image
#   board.sh map    synthesis only
# Output: /private/tmp/q11/work/board/onechipbook12.{sof,pof,rpd}.
set -eu
here=$(cd "$(dirname "$0")" && pwd)
rtl=$(cd "$here/../.." && pwd)
out=/private/tmp/q11/work/board
make -s -C "$rtl" build/c33_decode.svh build/primer-stock/boot.hex build/primer-stock/ram.hex
rm -rf "$out"
mkdir -p "$out/build/primer-stock"
cd "$rtl"
cp c33_core_mc.sv wikireader_boot_io.sv wikireader_console.sv wikireader_gpio.sv \
    wikireader_spi.sv wikireader_timer16.sv wikireader_itc.sv wikireader_sd_dma.sv \
    wikireader_reg_ram.sv wikireader_ps2_port.sv wikireader_lcdc.sv wikireader_fabric.sv wikireader_sdram.sv \
    wikireader_sdram_system.sv wikireader_ctp.sv wikireader_row_scanner.sv \
    build/c33_decode.svh "$out/"
cp build/primer-stock/boot.hex build/primer-stock/ram.hex "$out/build/primer-stock/"
cp "$here"/epcs_flash.sv "$here"/vga_1024x768.sv "$here"/keyboard.sv "$here"/lane_ram.sv \
    "$here"/system.sv "$here"/top.sv "$here"/board.sdc "$here"/board.tcl "$out/"
limactl shell --workdir "$out" quartus11 -- sh -c \
    "nice -n 19 $here/quartus/q11 quartus_sh -t board.tcl ${1:-} > build.log 2>&1"
if [ "${1:-}" = map ]; then
    grep -h "Total logic elements\|Total registers\|Total memory bits" "$out/onechipbook12.map.summary"
    exit
fi
grep -h "Total logic elements\|Total memory bits\|Total PLLs\|Total pins" "$out/onechipbook12.fit.summary" || true
grep -A3 "Fmax Summary" "$out/onechipbook12.sta.rpt" | head -12 || true
grep -B1 -A4 "Slow Model Setup Summary" "$out/onechipbook12.sta.rpt" | head -12 || true
