# Vivado build of the KV260 WikiReader: block design, synthesis,
# implementation, and a bitstream for loading from Linux.
#
# Run from rtl/ (the RTL reads its memory images from rtl/build):
#   vivado -mode batch -source ../kv260/fpga/build.tcl -tclargs OUTPUT_DIR [MHZ [POST_ROUTE_GUARD_NS [WIDE_FETCH [PIPE_RAM_WRITE]]]]
#
# MHZ, 140 by default, is the WikiReader clock. The 16-bit timers count at
# the guest's 60 MHz MCLK whatever the clock.
#
# The PS configuration matters only for the PL interfaces it enables: the
# board's boot firmware has already set up the PS, and Linux loads this
# bitstream with the FPGA manager. HPM0 FPD reaches the fabric's registers
# at 0xa0000000, the fabric reaches the DDR through HP0 FPD, and the
# interrupt is pl_ps_irq0[0], GIC SPI 89.

set out [lindex $argv 0]
set mhz [expr {$argc > 1 ? [lindex $argv 1] : 140}]
set here [file dirname [file normalize [info script]]]
set kv [file dirname $here]
set rtl [pwd]
set part xck26-sfvc784-2LV-c
file mkdir $out
set_param general.maxThreads 6

create_project -force kv260-wikireader [file join $out project] -part $part
set_property target_language Verilog [current_project]
# The KV260 SOM board files (AMD's board store, xhub::install) carry the
# PS presets of the board's boot firmware.
set_property board_part xilinx.com:kv260_som:part0:1.4 [current_project]

set soc_files {
    c33_core.sv wikireader_boot_io.sv wikireader_console.sv wikireader_gpio.sv
    wikireader_spi.sv wikireader_flash.sv wikireader_timer16.sv wikireader_itc.sv
    wikireader_sd_dma.sv wikireader_reg_ram.sv wikireader_lcdc.sv
    wikireader_fabric.sv boards/tang_primer_20k/panel_480x272.sv
    build/primer-stock/flash_payload.sv wikireader_ctp.sv boards/tang_primer_20k/i2c_byte.sv
    boards/tang_primer_20k/gt911.sv boards/tang_primer_20k/touch_input.sv
    boards/tang_primer_20k/ddr3_cache.sv boards/tang_primer_20k/stock_soc.sv
}
set sources {}
foreach f $soc_files { lappend sources [file join $rtl $f] }
foreach f {kv260_sd_card.sv kv260_l2.sv kv260_uart.sv kv260_wikireader.sv} {
    lappend sources [file join $kv rtl $f]
}
add_files -norecurse $sources
add_files -norecurse [file join $kv rtl kv260_wikireader_bd.v]
add_files -norecurse [file join $rtl build c33_decode.svh]
set_property file_type {Verilog Header} [get_files c33_decode.svh]
set_property include_dirs [list [file join $rtl build]] [current_fileset]
update_compile_order -fileset sources_1

create_bd_design wr
set ps [create_bd_cell -type ip -vlnv xilinx.com:ip:zynq_ultra_ps_e ps]
apply_bd_automation -rule xilinx.com:bd_rule:zynq_ultra_ps_e -config {apply_board_preset 1} $ps
set_property -dict [list \
    CONFIG.PSU__USE__M_AXI_GP0 1 \
    CONFIG.PSU__USE__M_AXI_GP1 0 \
    CONFIG.PSU__USE__M_AXI_GP2 0 \
    CONFIG.PSU__USE__S_AXI_GP2 1 \
    CONFIG.PSU__MAXIGP0__DATA_WIDTH 128 \
    CONFIG.PSU__SAXIGP2__DATA_WIDTH 128 \
    CONFIG.PSU__USE__IRQ0 1 \
    CONFIG.PSU__FPGA_PL0_ENABLE 1 \
    CONFIG.PSU__CRL_APB__PL0_REF_CTRL__FREQMHZ 100 \
] $ps
source [file join $here fan.tcl]
add_files -fileset constrs_1 -norecurse [file join $here fan.xdc]
kv260_connect_fan $ps

set clk [create_bd_cell -type ip -vlnv xilinx.com:ip:clk_wiz clk]
set_property -dict [list \
    CONFIG.CLKOUT1_REQUESTED_OUT_FREQ $mhz \
    CONFIG.USE_LOCKED true \
    CONFIG.USE_RESET true \
    CONFIG.RESET_TYPE ACTIVE_LOW \
] $clk

set cpu_reset [create_bd_cell -type ip -vlnv xilinx.com:ip:proc_sys_reset cpu_reset]
set sc [create_bd_cell -type ip -vlnv xilinx.com:ip:smartconnect registers]
set_property -dict [list CONFIG.NUM_SI 1 CONFIG.NUM_MI 1 CONFIG.NUM_CLKS 1] $sc
set wr [create_bd_cell -type module -reference kv260_wikireader_bd wikireader]
set_property CONFIG.CLOCK_HZ [expr {round($mhz * 1000000)}] $wr
if {$argc > 3} { set_property CONFIG.WIDE_FETCH [lindex $argv 3] $wr }
if {$argc > 4} { set_property CONFIG.PIPE_RAM_WRITE [lindex $argv 4] $wr }

# Clocks: the PS's 100 MHz pl_clk0 feeds the clocking wizard, and its
# MHZ output runs the WikiReader, its registers and the DDR port, so the
# fabric has one clock domain. The PS crosses each port's clock itself.
connect_bd_net [get_bd_pins ps/pl_clk0] [get_bd_pins clk/clk_in1]
connect_bd_net [get_bd_pins clk/clk_out1] [get_bd_pins ps/maxihpm0_fpd_aclk] \
    [get_bd_pins ps/saxihp0_fpd_aclk] [get_bd_pins registers/aclk] \
    [get_bd_pins cpu_reset/slowest_sync_clk] [get_bd_pins wikireader/clk] \
    [get_bd_pins wikireader/axi_clk]
connect_bd_net [get_bd_pins ps/pl_resetn0] [get_bd_pins clk/resetn] \
    [get_bd_pins cpu_reset/ext_reset_in]
connect_bd_net [get_bd_pins clk/locked] [get_bd_pins cpu_reset/dcm_locked]
connect_bd_net [get_bd_pins cpu_reset/peripheral_aresetn] [get_bd_pins wikireader/resetn] \
    [get_bd_pins wikireader/axi_resetn]
connect_bd_net [get_bd_pins cpu_reset/interconnect_aresetn] [get_bd_pins registers/aresetn]
connect_bd_net [get_bd_pins wikireader/irq] [get_bd_pins ps/pl_ps_irq0]

connect_bd_intf_net [get_bd_intf_pins ps/M_AXI_HPM0_FPD] [get_bd_intf_pins registers/S00_AXI]
connect_bd_intf_net [get_bd_intf_pins registers/M00_AXI] [get_bd_intf_pins wikireader/s_axi]
connect_bd_intf_net [get_bd_intf_pins wikireader/m_axi] [get_bd_intf_pins ps/S_AXI_HP0_FPD]

assign_bd_address -target_address_space /ps/Data -offset 0xA0000000 -range 64K \
    [get_bd_addr_segs wikireader/s_axi/reg0]
assign_bd_address -target_address_space /wikireader/m_axi [get_bd_addr_segs ps/SAXIGP2/*]
validate_bd_design
save_bd_design

# Synthesize the block design with the top level. Synthesis runs in the
# run directory, where a copy of the memory images resolves the RTL's
# relative $readmemh paths. A symbolic link to rtl/build would be followed
# by create_project -force, which empties the link's target.
set bd [get_files wr.bd]
set_property synth_checkpoint_mode None $bd
generate_target all $bd
make_wrapper -files $bd -top -import
update_compile_order -fileset sources_1
set_property top wr_wrapper [current_fileset]
set run_dir [file join $out project kv260-wikireader.runs synth_1]
file mkdir [file join $run_dir build primer-stock]
foreach image [glob [file join $rtl build primer-stock *.hex]] {
    file copy -force $image [file join $run_dir build primer-stock]
}
set_property STEPS.SYNTH_DESIGN.ARGS.FLATTEN_HIERARCHY rebuilt [get_runs synth_1]
set_property STEPS.PHYS_OPT_DESIGN.IS_ENABLED true [get_runs impl_1]
launch_runs synth_1 -jobs 6
wait_on_run synth_1
if {[get_property PROGRESS [get_runs synth_1]] != "100%"} { error "synthesis failed" }
launch_runs impl_1 -jobs 6
wait_on_run impl_1
if {[get_property PROGRESS [get_runs impl_1]] != "100%"} { error "implementation failed" }
open_run impl_1
# Add a temporary setup guard band so post-route optimization also works on
# paths that meet the nominal clock. Restore nominal sign-off constraints.
if {$argc > 2 && [lindex $argv 2] > 0} {
    set wr_clock [get_clocks clk_out1_wr_clk_0]
    set_clock_uncertainty -setup [lindex $argv 2] $wr_clock
    phys_opt_design -directive AggressiveExplore
    set_clock_uncertainty -setup 0.0 $wr_clock
    write_checkpoint -force [file join $out optimized.dcp]
}
report_route_status -file [file join $out route.rpt]
report_io -file [file join $out io.rpt]
kv260_check_fan
report_utilization -file [file join $out utilization.rpt]
report_timing_summary -max_paths 20 -file [file join $out timing.rpt]
set wns [get_property SLACK [get_timing_paths -setup -max_paths 1]]
set whs [get_property SLACK [get_timing_paths -hold -max_paths 1]]
puts "TIMING setup slack $wns ns, hold slack $whs ns"
if {$wns < 0 || $whs < 0} {error "Timing failed; see $out/timing.rpt"}
write_bitstream -force [file join $out kv260-wikireader.bit]
# The FPGA manager loads the bitstream in bootgen's byte order.
set bif [open [file join $out kv260-wikireader.bif] w]
puts $bif "all: { [file join $out kv260-wikireader.bit] }"
close $bif
# Keep launcher diagnostics visible and check the process exit status.
puts [exec bootgen -arch zynqmp -image [file join $out kv260-wikireader.bif] -process_bitstream bin -w 2>@1]
puts "BUILD DONE"
