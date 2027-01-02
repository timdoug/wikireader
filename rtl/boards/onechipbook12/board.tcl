# Quartus II 11.0 project for the OneChipBook-12 board build. board.sh
# stages the sources and runs this script in the quartus11 VM. A full run
# ends with onechipbook12.rpd, the EPCS image for tools/ocb-epcs.
load_package flow
project_new onechipbook12 -overwrite

set_global_assignment -name FAMILY Cyclone
set_global_assignment -name DEVICE EP1C12Q240C8
set_global_assignment -name TOP_LEVEL_ENTITY onechipbook12_top
foreach f {c33_core_mc.sv wikireader_boot_io.sv wikireader_console.sv wikireader_gpio.sv
           wikireader_spi.sv wikireader_timer16.sv wikireader_watchdog.sv wikireader_itc.sv wikireader_sd_dma.sv
           wikireader_reg_ram.sv wikireader_lcdc.sv wikireader_fabric.sv wikireader_sdram.sv
           wikireader_sdram_system.sv wikireader_ctp.sv wikireader_row_scanner.sv wikireader_video_rows.sv epcs_flash.sv
           vga_1024x768.sv keyboard.sv lane_ram.sv system.sv top.sv} {
    set_global_assignment -name SYSTEMVERILOG_FILE $f
}
set_global_assignment -name SEARCH_PATH .
set_global_assignment -name SDC_FILE board.sdc
set_global_assignment -name USE_TIMEQUEST_TIMING_ANALYZER ON
# Cyclone I uses the family-specific synthesis setting. Pack registers
# into occupied LEs and leave the placement seed at 1.
set_global_assignment -name AUTO_PACKED_REGISTERS_CYCLONE MINIMIZE_AREA
set_global_assignment -name CYCLONE_OPTIMIZATION_TECHNIQUE AREA
set mode [lindex $quartus(args) 0]
if {$mode eq "quick"} {
    set_global_assignment -name FITTER_EFFORT "FAST FIT"
} else {
    # Spend extra placement and routing time on the programming image.
    set_global_assignment -name FITTER_EFFORT "STANDARD FIT"
    set_global_assignment -name PLACEMENT_EFFORT_MULTIPLIER 4.0
    set_global_assignment -name ROUTER_TIMING_OPTIMIZATION_LEVEL MAXIMUM
}
set_global_assignment -name NUM_PARALLEL_PROCESSORS ALL

# Configuration from the EPCS4 in active serial mode. Unused pins float:
# the default drives them low, against whatever the board connects.
set_global_assignment -name CYCLONE_CONFIGURATION_SCHEME "ACTIVE SERIAL"
set_global_assignment -name USE_CONFIGURATION_DEVICE ON
set_global_assignment -name CYCLONE_CONFIGURATION_DEVICE EPCS4
set_global_assignment -name GENERATE_RBF_FILE ON
set_global_assignment -name RESERVE_ALL_UNUSED_PINS "AS INPUT TRI-STATED"
set_global_assignment -name STRATIX_DEVICE_IO_STANDARD "3.3-V LVTTL"

proc pin {name number} {
    set_location_assignment PIN_$number -to $name
}
proc pins {name numbers} {
    set i 0
    foreach n $numbers {
        pin "$name\[$i\]" $n
        incr i
    }
}
pin clk21 28
pin reset_n 153
pins sdram_dq {181 182 183 184 185 186 187 188 222 219 218 217 216 215 214 213}
pins sdram_a {203 206 207 208 235 234 233 228 227 226 202 225 224}
pins sdram_ba {200 201}
pin sdram_ras_n 196
pin sdram_cas_n 195
pin sdram_we_n 194
pin sdram_cs_n 197
pin sdram_ldqm 193
pin sdram_udqm 223
pin sdram_clk 38
pin sdram_cke 39
pin sd_dat0 62
pin sd_dat3 65
pin sd_clk 63
pin sd_cmd 64
pin vga_hs 75
pin vga_vs 74
pins vga_r {95 98 99 100 101 104}
pins vga_g {85 86 87 88 93 94}
pins vga_b {77 78 79 82 83 84}
pin link_clk 68
pin link_data 67
pin uart_rx 2
pin uart_tx 3
pins led {43 44 45 46 47 48 49 50 240}
pins dip {53 54 55 56 57 58 59 60}
set_instance_assignment -name WEAK_PULL_UP_RESISTOR ON -to sd_dat0
set_instance_assignment -name WEAK_PULL_UP_RESISTOR ON -to uart_rx

# SDRAM pins come straight from I/O registers, except the chip select,
# which the CPU clock gates.
foreach p {sdram_a sdram_ba sdram_ras_n sdram_cas_n sdram_we_n sdram_ldqm
           sdram_udqm sdram_cke sdram_dq} {
    set_instance_assignment -name FAST_OUTPUT_REGISTER ON -to $p
}
set_instance_assignment -name FAST_OUTPUT_ENABLE_REGISTER ON -to sdram_dq
set_instance_assignment -name FAST_INPUT_REGISTER ON -to sdram_dq

if {$mode eq "map" || $mode eq "quick"} {
    execute_module -tool map
    if {$mode eq "quick"} {
        execute_module -tool fit
        execute_module -tool sta
    }
} else {
    execute_flow -compile
    execute_module -tool cpf -args "-c onechipbook12.pof onechipbook12.rpd"
}
project_close
