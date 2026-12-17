#!/bin/sh
# Probe the open toolchain's DDR3 I/O support. Run from rtl/.
set -eu

device=GW2A-LV18PG256C8/I7
family=GW2A-18C

board_dir=$(cd "$(dirname "$0")" && pwd)
mode=${1:-}
pack_option=
case "$mode" in
    lite)
        repo=$(cd "${2:?supply the misc-verilog-cores checkout}" && pwd)
        out=build/open-ddr3-test/lite
        mkdir -p "$out/src"
        cd "$out"
        "$board_dir/prepare-open-ddr3.sh" "$repo" src
        cp src/synth/gowin-ddr3-test/gowin-ddr3-test.cst pins.cst
        python3 - <<'PYTHON'
from pathlib import Path
from xml.etree import ElementTree

project = Path('src/synth/gowin-ddr3-test/gowin-ddr3-test.gprj')
root = ElementTree.parse(project)
sources = [project.parent / entry.attrib['path'] for entry in root.findall('.//File')
           if entry.attrib['path'].endswith('.v') and entry.get('enable') == '1']
includes = ['-I' + str(path) for path in sorted(Path('src/rtl').iterdir()) if path.is_dir()]
args = ' '.join([*includes, *map(str, sources)])
Path('synth.ys').write_text(
    f'read_verilog -sv -defer {args}\n'
    'synth_gowin -family gw2a -top usb_ddr3_top -json synth.json\n')
PYTHON
        yosys -Q -l synth.log -s synth.ys
        # Constrain the internal clock nets after the input buffers.
        cat > clocks.sdc <<'CLOCKS'
create_clock -period 37.037 [get_nets ddr_core_inst.osc_in]
create_clock -period 16.667 [get_nets U_USB1.U_RESET1.ulpi_clk]
create_clock -period 10.217 [get_nets U_USB1.osc_in]
create_clock -period 5.109 [get_nets ddr_core_inst.U_PHY1.clk_ddr]
CLOCKS
        set -- --sdc clocks.sdc
        pack_option=--sspi_as_gpio
        ;;
    controller|reference)
        pack_option=--sspi_as_gpio
        src=$(cd "${2:?supply the ddr3-tang-primer-20k checkout}/src" && pwd)
        out=build/open-ddr3-test/$mode
        mkdir -p "$out"
        cd "$out"

        # Equivalent sized casts and MSB-first packed argument for Yosys's
        # Verilog frontend. Keep the real DLL, both DQS lanes and DDR SERDES.
        sed -e "s/FIVEB'(/5'(/g" -e "s/NIB'(/4'(/g" -e "s/BYTE'(/8'(/g" \
            "$src/ddr3_controller.v" > ddr3_controller.v
        sed 's/{>>{a}}/a/g' "$src/print.v" > print.v
        cp "$src/uart_tx_V2.v" "$src/gowin_rpll/gowin_rpll.v" .
        # The upstream test exports extra debug LEDs and an unused switch.
        # Only expose the Dock LEDs; retain the UART and the memory test.
        sed -e '/^    input d7,/d' -e '/output \[7:0\] led2,/d' \
            -e 's/output \[7:0\] led,/output [1:0] led,/' \
            -e '/^assign led2 =/d' -e 's/^assign led = .*/assign led = ~{error_bit, read_calib_done};/' \
            -e "s/NIB'(/4'(/g" "$src/ddr3_top.v" > ddr3_top.v

        # nextpnr places the PLL itself. Add the module's chip-select pin,
        # which is absent from the original demo's pin constraints.
        sed -e 's/"sys_resetn" T2/"sys_resetn" T10/' \
            -e 's/"sys_resetn" PULL_MODE=NONE/"sys_resetn" IO_TYPE=LVCMOS33 PULL_MODE=UP/' \
            -e '/"led/d' -e '/"d7"/d' -e '/^INS_LOC /d' "$src/tang20k.cst" > pins.cst
        cat >> pins.cst <<'PINS'

IO_LOC "DDR3_nCS" P5;
IO_PORT "DDR3_nCS" IO_TYPE=SSTL15 PULL_MODE=NONE DRIVE=8 BANK_VCCIO=1.5;
IO_LOC "led[0]" L16;
IO_LOC "led[1]" N16;
IO_PORT "led[0]" IO_TYPE=LVCMOS33;
IO_PORT "led[1]" IO_TYPE=LVCMOS33;
PINS
        if [ "$mode" = reference ]; then
            cp "$src/ddr3.sdc" .
            exec "${APICULA_PYTHON:-tabbypy3}" "$board_dir/ddr3_fuses.py" reference
        fi
        set --
        yosys -Q -l synth.log -p 'read_verilog -sv gowin_rpll.v uart_tx_V2.v ddr3_controller.v ddr3_top.v; synth_gowin -family gw2a -top ddr3_top -json synth.json'
        ;;
    vref)
        set --
        out=build/open-ddr3-test/vref
        mkdir -p "$out"
        cd "$out"
        # Isolate the receive threshold on one data pin in each DDR3 bank, independently
        # of the controller, serializer and strobe-placement requirements.
        cat > input.v <<'RTL'
module sstl(input clk, input dq0, input dq15, output reg led);
    always @(posedge clk)
        led <= dq0 ^ dq15;
endmodule
RTL
        cat > pins.cst <<'PINS'
IO_LOC "clk" H11;
IO_PORT "clk" IO_TYPE=LVCMOS33;
IO_LOC "dq15" M2;
IO_PORT "dq15" IO_TYPE=SSTL15 PULL_MODE=NONE VREF=INTERNAL BANK_VCCIO=1.5;
IO_LOC "dq0" G5;
IO_PORT "dq0" IO_TYPE=SSTL15 PULL_MODE=NONE VREF=INTERNAL BANK_VCCIO=1.5;
IO_LOC "led" L16;
IO_PORT "led" IO_TYPE=LVCMOS33;
PINS
        yosys -Q -l synth.log -p 'read_verilog input.v; synth_gowin -family gw2a -top sstl -json synth.json'
        ;;
    *)
        echo "Usage: $0 controller CHECKOUT | reference CHECKOUT | lite CHECKOUT | vref" >&2
        exit 2
        ;;
esac

nextpnr-himbaechel --device "$device" --vopt "family=$family" --vopt cst=pins.cst \
    "$@" --json synth.json --write routed.json --log route.log
image=$(mktemp ./packing.XXXXXX)
trap 'rm -f "$image"' EXIT
if ! gowin_pack $pack_option -d "$family" -o "$image" routed.json >pack.log 2>&1; then
    cat pack.log >&2
    exit 1
fi
cat pack.log
if grep -Fiq 'VREF is not supported' pack.log; then
    exit 1
fi
if [ "$mode" = vref ] || [ "$mode" = lite ]; then
    "${APICULA_PYTHON:-tabbypy3}" "$board_dir/ddr3_fuses.py" "$mode" "$image"
fi
mv "$image" probe.fs
