#!/bin/sh
# Fits c33_core alone into the EP1C12Q240C8 with Quartus II 11.0 in the
# quartus11 VM and prints the logic element count and fmax.
# Outputs go to /private/tmp/q11/work/core-fit.
set -eu

here=$(cd "$(dirname "$0")" && pwd)
rtl=$(cd "$here/../.." && pwd)
vm=${QUARTUS_VM:-quartus11}
out=/private/tmp/q11/work/core-fit

make -s -C "$rtl" build/c33_decode.svh
rm -rf "$out"
mkdir -p "$out"
cp "$rtl/c33_core.sv" "$rtl/c33_float.sv" "$rtl/build/c33_decode.svh" \
   "$here/core_fit.v" "$here/core_fit.sdc" "$here/core_fit.tcl" "$out/"

limactl shell --workdir "$out" "$vm" -- sh -c \
    "nice -n 19 $here/quartus/q11 quartus_sh -t core_fit.tcl > build.log 2>&1"
grep -E 'Total logic elements|Total memory bits' "$out/core_fit.fit.summary"
awk '/; Fmax Summary/ {f = 1} f && /MHz/ {print "Fmax: " $2 " MHz"; exit}' \
    "$out/core_fit.sta.rpt"
