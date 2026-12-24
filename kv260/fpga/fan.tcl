# Ubuntu's pwm-fan driver owns TTC0 channel 2. The KV260 routes the
# fan input through the PL, so every design must pass this signal on.
# Leave the polarity and period to the PS driver. This path doesn't
# use the fabric clock, the CPU reset or the guest's timer channels.
proc kv260_connect_fan {ps} {
    set_property -dict [list \
        CONFIG.PSU__TTC0__WAVEOUT__ENABLE 1 \
        CONFIG.PSU__TTC0__WAVEOUT__IO EMIO \
    ] $ps
    set fan [create_bd_cell -type inline_hdl -vlnv xilinx.com:inline_hdl:ilslice:1.0 fan]
    set_property -dict [list CONFIG.DIN_WIDTH 3 CONFIG.DIN_FROM 2 CONFIG.DIN_TO 2] $fan
    connect_bd_net [get_bd_pins $ps/emio_ttc0_wave_o] [get_bd_pins $fan/Din]
    connect_bd_net [get_bd_pins $fan/Dout] [create_bd_port -dir O fan_pwm]
}

# The 190 MHz Linux design is sensitive to changes in placement. The PS
# primitive already drives TTC0 even when the block wrapper leaves it open.
# Add the output after CPU timing optimization and route just this one net.
proc kv260_route_linux_fan {xdc} {
    set wave [get_pins {c33_i/ps/inst/PS8_i/EMIOTTC0WAVEO[2]}]
    set pad [create_port -direction OUT fan_pwm]
    set buffer [create_cell -reference OBUF fan_pwm_OBUF_inst]
    connect_net -net [create_net fan_pwm] -objects [list [get_pins $buffer/O] $pad]
    set line [create_net fan_pwm_in]
    connect_net -hier -net $line -objects $wave
    connect_net -hier -net $line -objects [get_pins $buffer/I]
    read_xdc $xdc
    route_design -nets $line
}

# Check the implemented path too. A disconnected output can leave
# fancontrol reporting a low duty cycle while the fan runs flat out.
proc kv260_check_fan {} {
    set port [get_ports fan_pwm]
    if {[get_property PACKAGE_PIN $port] ne "A12" || [get_property IOSTANDARD $port] ne "LVCMOS33"} {
        error "Expected fan_pwm on KV260 HDA20 (A12, LVCMOS33)"
    }
    set buffer [get_cells -of_objects [get_nets -of_objects $port] -filter {REF_NAME == OBUF}]
    set pin [get_pins -of_objects $buffer -filter {REF_PIN_NAME == I}]
    set driver [get_pins -leaf -of_objects [get_nets -of_objects $pin] -filter {DIRECTION == OUT}]
    if {[get_property REF_PIN_NAME $driver] ne {EMIOTTC0WAVEO[2]}} {
        error "Expected a direct connection from TTC0 channel 2 to fan_pwm, got $driver"
    }
    puts "KV260 fan: $driver -> $buffer -> A12"
}
