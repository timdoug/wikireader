# OneChipBook-12 board build. The crystal is 21.47727 MHz; PLL1 gives the
# CPU and SDRAM clocks (x2) and the VGA pixel clock (x3).
create_clock -name clk21 -period 46.561 [get_ports clk21]
derive_pll_clocks
derive_clock_uncertainty

# The CPU and pixel sides exchange only the row request toggle, which is
# synchronized, the row number and pointer, which are stable when read, and
# the dual-clock row buffer.
set_clock_groups -asynchronous \
    -group [get_clocks {*|clk\[0\]}] \
    -group [get_clocks {*|clk\[1\]}]

# SDRAM. The board's part number is unrecorded, so the limits are those of a
# common PC133-class x16 part at CAS latency 2 (-7/-75 grades): output valid
# 6.0 ns after the clock edge and held 2.5 ns, inputs set up 1.5 ns ahead
# of the edge and held 0.8 ns. The traces add up to 1.0 ns either way.
# PLL1's extclk0 drives the SDRAM clock pin at twice the CPU clock, its
# first edge in a CPU cycle 10 ns after the CPU clock's rising edge
# (top.sv). A command leaves its output register on a CPU clock edge and is
# sampled on the next SDRAM clock edge; the chip select is high for the
# second, the default relationship. The SDRAM drives each read beat after
# an SDRAM clock edge, and the beat is captured on the CPU clock edge of
# either polarity about 13.3 ns later. The default relationship is the CPU
# clock edge 1.7 ns after the SDRAM clock edge, so the setup check moves
# back one SDRAM clock period. The hold check stays on the following edge:
# the next beat must arrive after the capture of this one.
create_generated_clock -name SDRAM_CLK -source [get_pins -compatibility_mode {*|extclk[0]}] \
    [get_ports sdram_clk]
set sdram_out [get_ports {sdram_a[*] sdram_ba[*] sdram_dq[*] sdram_ldqm sdram_udqm sdram_cs_n
                          sdram_ras_n sdram_cas_n sdram_we_n sdram_cke}]
set_input_delay  -clock SDRAM_CLK -max 7.0 [get_ports {sdram_dq[*]}]
set_input_delay  -clock SDRAM_CLK -min 2.5 [get_ports {sdram_dq[*]}]
set_output_delay -clock SDRAM_CLK -max 2.5 $sdram_out
set_output_delay -clock SDRAM_CLK -min -1.8 $sdram_out
set_multicycle_path -start -setup 2 -from [get_clocks SDRAM_CLK] -to [get_clocks {*|clk\[0\]}]
