derive_pll_clocks
derive_clock_uncertainty

# The SDRAM module's chip at CAS latency 2 (AS4C16M16SA-6/-7 and
# AS4C32M16SB-7): output valid 6.0 ns after its clock edge and held for
# 2.5 ns, inputs set up 1.5 ns ahead of the edge and held 0.8 ns. The
# module's traces add up to 0.5 ns either way.
set sdram_pll {emu|pll|pll_inst|altera_pll_i|general[1].gpll~PLL_OUTPUT_COUNTER|divclk}
set cpu_pll {emu|pll|pll_inst|altera_pll_i|general[0].gpll~PLL_OUTPUT_COUNTER|divclk}
create_generated_clock -name SDRAM_CLK -source [get_pins $sdram_pll] [get_ports {SDRAM_CLK}]

set sdram_out [get_ports {SDRAM_A[*] SDRAM_BA[*] SDRAM_DQ[*] SDRAM_DQML SDRAM_DQMH SDRAM_nCS SDRAM_nRAS SDRAM_nCAS SDRAM_nWE SDRAM_CKE}]
set_input_delay  -clock SDRAM_CLK -max 6.5 [get_ports {SDRAM_DQ[*]}]
set_input_delay  -clock SDRAM_CLK -min 2.5 [get_ports {SDRAM_DQ[*]}]
set_output_delay -clock SDRAM_CLK -max 2.0 $sdram_out
set_output_delay -clock SDRAM_CLK -min -1.3 $sdram_out

# Read data is captured on the CPU clock's falling edge (system.sv). The
# SDRAM clock runs 7.9 ns behind the CPU clock, so the falling edge that
# TimeQuest pairs with an SDRAM clock edge by default comes 0.43 ns after
# it; the capturing edge is the falling edge a clock later. Its hold check
# stays one clock before that edge, against the next beat: a burst's data
# changes each clock.
set_multicycle_path -from [get_clocks SDRAM_CLK] -to [get_clocks $cpu_pll] -setup 2
