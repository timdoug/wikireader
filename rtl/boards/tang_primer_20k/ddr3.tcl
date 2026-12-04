set vendor $::env(PRIMER_DDR3_VENDOR)
set sources $::env(PRIMER_DDR3_SOURCE)
set_device -name GW2A-18C GW2A-LV18PG256C8/I7
set_option -top_module wikireader_primer20k_ddr3
set_option -synthesis_tool gowinsynthesis
set_option -verilog_std sysv2017
set_option -use_sspi_as_gpio 1
set_option -include_path [file normalize build]
set_option -output_base_name primer-stock-ddr3
# The default router left unrouted nets on GW2A-18C in Gowin 1.9.10.03.
set_option -route_option 2
set_option -route_maxfan 60
# Placement option 1 routed the same netlist at 61.4 MHz (CPU) and
# 108.2 MHz (DDR3 application clock) against 60.1 and 99.7 with option 0.
set place 1
if {[info exists ::env(PRIMER_DDR3_PLACE)]} {
    set place $::env(PRIMER_DDR3_PLACE)
}
set_option -place_option $place
foreach source [split $::env(PRIMER_DDR3_RTL)] {
    add_file -type verilog [file join $sources $source]
}
add_file -type verilog ddr3_top.sv
add_file -type verilog [file join $vendor gowin_rpll gowin_rpll.v]
add_file -type verilog [file join $vendor ddr3_memory_interface ddr3_memory_interface.v]
add_file -type cst primer-stock-ddr3.cst
# PRIMER_DDR3_SDC names other constraints, such as a tighter clock for a
# headroom measurement.
if {[info exists ::env(PRIMER_DDR3_SDC)]} {
    add_file -type sdc $::env(PRIMER_DDR3_SDC)
} else {
    add_file -type sdc [file join $sources boards tang_primer_20k ddr3.sdc]
}
# PRIMER_DDR3_RUN=syn stops after synthesis.
if {[info exists ::env(PRIMER_DDR3_RUN)]} {
    run $::env(PRIMER_DDR3_RUN)
} else {
    run all
}
