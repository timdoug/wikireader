# Vivado build of the C33 Linux machine (kv260/rtl/kv260_c33_linux.sv):
# block design, synthesis, implementation, and a bitstream for loading from
# Linux.
#
# Run from rtl/:
#   vivado -mode batch -source ../kv260/fpga/linux.tcl -tclargs OUTPUT_DIR [MHZ GUARD_NS INDEX_BITS CORES SMP_I_BITS SMP_D_BITS L2_SET_BITS I_ULTRA D_ULTRA]
#
# MHZ, 175 by default, is the machine's clock. The 16-bit timers count at
# the guest's 60 MHz MCLK whatever the clock. GUARD_NS adds temporary
# setup uncertainty during post-route optimization. Zero skips the pass.
# INDEX_BITS selects the single-core L1 size. For 2 or 4 cores,
# SMP_I_BITS and SMP_D_BITS select log2(lines) per private L1.
# L2_SET_BITS selects log2(sets) of the second-level cache: 13 is 2 MiB.
# I_ULTRA and D_ULTRA move the lines of the private caches to UltraRAM.
#
# The PS configuration matters only for the PL interfaces it enables: the
# board's boot firmware has already set up the PS, and Linux loads this
# bitstream with the FPGA manager. HPM0 FPD reaches the machine's registers
# at 0xa0000000 and the guest RAM window at 0x400000000; the machine reaches
# the DDR through HP0 FPD; the interrupt is pl_ps_irq0[0], GIC SPI 89.

set out [lindex $argv 0]
set mhz [expr {$argc > 1 ? [lindex $argv 1] : 175}]
set guard [expr {$argc > 2 ? [lindex $argv 2] : 0.5}]
set index_bits [expr {$argc > 3 ? [lindex $argv 3] : 13}]
set cores [expr {$argc > 4 ? [lindex $argv 4] : 1}]
set ibits [expr {$argc > 5 ? [lindex $argv 5] : 11}]
set dbits [expr {$argc > 6 ? [lindex $argv 6] : 10}]
set l2bits [expr {$argc > 7 ? [lindex $argv 7] : 13}]
set iultra [expr {$argc > 8 ? [lindex $argv 8] : 0}]
set dultra [expr {$argc > 9 ? [lindex $argv 9] : 0}]
if {$cores ni {1 2 4}} { error "CORES must be 1, 2 or 4" }
set here [file dirname [file normalize [info script]]]
set kv [file dirname $here]
set rtl [file join [file dirname $kv] rtl]
set part xck26-sfvc784-2LV-c
file mkdir $out
set_param general.maxThreads 6

create_project -force kv260-c33-linux [file join $out project] -part $part
set_property target_language Verilog [current_project]
set_property board_part xilinx.com:kv260_som:part0:1.4 [current_project]

set sources {}
foreach f {
    c33_core.sv c33_float.sv c33_vector.sv c33_mmu.sv wikireader_timer16.sv wikireader_itc.sv
    wikireader_reg_ram.sv
    boards/tang_primer_20k/ddr3_cache.sv
} {
    lappend sources [file join $rtl $f]
}
foreach f {kv260_l2.sv kv260_linux_console.sv kv260_linux_io.sv kv260_smp.sv kv260_c33_linux.sv} {
    lappend sources [file join $kv rtl $f]
}
add_files -norecurse $sources
add_files -norecurse [file join $kv rtl kv260_c33_linux_bd.v]
add_files -norecurse [file join $rtl build c33_decode.svh]
set_property file_type {Verilog Header} [get_files c33_decode.svh]
set_property include_dirs [list [file join $rtl build]] [current_fileset]
update_compile_order -fileset sources_1

create_bd_design c33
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

set clk [create_bd_cell -type ip -vlnv xilinx.com:ip:clk_wiz clk]
# pl_clk0 is already buffered and constrained by the PS. Tell the wizard
# to inherit that clock and keep its 100 ps jitter at the source.
set_property -dict [list \
    CONFIG.PRIM_SOURCE No_buffer \
    CONFIG.CLKOUT1_REQUESTED_OUT_FREQ $mhz \
    CONFIG.USE_LOCKED true \
    CONFIG.USE_RESET true \
    CONFIG.RESET_TYPE ACTIVE_LOW \
] $clk
add_files -fileset constrs_1 -norecurse [file join $here linux.xdc]
set_property PROCESSING_ORDER LATE [get_files linux.xdc]

set cpu_reset [create_bd_cell -type ip -vlnv xilinx.com:ip:proc_sys_reset cpu_reset]
# Keep the full HPM0 width through the crossbar. Each guest window
# beat matches one L1 line. The register block selects its own lanes.
set ports [create_bd_cell -type ip -vlnv xilinx.com:ip:axi_interconnect:2.1 ports]
set_property -dict [list CONFIG.NUM_SI 1 CONFIG.NUM_MI 2 CONFIG.STRATEGY 1 \
    CONFIG.ENABLE_ADVANCED_OPTIONS 1 CONFIG.XBAR_DATA_WIDTH 128] $ports
set machine [create_bd_cell -type module -reference kv260_c33_linux_bd machine]
set_property CONFIG.CLOCK_HZ [expr {round($mhz * 1000000)}] $machine
set_property CONFIG.CACHE_INDEX_BITS $index_bits $machine
set_property CONFIG.CORES $cores $machine
set_property CONFIG.SMP_I_BITS $ibits $machine
set_property CONFIG.SMP_D_BITS $dbits $machine
set_property CONFIG.L2_SET_BITS $l2bits $machine
set_property CONFIG.SMP_I_ULTRA $iultra $machine
set_property CONFIG.SMP_D_ULTRA $dultra $machine

# One clock: the PS's 100 MHz pl_clk0 feeds the clocking wizard, and the
# wizard's MHZ output runs the machine and every port. The PS crosses each port's
# clock itself.
connect_bd_net [get_bd_pins ps/pl_clk0] [get_bd_pins clk/clk_in1]
connect_bd_net [get_bd_pins clk/clk_out1] [get_bd_pins ps/maxihpm0_fpd_aclk] \
    [get_bd_pins ps/saxihp0_fpd_aclk] [get_bd_pins ports/ACLK] \
    [get_bd_pins ports/S00_ACLK] [get_bd_pins ports/M00_ACLK] [get_bd_pins ports/M01_ACLK] \
    [get_bd_pins cpu_reset/slowest_sync_clk] [get_bd_pins machine/clk]
connect_bd_net [get_bd_pins ps/pl_resetn0] [get_bd_pins clk/resetn] \
    [get_bd_pins cpu_reset/ext_reset_in]
connect_bd_net [get_bd_pins clk/locked] [get_bd_pins cpu_reset/dcm_locked]
connect_bd_net [get_bd_pins cpu_reset/peripheral_aresetn] [get_bd_pins machine/resetn]
connect_bd_net [get_bd_pins cpu_reset/interconnect_aresetn] [get_bd_pins ports/ARESETN] \
    [get_bd_pins ports/S00_ARESETN] [get_bd_pins ports/M00_ARESETN] [get_bd_pins ports/M01_ARESETN]
connect_bd_net [get_bd_pins machine/irq] [get_bd_pins ps/pl_ps_irq0]

connect_bd_intf_net [get_bd_intf_pins ps/M_AXI_HPM0_FPD] [get_bd_intf_pins ports/S00_AXI]
connect_bd_intf_net [get_bd_intf_pins ports/M00_AXI] [get_bd_intf_pins machine/s_axi]
connect_bd_intf_net [get_bd_intf_pins ports/M01_AXI] [get_bd_intf_pins machine/g_axi]
connect_bd_intf_net [get_bd_intf_pins machine/m_axi] [get_bd_intf_pins ps/S_AXI_HP0_FPD]

assign_bd_address -target_address_space /ps/Data -offset 0xA0000000 -range 64K \
    [get_bd_addr_segs machine/s_axi/reg0]
assign_bd_address -target_address_space /ps/Data -offset 0x400000000 -range 4G \
    [get_bd_addr_segs machine/g_axi/reg0]
assign_bd_address -target_address_space /machine/m_axi [get_bd_addr_segs ps/SAXIGP2/*]
validate_bd_design
# Apply the override after PL0's 99.999 MHz metadata has propagated.
# Otherwise validation drops it and selects a ratio about 200 ppm fast.
# The quad's clock is an exact ratio of PL0 where one exists: a VCO at
# ten times the clock, in steps of 12.5 MHz from 0.8 to 1.6 GHz, divided
# by ten. 155 MHz is 31/20 of PL0, with a 1.55 GHz VCO.
set exact [expr {$cores == 4 && $mhz >= 80 && $mhz <= 160 && fmod($mhz * 8, 10) == 0}]
if {$exact} {
    set_property -dict [list \
        CONFIG.OVERRIDE_MMCM true \
        CONFIG.MMCM_DIVCLK_DIVIDE 1 \
        CONFIG.MMCM_CLKFBOUT_MULT_F [format %.3f [expr {$mhz / 10.0}]] \
        CONFIG.MMCM_CLKOUT0_DIVIDE_F 10.000 \
    ] $clk
    validate_bd_design
    if {![get_property CONFIG.OVERRIDE_MMCM $clk]} {
        error "Clock wizard dropped the $mhz MHz divider"
    }
}
save_bd_design

set bd [get_files c33.bd]
set_property synth_checkpoint_mode None $bd
generate_target all $bd
make_wrapper -files $bd -top -import
update_compile_order -fileset sources_1
set_property top c33_wrapper [current_fileset]
set_property STEPS.SYNTH_DESIGN.ARGS.FLATTEN_HIERARCHY rebuilt [get_runs synth_1]
set_property strategy Performance_Explore [get_runs impl_1]
set_property STEPS.PHYS_OPT_DESIGN.IS_ENABLED true [get_runs impl_1]
launch_runs synth_1 -jobs 6
wait_on_run synth_1
if {[get_property PROGRESS [get_runs synth_1]] != "100%"} { error "synthesis failed" }
launch_runs impl_1 -jobs 6
wait_on_run impl_1
if {[get_property PROGRESS [get_runs impl_1]] != "100%"} { error "implementation failed" }
open_run impl_1
set cpu_clock [get_clocks -of_objects [get_pins c33_i/clk/inst/mmcme4_adv_inst/CLKOUT0]]
if {[get_property MASTER_CLOCK $cpu_clock] ne "clk_pl_0"} {
    error "Expected the PS clock to drive the C33 clock"
}
# As in build.tcl, use the extra setup uncertainty only during optimization.
if {$guard > 0} {
    set_clock_uncertainty -setup $guard $cpu_clock
    phys_opt_design -directive AggressiveExplore
    set_clock_uncertainty -setup 0.0 $cpu_clock
}
source [file join $here fan.tcl]
kv260_route_linux_fan [file join $here fan.xdc]
write_checkpoint -force [file join $out optimized.dcp]
report_route_status -file [file join $out route.rpt]
report_io -file [file join $out io.rpt]
kv260_check_fan
report_clocks -file [file join $out clocks.rpt]
report_utilization -file [file join $out utilization.rpt]
report_utilization -hierarchical -file [file join $out hierarchy.rpt]
report_timing_summary -max_paths 20 -file [file join $out timing.rpt]
set wns [get_property SLACK [get_timing_paths -setup -max_paths 1]]
set whs [get_property SLACK [get_timing_paths -hold -max_paths 1]]
puts "TIMING setup slack $wns ns, hold slack $whs ns"
if {$wns < 0 || $whs < 0} {error "Timing failed; see $out/timing.rpt"}
write_bitstream -force [file join $out kv260-c33-linux.bit]
# The FPGA manager loads the bitstream in bootgen's byte order.
set bif [open [file join $out kv260-c33-linux.bif] w]
puts $bif "all: { [file join $out kv260-c33-linux.bit] }"
close $bif
# The 2026.2 launcher can log a shell warning to stderr even on success.
# Show both streams and let exec check the process exit status.
puts [exec bootgen -arch zynqmp -image [file join $out kv260-c33-linux.bif] -process_bitstream bin -w 2>@1]
puts "BUILD DONE"
