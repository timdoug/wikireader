// The CPU and the peripherals run from a PLL at the WikiReader's 60 MHz
// MCLK, so guest timers and baud rates keep their stock values.
module wikireader_primer20k_ddr3 #(
    parameter SD_DMA = 1,
    parameter integer CACHE_INDEX_BITS = 10,
    // CPU clock = 27 MHz * CPU_MULTIPLY / CPU_DIVIDE.
    parameter integer CPU_MULTIPLY = 20,
    parameter integer CPU_DIVIDE = 9,
    parameter integer CPU_VCO_DIVIDE = 16
) (
    input  wire        clk, reset_n,
    output wire [1:0]  led_n,
    output wire        lcd_dclk, lcd_de, lcd_hs, lcd_vs, lcd_bl,
    output wire [4:0]  lcd_r, lcd_b,
    output wire [5:0]  lcd_g,
    input  wire [2:0]  button_n,
    input  wire        uart_rx, touch_rx, sd_miso,
    output wire        uart_tx, sd_clk, sd_mosi, sd_cs_n,
    inout  wire        touch_scl, touch_sda, touch_int,
    output wire        touch_reset_n,

`ifdef PRIMER_OPEN_DDR3
    output wire [12:0] ddr_addr,
`else
    output wire [13:0] ddr_addr,
`endif
    output wire [2:0]  ddr_bank,
    output wire        ddr_cs, ddr_ras, ddr_cas, ddr_we, ddr_ck, ddr_ck_n,
    output wire        ddr_cke, ddr_odt, ddr_reset_n,
    output wire [1:0]  ddr_dm,
    inout  wire [15:0] ddr_dq,
    inout  wire [1:0]  ddr_dqs, ddr_dqs_n
);
    localparam integer CLOCK_HZ = 27000000 / CPU_DIVIDE * CPU_MULTIPLY;
    wire memory_clk, pll_lock, app_clk, app_calibrated, cpu_clk, cpu_lock;
`ifdef PRIMER_OPEN_DDR3
    wire memory_locked;
    // The SoC starts once the DDR3 read calibration has finished.
    wire soc_reset_n = reset_n && cpu_lock && memory_locked && app_calibrated;
`else
    wire soc_reset_n = reset_n && cpu_lock;
`endif
    wire app_cmd_ready, app_wr_ready, app_rd_valid;
    wire app_cmd_en, app_wr_en;
    wire [2:0] app_cmd;
    wire [27:0] app_addr;
    wire [127:0] app_wdata, app_rdata;
    wire [15:0] app_mask;
    wire touch_scl_low, touch_sda_low, touch_int_low;

    assign touch_scl = touch_scl_low ? 1'b0 : 1'bz;
    assign touch_sda = touch_sda_low ? 1'b0 : 1'bz;
    assign touch_int = touch_int_low ? 1'b0 : 1'bz;
    wikireader_primer20k_stock_soc #(
        .GOWIN_RAM(1), .SD_DMA(SD_DMA), .CACHE_INDEX_BITS(CACHE_INDEX_BITS),
        .PANEL(0), .CLOCK_HZ(CLOCK_HZ), .PANEL_DIV(CLOCK_HZ / 9500000)
    ) soc (
        .clk(cpu_clk), .app_clk(app_clk), .reset_n(soc_reset_n),
        .buttons(~button_n), .uart_rx(uart_rx), .touch_rx(touch_rx),
        .touch_scl_in(touch_scl), .touch_sda_in(touch_sda), .touch_scl_low(touch_scl_low),
        .touch_sda_low(touch_sda_low), .touch_reset_n(touch_reset_n), .touch_int_low(touch_int_low),
        .sd_miso(sd_miso), .uart_tx(uart_tx),
        .sd_clk(sd_clk), .sd_mosi(sd_mosi), .sd_cs_n(sd_cs_n),
        .sd_link_strobe(), .sd_link_tx(), .sd_link_ready(1'b0), .sd_link_rx(8'h00),
        .led_n(led_n), .lcd_dclk(lcd_dclk), .lcd_de(lcd_de), .lcd_hs(lcd_hs),
        .lcd_vs(lcd_vs), .lcd_bl(lcd_bl), .lcd_r(lcd_r), .lcd_g(lcd_g), .lcd_b(lcd_b),
        .retire_valid(), .retire_pc(),
        .app_calibrated(app_calibrated), .app_cmd_ready(app_cmd_ready),
        .app_wr_ready(app_wr_ready), .app_rd_valid(app_rd_valid),
        .app_cmd_en(app_cmd_en), .app_wr_en(app_wr_en), .app_cmd(app_cmd),
        .app_addr(app_addr), .app_wdata(app_wdata), .app_mask(app_mask), .app_rdata(app_rdata)
    );

    rPLL #(
        .FCLKIN("27"), .IDIV_SEL(CPU_DIVIDE - 1), .FBDIV_SEL(CPU_MULTIPLY - 1),
        .ODIV_SEL(CPU_VCO_DIVIDE), .DYN_IDIV_SEL("false"), .DYN_FBDIV_SEL("false"),
        .DYN_ODIV_SEL("false"), .PSDA_SEL("0000"), .DYN_DA_EN("false"), .DUTYDA_SEL("1000"),
        .CLKOUT_FT_DIR(1'b1), .CLKOUTP_FT_DIR(1'b1), .CLKOUT_DLY_STEP(0), .CLKOUTP_DLY_STEP(0),
        .CLKFB_SEL("internal"), .CLKOUT_BYPASS("false"), .CLKOUTP_BYPASS("false"),
        .CLKOUTD_BYPASS("false"), .DYN_SDIV_SEL(2), .CLKOUTD_SRC("CLKOUT"),
        .CLKOUTD3_SRC("CLKOUT"), .DEVICE("GW2A-18C")
    ) cpu_pll (
        .CLKOUT(cpu_clk), .LOCK(cpu_lock), .CLKOUTP(), .CLKOUTD(), .CLKOUTD3(),
        .RESET(!reset_n), .RESET_P(1'b0), .CLKIN(clk), .CLKFB(1'b0),
        .FBDSEL(6'b0), .IDSEL(6'b0), .ODSEL(6'b0), .PSDA(4'b0), .DUTYDA(4'b0), .FDLY(4'b0)
    );

`ifdef PRIMER_OPEN_DDR3
    primer_open_ddr3 ddr (.*);
`else
    // Use the PLL, DDR3 core and pinout from Sipeed's Primer 20K DDR3 example.
    Gowin_rPLL pll (.clkin(clk), .reset(!reset_n), .clkout(memory_clk), .lock(pll_lock));
    assign ddr_cs = 1'b0;
    DDR3_Memory_Interface_Top ddr (
        .memory_clk(memory_clk), .clk(clk), .pll_lock(pll_lock), .rst_n(reset_n),
        .app_burst_number(6'b0), .burst(1'b1), .cmd(app_cmd), .cmd_en(app_cmd_en),
        .addr(app_addr), .wr_data(app_wdata), .wr_data_en(app_wr_en),
        .wr_data_end(app_wr_en), .wr_data_mask(app_mask),
        .sr_req(1'b0), .ref_req(1'b0), .sr_ack(), .ref_ack(),
        .cmd_ready(app_cmd_ready), .wr_data_rdy(app_wr_ready), .rd_data(app_rdata),
        .rd_data_valid(app_rd_valid), .rd_data_end(),
        .init_calib_complete(app_calibrated), .clk_out(app_clk), .ddr_rst(),
        .O_ddr_addr(ddr_addr), .O_ddr_ba(ddr_bank), .O_ddr_cs_n(),
        .O_ddr_ras_n(ddr_ras), .O_ddr_cas_n(ddr_cas), .O_ddr_we_n(ddr_we),
        .O_ddr_clk(ddr_ck), .O_ddr_clk_n(ddr_ck_n), .O_ddr_cke(ddr_cke),
        .O_ddr_odt(ddr_odt), .O_ddr_reset_n(ddr_reset_n), .O_ddr_dqm(ddr_dm),
        .IO_ddr_dq(ddr_dq), .IO_ddr_dqs(ddr_dqs), .IO_ddr_dqs_n(ddr_dqs_n)
    );
`endif
endmodule
