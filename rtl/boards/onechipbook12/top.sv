// OneChipBook-12 pins. PLL1 multiplies the 21.47727 MHz crystal by two for
// the CPU, by three for the VGA pixel clock and by four for the SDRAM clock
// pin. Each CPU cycle holds two SDRAM clock edges, the first 10 ns after
// the CPU clock's rising edge. The chip select is gated to the first: it
// is high while the CPU clock is low. A read's beats are taken alternately
// on the CPU clock's falling and rising edges (board.sdc).
module onechipbook12_top (
    input  wire        clk21,
    input  wire        reset_n,

    output wire        sdram_clk, sdram_cke, sdram_cs_n, sdram_ras_n, sdram_cas_n, sdram_we_n,
    output wire [1:0]  sdram_ba,
    output wire [12:0] sdram_a,
    output wire        sdram_ldqm, sdram_udqm,
    inout  wire [15:0] sdram_dq,

    output wire        vga_hs, vga_vs,
    output wire [5:0]  vga_r, vga_g, vga_b,

    // microSD in SPI mode: DAT3 is chip select, CMD carries MOSI and DAT0
    // MISO.
    output wire        sd_clk, sd_cmd, sd_dat3,
    input  wire        sd_dat0,

    // The keyboard controller (keyboard.sv): it drives the clock.
    input  wire        link_clk,
    inout  wire        link_data,

    // Console on DB9 #1: pin 2 receives, pin 3 transmits.
    input  wire        uart_rx,
    output wire        uart_tx,

    output wire [8:0]  led,
    input  wire [7:0]  dip
);
    wire [5:0] pll_clk;
    wire [3:0] pll_extclk;
    wire locked;
    altpll #(
        .intended_device_family("Cyclone"),
        .lpm_type("altpll"),
        .operation_mode("NORMAL"),
        .pll_type("AUTO"),
        .width_clock(6),
        .inclk0_input_frequency(46560),
        .clk0_multiply_by(2), .clk0_divide_by(1), .clk0_duty_cycle(50), .clk0_phase_shift("0"),
        .clk1_multiply_by(3), .clk1_divide_by(1), .clk1_duty_cycle(50), .clk1_phase_shift("0"),
        .extclk0_multiply_by(4), .extclk0_divide_by(1), .extclk0_duty_cycle(50),
        .extclk0_phase_shift("10000"),
        .port_clk0("PORT_USED"), .port_clk1("PORT_USED"), .port_extclk0("PORT_USED"),
        .port_locked("PORT_USED"), .port_inclk0("PORT_USED"),
        .port_clk2("PORT_UNUSED"), .port_clk3("PORT_UNUSED"), .port_clk4("PORT_UNUSED"),
        .port_clk5("PORT_UNUSED"), .port_extclk1("PORT_UNUSED"), .port_extclk2("PORT_UNUSED"),
        .port_extclk3("PORT_UNUSED"), .port_areset("PORT_UNUSED"), .port_pllena("PORT_UNUSED")
    ) pll (
        .inclk({1'b0, clk21}), .clk(pll_clk), .extclk(pll_extclk), .locked(locked)
    );
    wire clk = pll_clk[0], pclk = pll_clk[1];
    assign sdram_clk = pll_extclk[0];

    wire [15:0] dq_out;
    wire dq_oe;
    wire [1:0] dqm;
    assign sdram_dq = dq_oe ? dq_out : 16'bz;
    assign {sdram_udqm, sdram_ldqm} = dqm;

    wire link_data_out, link_data_drive;
    assign link_data = link_data_drive ? link_data_out : 1'bz;

    wire [1:0] led_n;
    wire sd_cs_n, sdram_select_n;
    assign sdram_cs_n = sdram_select_n | !clk;
    assign sd_dat3 = sd_cs_n;
    // LEDs 1 and 2: CPU fault and CPU asleep. LED 3: the card is selected.
    assign led = {6'b0, !sd_cs_n, !led_n[0], !led_n[1]};

    onechipbook12_system system (
        .clk(clk), .pclk(pclk), .reset_n(reset_n && locked),
        .buttons(3'b000), .uart_rx(uart_rx), .touch_rx(1'b1), .sd_miso(sd_dat0),
        .uart_tx(uart_tx), .sd_clk(sd_clk), .sd_mosi(sd_cmd), .sd_cs_n(sd_cs_n), .led_n(led_n),
        .link_clk(link_clk), .link_data_in(link_data),
        .link_data_out(link_data_out), .link_data_drive(link_data_drive),
        .vga_hs(vga_hs), .vga_vs(vga_vs), .vga_r(vga_r), .vga_g(vga_g), .vga_b(vga_b),
        .sd_cke(sdram_cke), .sd_cs_n_ram(sdram_select_n), .sd_ras_n(sdram_ras_n),
        .sd_cas_n(sdram_cas_n), .sd_we_n(sdram_we_n), .sd_ba(sdram_ba), .sd_a(sdram_a),
        .sd_dqm(dqm), .sd_dq_out(dq_out), .sd_dq_oe(dq_oe), .sd_dq_in(sdram_dq),
        .retire_valid(), .retire_pc()
    );
endmodule
