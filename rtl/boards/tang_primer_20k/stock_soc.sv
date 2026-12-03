// Stock board fabric up to the DDR3 application port.
module wikireader_primer20k_stock_soc #(
    parameter GOWIN_RAM = 0
) (
    input  wire         clk, app_clk, reset_n,
    input  wire [2:0]   buttons,
    input  wire         uart_rx, touch_rx, sd_miso,
    input  wire         touch_scl_in, touch_sda_in,
    output wire         touch_scl_low, touch_sda_low, touch_reset_n, touch_int_low,
    output wire         uart_tx, sd_clk, sd_mosi, sd_cs_n,
    output wire [1:0]   led_n,
    output wire         lcd_dclk, lcd_de, lcd_hs, lcd_vs, lcd_bl,
    output wire [4:0]   lcd_r, lcd_b,
    output wire [5:0]   lcd_g,
    output wire         retire_valid,
    output wire [31:0]  retire_pc,

    input  wire         app_calibrated, app_cmd_ready, app_wr_ready, app_rd_valid,
    output wire         app_cmd_en, app_wr_en,
    output wire [2:0]   app_cmd,
    output wire [27:0]  app_addr,
    output wire [127:0] app_wdata,
    output wire [15:0]  app_mask,
    input  wire [127:0] app_rdata
);
    wire valid, ready, write;
    wire [1:0] size;
    wire [24:0] address;
    wire [31:0] wdata, rdata;
    wire guest_touch_rx;
    primer_touch_input touch (
        .clk(clk), .reset(!reset_n), .external_rx(touch_rx),
        .scl_in(touch_scl_in), .sda_in(touch_sda_in),
        .scl_low(touch_scl_low), .sda_low(touch_sda_low),
        .panel_reset_n(touch_reset_n), .int_low(touch_int_low), .guest_rx(guest_touch_rx)
    );
    wikireader_primer20k_soc #(.STOCK_BOOT(1), .GOWIN_RAM(GOWIN_RAM)) soc (
        .clk(clk), .reset_n(reset_n), .led_n(led_n),
        .lcd_dclk(lcd_dclk), .lcd_de(lcd_de), .lcd_hs(lcd_hs), .lcd_vs(lcd_vs),
        .lcd_bl(lcd_bl), .lcd_r(lcd_r), .lcd_g(lcd_g), .lcd_b(lcd_b),
        .buttons(buttons), .uart_rx(uart_rx), .touch_rx(guest_touch_rx), .uart_tx(uart_tx),
        .sd_miso(sd_miso), .sd_clk(sd_clk), .sd_mosi(sd_mosi), .sd_cs_n(sd_cs_n),
        .ext_valid(valid), .ext_addr(address), .ext_size(size), .ext_write(write),
        .ext_wdata(wdata), .ext_ready(ready), .ext_rdata(rdata),
        .retire_valid(retire_valid), .retire_pc(retire_pc)
    );
    primer_ddr3_bridge bridge (
        .reset_n(reset_n), .cpu_clk(clk), .cpu_valid(valid), .cpu_write(write),
        .cpu_addr(address), .cpu_size(size), .cpu_wdata(wdata), .cpu_ready(ready),
        .cpu_rdata(rdata), .app_clk(app_clk), .app_calibrated(app_calibrated),
        .app_cmd_ready(app_cmd_ready), .app_wr_ready(app_wr_ready), .app_cmd_en(app_cmd_en),
        .app_wr_en(app_wr_en), .app_cmd(app_cmd), .app_addr(app_addr),
        .app_wdata(app_wdata), .app_mask(app_mask), .app_rd_valid(app_rd_valid),
        .app_rdata(app_rdata)
    );
endmodule
