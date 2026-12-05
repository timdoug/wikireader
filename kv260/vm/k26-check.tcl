# Licence and device check: builds an 8-bit counter for the KV260's K26
# part through synthesis, implementation and bitstream.  kv260/vm/run.sh vivado -mode batch -nojournal -nolog \
#     -source kv260/vm/k26-check.tcl
set dir [file join /tmp/kv260-vivado k26-check]
file mkdir $dir
set f [open [file join $dir counter.v] w]
puts $f {module counter(input clk, output reg [7:0] q);
always @(posedge clk) q <= q + 1;
endmodule}
close $f
read_verilog [file join $dir counter.v]
synth_design -top counter -part xck26-sfvc784-2LV-c
report_utilization -file [file join $dir util.rpt]
# The ports are left unplaced; the bitstream only proves the flow.
set_property SEVERITY Warning [get_drc_checks {NSTD-1 UCIO-1}]
opt_design
place_design
route_design
write_bitstream -force [file join $dir counter.bit]
puts "K26 CHECK PASSED"
