#!/bin/sh
# Builds the OneChipBook-12 bitstream with Quartus II 11.0 in the quartus11
# VM (quartus/setup-vm.sh) and prints the resource use and timing:
#   board.sh        synthesis, fit, timing and the EPCS image
#   board.sh map    synthesis only in work/board-map
#   board.sh quick  single fast fit and timing in work/board-quick
# Output: /private/tmp/q11/work/board/onechipbook12.{sof,pof,rpd}.
set -eu
here=$(cd "$(dirname "$0")" && pwd)
rtl=$(cd "$here/../.." && pwd)
out=/private/tmp/q11/work/board
case "${1:-}" in
    "") ;;
    map) out=$out-map ;;
    quick) out=$out-quick ;;
    *) echo "Usage: $0 [map|quick]" >&2; exit 2 ;;
esac
make -s -C "$rtl" build/c33_decode.svh build/primer-stock/boot-cache.hex build/primer-stock/ram.hex
rm -rf "$out"
mkdir -p "$out/build/primer-stock"
cd "$rtl"
cp c33_core_mc.sv wikireader_boot_io.sv wikireader_console.sv wikireader_gpio.sv \
    wikireader_spi.sv wikireader_timer16.sv wikireader_watchdog.sv wikireader_itc.sv wikireader_sd_dma.sv \
    wikireader_reg_ram.sv wikireader_lcdc.sv wikireader_fabric.sv wikireader_sdram.sv \
    wikireader_sdram_system.sv wikireader_ctp.sv wikireader_row_scanner.sv wikireader_video_rows.sv \
    build/c33_decode.svh "$out/"
cp build/primer-stock/boot.hex build/primer-stock/boot-cache.hex build/primer-stock/ram.hex "$out/build/primer-stock/"
cp "$here"/epcs_flash.sv "$here"/vga_1024x768.sv "$here"/keyboard.sv "$here"/lane_ram.sv \
    "$here"/system.sv "$here"/top.sv "$here"/board.sdc "$here"/board.tcl "$out/"
limactl shell --workdir "$out" quartus11 -- sh -c \
    "nice -n 19 $here/quartus/q11 quartus_sh -t board.tcl ${1:-} > build.log 2>&1"
if [ "${1:-}" = map ]; then
    # Quartus 11 counts register-only cells separately before packing.
    # Count LUT-only and LUT/register cells once at the hierarchy root.
    awk -F ' *; *' '
        $2 == "Compilation Hierarchy Node" {
            table = ($8 == "LUT-Only LCs" && $10 == "LUT/Register LCs")
        }
        table && $2 == "|onechipbook12_top" {
            lut = $8 + $10
            printf "Mapped LUTs     %d / 12060 (%.1f%%)\n", lut, 100 * lut / 12060
            printf "LC registers    %d\nMemory bits     %d\n", $4, $5
            printf "Before packing  %d cells (%d register-only)\n", $3, $9
            found = 1
        }
        END { if (!found) exit 1 }
    ' "$out/onechipbook12.map.rpt" || cat "$out/onechipbook12.map.summary"
    exit
fi
grep -h "Total logic elements\|Total memory bits\|Total PLLs\|Total pins" "$out/onechipbook12.fit.summary" || true
# The bit count hides partially filled M4Ks. LAB occupancy also shows how
# much room the fitter has to place logic that needs to stay together.
awk -F ' *; *' '$2 == "Total LABs" || $2 == "M4Ks" || $2 == "Average interconnect usage (total/H/V)" {
    print $2, ":", $3
}' "$out/onechipbook12.fit.rpt"
grep -A5 '^; Fmax Summary' "$out/onechipbook12.sta.rpt" || true
awk '/^Type  : (Setup|Hold) / {check = $3 " " $4}
     /^Slack :/ && check {print check, "slack", $3, "ns"; check = ""}' "$out/onechipbook12.sta.summary"
