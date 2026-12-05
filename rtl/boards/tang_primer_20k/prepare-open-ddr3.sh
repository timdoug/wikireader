#!/bin/sh
set -eu
checkout=${1:?Set OPEN_DDR3_SOURCE to the misc-verilog-cores checkout}
out=${2:?supply a staging directory}
board_dir=$(cd "$(dirname "$0")" && pwd)
mkdir -p "$out"
git -C "$checkout" archive de7e454a00e9e4a1b3c1a36abd75f550c6450fed LICENSE rtl bench/arch/gw2a_prim_sim.v synth/gowin-ddr3-test > "$out/source.tar"
tar -xf "$out/source.tar" -C "$out"
(cd "$out" && patch -s -p1 < "$board_dir/ddr3-lite-dock.patch")
