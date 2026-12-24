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

add_files -fileset constrs_1 -norecurse [file join [file dirname [info script]] fan.xdc]
