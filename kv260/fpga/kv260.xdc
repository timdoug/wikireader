# The WikiReader's 60 MHz clock comes from the clocking wizard and the AXI
# master's clock is pl_clk0 at 100 MHz. The edges of the two clocks drift
# against each other. Every signal that crosses between them goes through a
# toggle handshake (the cache's mailbox) or a two-flop synchronizer (the RAM
# base, the error count and the resets). The data stays steady while the
# toggle passes through the synchronizer, so each crossing is bounded by one
# AXI clock period of wire and logic delay, with clock skew left out.
set cpu_clock [get_clocks -of_objects [get_pins wr_i/wikireader/clk]]
set axi_clock [get_clocks -of_objects [get_pins wr_i/wikireader/axi_clk]]
set_max_delay -datapath_only -from $cpu_clock -to $axi_clock 10.0
set_max_delay -datapath_only -from $axi_clock -to $cpu_clock 10.0
