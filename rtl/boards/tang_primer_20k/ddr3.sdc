create_clock -name cpu -period 37.037 [get_ports {clk}]
create_clock -name memory -period 2.511 [get_nets {memory_clk}]
create_clock -name app -period 10.044 [get_nets {app_clk}]
set_clock_groups -asynchronous -group [get_clocks {cpu}] -group [get_clocks {memory}] -group [get_clocks {app}]
