module wikireader_primer20k_ddr3 #(
    parameter PIPELINED = 0,
    parameter DECODE_AFTER_FETCH = 0,
    parameter SD_DMA = 0,
    parameter EARLY_RAM = 0,
    parameter integer CACHE_LINES = 0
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

    output wire [13:0] ddr_addr,
    output wire [2:0]  ddr_bank,
    output wire        ddr_cs, ddr_ras, ddr_cas, ddr_we, ddr_ck, ddr_ck_n,
    output wire        ddr_cke, ddr_odt, ddr_reset_n,
    output wire [1:0]  ddr_dm,
    inout  wire [15:0] ddr_dq,
    inout  wire [1:0]  ddr_dqs, ddr_dqs_n
);
    wire memory_clk, pll_lock, app_clk, app_calibrated;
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
        .GOWIN_RAM(1), .PIPELINED(PIPELINED), .CACHE_LINES(CACHE_LINES),
        .DECODE_AFTER_FETCH(DECODE_AFTER_FETCH), .SD_DMA(SD_DMA), .EARLY_RAM(EARLY_RAM)
    ) soc (
        .clk(clk), .app_clk(app_clk), .reset_n(reset_n),
        .buttons(~button_n), .uart_rx(uart_rx), .touch_rx(touch_rx),
        .touch_scl_in(touch_scl), .touch_sda_in(touch_sda), .touch_scl_low(touch_scl_low),
        .touch_sda_low(touch_sda_low), .touch_reset_n(touch_reset_n), .touch_int_low(touch_int_low),
        .sd_miso(sd_miso), .uart_tx(uart_tx),
        .sd_clk(sd_clk), .sd_mosi(sd_mosi), .sd_cs_n(sd_cs_n),
        .led_n(led_n), .lcd_dclk(lcd_dclk), .lcd_de(lcd_de), .lcd_hs(lcd_hs),
        .lcd_vs(lcd_vs), .lcd_bl(lcd_bl), .lcd_r(lcd_r), .lcd_g(lcd_g), .lcd_b(lcd_b),
        .retire_valid(), .retire_pc(),
        .app_calibrated(app_calibrated), .app_cmd_ready(app_cmd_ready),
        .app_wr_ready(app_wr_ready), .app_rd_valid(app_rd_valid),
        .app_cmd_en(app_cmd_en), .app_wr_en(app_wr_en), .app_cmd(app_cmd),
        .app_addr(app_addr), .app_wdata(app_wdata), .app_mask(app_mask), .app_rdata(app_rdata)
    );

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
endmodule
