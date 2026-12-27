// A single 324 MHz PLL output drives the HDMI serializers. Its divide-by-5
// clock runs the CPU and the XGA pixel pipeline at 64.8 MHz. The timers
// count at the original 60 MHz and the USB PHY supplies its own clock.
module wikireader_primer20k_ddr3 #(
    parameter SD_DMA = 1,
    parameter integer CACHE_INDEX_BITS = 10
) (
    input  wire        clk, reset_n,
    output wire [1:0]  led_n,
    output wire        lcd_dclk, lcd_de, lcd_hs, lcd_vs, lcd_bl,
    output wire [4:0]  lcd_r, lcd_b,
    output wire [5:0]  lcd_g,
    output wire        tmds_clk_p, tmds_clk_n,
    output wire [2:0]  tmds_d_p, tmds_d_n,
    input  wire        ulpi_clk, ulpi_dir, ulpi_nxt,
    output wire        ulpi_stp, ulpi_rst,
    inout  wire [7:0]  ulpi_data,
    input  wire [2:0]  button_n,
    input  wire        uart_rx, touch_rx, sd_miso,
    output wire        uart_tx, sd_clk, sd_mosi, sd_cs_n,
`ifdef PRIMER_ETHERNET
    // The RTL8201F of the Dock. The PHY drives the 50 MHz reference clock,
    // and shares the reset pin with the USB PHY (ulpi_rst). MDC and MDIO are
    // the pins of the I2C bus of the camera and touch connectors, so this
    // build is without the touch controller pins.
    input  wire        eth_clk, eth_crs_dv,
    input  wire [1:0]  eth_rxd,
    output wire        eth_tx_en, eth_mdc,
    output wire [1:0]  eth_txd,
    inout  wire        eth_mdio,
    inout  wire        touch_int,
`else
    inout  wire        touch_scl, touch_sda, touch_int,
`endif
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
    localparam integer CLOCK_HZ = 27000000 * 12 / 5;
    wire memory_clk, pll_lock, app_clk, app_calibrated, cpu_lock;
    wire serial_clk, pixel_clk;
    wire [9:0] tmds_blue, tmds_green, tmds_red;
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

`ifdef PRIMER_ETHERNET
    wire touch_scl = 1'b1, touch_sda = 1'b1;
    // The reference clock pin is outside the global clock inputs: the clock
    // enters the global network through a BUFG, the path of the USB clock
    // below.
    wire eth_clk_local, eth_ref_clk, eth_mdio_out, eth_mdio_drive;
    LUT1 #(.INIT(2'b10)) eth_clock_pass (.I0(eth_clk), .F(eth_clk_local));
    BUFG eth_clock_buffer (.I(eth_clk_local), .O(eth_ref_clk));
    assign eth_mdio = eth_mdio_drive ? eth_mdio_out : 1'bz;
`else
    assign touch_scl = touch_scl_low ? 1'b0 : 1'bz;
    assign touch_sda = touch_sda_low ? 1'b0 : 1'bz;
`endif
    assign touch_int = touch_int_low ? 1'b0 : 1'bz;
    // The USB host runs on the falling edge of the PHY clock, half a cycle
    // from the PHY outputs and inputs. The PHY clock pin is not a global
    // clock input, so the inverted clock enters the global network through
    // a BUFG; on general routing the clock skew breaks hold times.
    wire usb_clk_n, usb_clk;
    LUT1 #(.INIT(2'b01)) usb_clock_invert (.I0(ulpi_clk), .F(usb_clk_n));
    BUFG usb_clock_buffer (.I(usb_clk_n), .O(usb_clk));
    wire [7:0] ulpi_data_out;
    assign ulpi_data = ulpi_dir ? 8'hzz : ulpi_data_out;
    assign ulpi_rst = 1'b1;
    wikireader_primer20k_stock_soc #(
`ifdef PRIMER_OPEN_DDR3
        .RAM_BITS(27),
`endif
        .GOWIN_RAM(1), .SD_DMA(SD_DMA), .CACHE_INDEX_BITS(CACHE_INDEX_BITS),
        .PANEL(0), .HDMI(1), .USB(1), .CLOCK_HZ(CLOCK_HZ), .TIMER_HZ(60000000),
`ifdef PRIMER_ETHERNET
        .ETHERNET(1),
`endif
        .PANEL_DIV(CLOCK_HZ / 9500000)
    ) soc (
        .clk(pixel_clk), .app_clk(app_clk), .reset_n(soc_reset_n), .pixel_clk(pixel_clk),
        .usb_clk(usb_clk), .ulpi_dir(ulpi_dir), .ulpi_nxt(ulpi_nxt), .ulpi_data_in(ulpi_data),
        .ulpi_data_out(ulpi_data_out), .ulpi_stp(ulpi_stp),
`ifdef PRIMER_ETHERNET
        .eth_clk(eth_ref_clk), .eth_crs_dv(eth_crs_dv), .eth_rx_er(1'b0),
        .eth_mdio_in(eth_mdio), .eth_rxd(eth_rxd), .eth_tx_en(eth_tx_en),
        .eth_mdc(eth_mdc), .eth_mdio_out(eth_mdio_out),
        .eth_mdio_drive(eth_mdio_drive), .eth_txd(eth_txd),
`else
        .eth_clk(1'b0), .eth_crs_dv(1'b0), .eth_rx_er(1'b0), .eth_mdio_in(1'b1),
        .eth_rxd(2'b00), .eth_tx_en(), .eth_mdc(), .eth_mdio_out(),
        .eth_mdio_drive(), .eth_txd(),
`endif
        .buttons(~button_n), .uart_rx(uart_rx), .touch_rx(touch_rx),
        .touch_scl_in(touch_scl), .touch_sda_in(touch_sda), .touch_scl_low(touch_scl_low),
        .touch_sda_low(touch_sda_low), .touch_reset_n(touch_reset_n), .touch_int_low(touch_int_low),
        .power_press(1'b0), .guest_on(),
        .sd_miso(sd_miso), .uart_tx(uart_tx),
        .sd_clk(sd_clk), .sd_mosi(sd_mosi), .sd_cs_n(sd_cs_n),
        .sd_link_strobe(), .sd_link_tx(), .sd_link_ready(1'b0), .sd_link_rx(8'h00),
        .led_n(led_n), .lcd_dclk(lcd_dclk), .lcd_de(lcd_de), .lcd_hs(lcd_hs),
        .lcd_vs(lcd_vs), .lcd_bl(lcd_bl), .lcd_r(lcd_r), .lcd_g(lcd_g), .lcd_b(lcd_b),
        .tmds_blue(tmds_blue), .tmds_green(tmds_green), .tmds_red(tmds_red),
        .retire_valid(), .retire_pc(),
        .app_calibrated(app_calibrated), .app_cmd_ready(app_cmd_ready),
        .app_wr_ready(app_wr_ready), .app_rd_valid(app_rd_valid),
        .app_cmd_en(app_cmd_en), .app_wr_en(app_wr_en), .app_cmd(app_cmd),
        .app_addr(app_addr), .app_wdata(app_wdata), .app_mask(app_mask), .app_rdata(app_rdata)
    );

    rPLL #(
        .FCLKIN("27"), .IDIV_SEL(0), .FBDIV_SEL(11),
        .ODIV_SEL(2), .DYN_IDIV_SEL("false"), .DYN_FBDIV_SEL("false"),
        .DYN_ODIV_SEL("false"), .PSDA_SEL("0000"), .DYN_DA_EN("false"), .DUTYDA_SEL("1000"),
        .CLKOUT_FT_DIR(1'b1), .CLKOUTP_FT_DIR(1'b1), .CLKOUT_DLY_STEP(0), .CLKOUTP_DLY_STEP(0),
        .CLKFB_SEL("internal"), .CLKOUT_BYPASS("false"), .CLKOUTP_BYPASS("false"),
        .CLKOUTD_BYPASS("false"), .DYN_SDIV_SEL(2), .CLKOUTD_SRC("CLKOUT"),
        .CLKOUTD3_SRC("CLKOUT"), .DEVICE("GW2A-18C")
    ) cpu_pll (
        .CLKOUT(serial_clk), .LOCK(cpu_lock), .CLKOUTP(), .CLKOUTD(), .CLKOUTD3(),
        .RESET(!reset_n), .RESET_P(1'b0), .CLKIN(clk), .CLKFB(1'b0),
        .FBDSEL(6'b0), .IDSEL(6'b0), .ODSEL(6'b0), .PSDA(4'b0), .DUTYDA(4'b0), .FDLY(4'b0)
    );

    CLKDIV #(.DIV_MODE("5")) pixel_div (
        .HCLKIN(serial_clk), .RESETN(cpu_lock), .CALIB(1'b0), .CLKOUT(pixel_clk)
    );
    wire [9:0] tmds_word [0:3];
    assign tmds_word[0] = tmds_blue, tmds_word[1] = tmds_green, tmds_word[2] = tmds_red;
    assign tmds_word[3] = 10'b0000011111;
    // TMDS lanes 0 to 2 and the clock lane, least significant bit first.
    // The HDMI pins are true LVDS pairs.
    genvar lane;
    generate for (lane = 0; lane < 4; lane = lane + 1) begin : tmds
        wire serial;
        OSER10 ser (
            .Q(serial), .D0(tmds_word[lane][0]), .D1(tmds_word[lane][1]),
            .D2(tmds_word[lane][2]), .D3(tmds_word[lane][3]), .D4(tmds_word[lane][4]),
            .D5(tmds_word[lane][5]), .D6(tmds_word[lane][6]), .D7(tmds_word[lane][7]),
            .D8(tmds_word[lane][8]), .D9(tmds_word[lane][9]),
            .PCLK(pixel_clk), .FCLK(serial_clk), .RESET(!cpu_lock)
        );
        if (lane == 3) begin : clock
            TLVDS_OBUF pad (.I(serial), .O(tmds_clk_p), .OB(tmds_clk_n));
        end else begin : data
            TLVDS_OBUF pad (.I(serial), .O(tmds_d_p[lane]), .OB(tmds_d_n[lane]));
        end
    end endgenerate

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
