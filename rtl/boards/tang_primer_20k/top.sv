// The Tang Primer 20K Dock's splash build: the fabric (wikireader_fabric.sv)
// with the Dock's panel, from the boot ROM to the first external RAM access.
module wikireader_primer20k #(
    parameter STOCK_BOOT = 0
) (
    input  wire       clk, reset_n,
    output wire [1:0] led_n,
    output wire       lcd_dclk, lcd_de, lcd_hs, lcd_vs, lcd_bl,
    output wire [4:0] lcd_r,
    output wire [5:0] lcd_g,
    output wire [4:0] lcd_b,
    input  wire [2:0] button_n,
    input  wire       uart_rx, sd_miso,
    output wire       uart_tx, sd_clk, sd_mosi, sd_cs_n
);
    wire [1:0] core_led_n;
    wire ext_valid, reset, white, black, fetch, load, row_start;
    wire [7:0] x, y, fetch_x;
    assign led_n = {core_led_n[1] && !ext_valid, core_led_n[0]};
    panel_480x272 #(.DIV(3)) panel (
        .clk(clk), .reset(reset), .dclk(lcd_dclk), .de(lcd_de), .hs(lcd_hs), .vs(lcd_vs),
        .white(white), .guest_x(x), .guest_y(y), .guest_black(black),
        .fetch(fetch), .fetch_x(fetch_x), .load(load), .row_start(row_start)
    );
    assign lcd_bl = !reset;
    assign {lcd_r, lcd_g, lcd_b} = {16{white}};
    // The splash build stops at the first external RAM access. The DDR3
    // top includes the runtime I/O that runs after the loader.
    wikireader_fabric #(.STOCK_BOOT(STOCK_BOOT), .RUNTIME_IO(0)) soc (
        .clk(clk), .reset_n(reset_n), .reset(reset), .led_n(core_led_n), .power_off(),
        .native_base(), .native_req(1'b0), .native_line(21'b0),
        .native_index(3'b0), .native_valid(), .native_word(),
        .scan_fetch(fetch), .scan_load(load), .scan_row_start(row_start),
        .scan_fetch_x(fetch_x), .scan_x(x), .scan_y(y), .scan_black(black),
        .buttons(~button_n), .uart_rx(uart_rx), .touch_rx(1'b1), .uart_tx(uart_tx),
        .sd_miso(sd_miso), .sd_clk(sd_clk), .sd_mosi(sd_mosi), .sd_cs_n(sd_cs_n),
        .ps2_valid(1'b0), .ps2_byte(8'h00),
        .eth_clk(1'b0), .eth_crs_dv(1'b0), .eth_rx_er(1'b0), .eth_mdio_in(1'b1), .eth_rxd(2'b00),
        .eth_tx_en(), .eth_mdc(), .eth_mdio_out(), .eth_mdio_drive(), .eth_txd(),
        .sd_link_strobe(), .sd_link_tx(), .sd_link_ready(1'b0), .sd_link_rx(8'h00),
        .ext_i_req(), .ext_i_addr(), .ext_i_ready(1'b0), .ext_i_rdata(16'b0), .ext_i_upper(16'b0),
        .ext_d_valid(ext_valid), .ext_d_write(), .ext_d_addr(), .ext_d_size(), .ext_d_wdata(),
        .ext_d_busy(1'b0), .ext_d_store_busy(1'b0), .ext_d_ready(1'b0), .ext_d_early(1'b0),
        .ext_d_rdata(32'b0),
        .ext_v_req(), .ext_v_line(), .ext_v_base(21'b0), .ext_v_valid(2'b0), .ext_v_index(), .ext_v_word(32'b0),
        .retire_valid(), .retire_pc()
    );
endmodule
