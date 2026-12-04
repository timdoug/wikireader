// Stock board fabric up to the DDR3 application port.
module wikireader_primer20k_stock_soc #(
    parameter GOWIN_RAM = 0,
    parameter PIPELINED = 0,
    parameter DECODE_AFTER_FETCH = 0,
    parameter SD_DMA = 0,
    parameter EARLY_RAM = 0,
    parameter integer CACHE_LINES = 0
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
`ifdef VERILATOR
    output wire [4:0]   profile_activity,
`endif

    input  wire         app_calibrated, app_cmd_ready, app_wr_ready, app_rd_valid,
    output wire         app_cmd_en, app_wr_en,
    output wire [2:0]   app_cmd,
    output wire [27:0]  app_addr,
    output wire [127:0] app_wdata,
    output wire [15:0]  app_mask,
    input  wire [127:0] app_rdata
);
    wire valid, ready, fetch, peek, peek_ready, write;
    wire [1:0] size;
    wire [24:0] address, peek_address;
    wire [31:0] wdata, rdata;
    wire [15:0] peek_data;
    wire guest_touch_rx;
`ifdef VERILATOR
    wire waiting = soc.cpu_mem_valid && !soc.cpu_mem_ready;
    wire cpu_ddr = soc.cpu_mem_addr[31:25] == 7'h08 && !soc.sdram_command;
    assign profile_activity = {
        !sd_cs_n && soc.stock.boot_io.spi.shifting && soc.stock.boot_io.spi.enabled,
        !led_n[0],
        waiting && !cpu_ddr,
        waiting && cpu_ddr && !soc.cpu_mem_fetch,
        waiting && cpu_ddr && soc.cpu_mem_fetch
    };
`endif
    primer_touch_input touch (
        .clk(clk), .reset(!reset_n), .external_rx(touch_rx),
        .scl_in(touch_scl_in), .sda_in(touch_sda_in),
        .scl_low(touch_scl_low), .sda_low(touch_sda_low),
        .panel_reset_n(touch_reset_n), .int_low(touch_int_low), .guest_rx(guest_touch_rx)
    );
    wikireader_primer20k_soc #(
        .STOCK_BOOT(1), .GOWIN_RAM(GOWIN_RAM), .PIPELINED(PIPELINED),
        .DECODE_AFTER_FETCH(DECODE_AFTER_FETCH), .SD_DMA(SD_DMA), .EARLY_RAM(EARLY_RAM)
    ) soc (
        .clk(clk), .reset_n(reset_n), .led_n(led_n),
        .lcd_dclk(lcd_dclk), .lcd_de(lcd_de), .lcd_hs(lcd_hs), .lcd_vs(lcd_vs),
        .lcd_bl(lcd_bl), .lcd_r(lcd_r), .lcd_g(lcd_g), .lcd_b(lcd_b),
        .buttons(buttons), .uart_rx(uart_rx), .touch_rx(guest_touch_rx), .uart_tx(uart_tx),
        .sd_miso(sd_miso), .sd_clk(sd_clk), .sd_mosi(sd_mosi), .sd_cs_n(sd_cs_n),
        .ext_valid(valid), .ext_addr(address), .ext_size(size), .ext_fetch(fetch), .ext_write(write), .ext_wdata(wdata),
        .ext_peek(peek), .ext_peek_addr(peek_address), .ext_peek_ready(peek_ready), .ext_peek_data(peek_data),
        .ext_ready(ready), .ext_rdata(rdata),
        .retire_valid(retire_valid), .retire_pc(retire_pc)
    );
    primer_ddr3_bridge #(.CACHE_LINES(CACHE_LINES)) bridge (
        .reset_n(reset_n), .cpu_clk(clk), .cpu_valid(valid), .cpu_fetch(fetch), .cpu_peek(peek), .cpu_write(write),
        .cpu_addr(address), .cpu_size(size), .cpu_wdata(wdata), .cpu_ready(ready),
        .cpu_peek_addr(peek_address), .cpu_peek_ready(peek_ready), .cpu_peek_data(peek_data),
        .cpu_rdata(rdata), .app_clk(app_clk), .app_calibrated(app_calibrated),
        .app_cmd_ready(app_cmd_ready), .app_wr_ready(app_wr_ready), .app_cmd_en(app_cmd_en),
        .app_wr_en(app_wr_en), .app_cmd(app_cmd), .app_addr(app_addr),
        .app_wdata(app_wdata), .app_mask(app_mask), .app_rd_valid(app_rd_valid),
        .app_rdata(app_rdata)
    );
endmodule
