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
