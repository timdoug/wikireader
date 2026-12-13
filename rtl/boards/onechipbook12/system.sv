// The WikiReader fabric on the OneChipBook-12, up to the pins: the SDRAM,
// the EPCS boot flash, the VGA output, the PS/2 keyboard, the microSD card
// in SPI mode and the console UART. buttons and touch_rx add to the
// keyboard's. The CPU clock and the pixel clock come from the board's PLL
// (top.sv) or the simulation.
module onechipbook12_system #(
    parameter integer CLOCK_HZ = 42954545,
    parameter integer SDRAM_INIT_CLOCKS = 10000
) (
    input  wire        clk, pclk, reset_n,
    input  wire [2:0]  buttons,
    input  wire        uart_rx, touch_rx, sd_miso, ps2_clk, ps2_data,
    output wire        uart_tx, sd_clk, sd_mosi, sd_cs_n,
    output wire [1:0]  led_n,

    output wire        vga_hs, vga_vs,
    output wire [5:0]  vga_r, vga_g, vga_b,

    output wire        sd_cke, sd_cs_n_ram, sd_ras_n, sd_cas_n, sd_we_n,
    output wire [1:0]  sd_ba,
    output wire [12:0] sd_a,
    output wire [1:0]  sd_dqm,
    output wire [15:0] sd_dq_out,
    output wire        sd_dq_oe,
    input  wire [15:0] sd_dq_in,

    output wire        retire_valid,
    output wire [31:0] retire_pc
);
    wire i_req, i_ready, d_valid, d_write, d_busy, d_store_busy, d_ready, d_early;
    wire [24:0] i_addr, d_addr;
    wire [15:0] i_rdata;
    wire [1:0] d_size;
    wire [31:0] d_wdata, d_rdata;
    wire v_req;
    wire [20:0] v_line, v_base;
    wire [1:0] v_valid;
    wire [2:0] v_index;
    wire [31:0] v_word;

    wire reset, black, fetch, load, row_start;
    wire [7:0] x, y, fetch_x;

    wire [2:0] key_buttons;
    wire key_touch_rx, pointer_shown;
    wire [7:0] pointer_x, pointer_y;
    onechipbook12_keyboard #(.CLOCK_HZ(CLOCK_HZ)) keyboard (
        .clk(clk), .reset(reset), .ps2_clk(ps2_clk), .ps2_data(ps2_data),
        .buttons(key_buttons), .touch_rx(key_touch_rx),
        .pointer_x(pointer_x), .pointer_y(pointer_y), .pointer_shown(pointer_shown)
    );

    onechipbook12_vga vga (
        .clk(clk), .reset(reset),
        .scan_fetch(fetch), .scan_load(load), .scan_row_start(row_start),
        .scan_fetch_x(fetch_x), .scan_x(x), .scan_y(y), .scan_black(black),
        .pointer_x(pointer_x), .pointer_y(pointer_y), .pointer_shown(pointer_shown),
        .pclk(pclk), .vga_hs(vga_hs), .vga_vs(vga_vs),
        .vga_r(vga_r), .vga_g(vga_g), .vga_b(vga_b)
    );

    wikireader_primer20k_soc #(
        .STOCK_BOOT(1), .SD_DMA(1), .LANE_RAM(1), .SHARED_REG_RAM(1),
        // Grifo, Linux and NuttX leave channels 3 and 4 unused.
        .TIMER_CHANNELS(6'b100111), .CLOCK_HZ(CLOCK_HZ)
    ) soc (
        .clk(clk), .reset_n(reset_n), .reset(reset), .led_n(led_n),
        .scan_fetch(fetch), .scan_load(load), .scan_row_start(row_start),
        .scan_fetch_x(fetch_x), .scan_x(x), .scan_y(y), .scan_black(black),
        .buttons(buttons | key_buttons), .uart_rx(uart_rx), .touch_rx(touch_rx && key_touch_rx),
        .uart_tx(uart_tx),
        .sd_miso(sd_miso), .sd_clk(sd_clk), .sd_mosi(sd_mosi), .sd_cs_n(sd_cs_n),
        .sd_link_strobe(), .sd_link_tx(), .sd_link_ready(1'b0), .sd_link_rx(8'h00),
        .ext_i_req(i_req), .ext_i_addr(i_addr), .ext_i_ready(i_ready), .ext_i_rdata(i_rdata),
        .ext_i_upper(16'b0),
        .ext_d_valid(d_valid), .ext_d_write(d_write), .ext_d_addr(d_addr), .ext_d_size(d_size),
        .ext_d_wdata(d_wdata), .ext_d_busy(d_busy), .ext_d_store_busy(d_store_busy),
        .ext_d_ready(d_ready), .ext_d_early(d_early), .ext_d_rdata(d_rdata),
        .ext_v_req(v_req), .ext_v_line(v_line), .ext_v_base(v_base), .ext_v_valid(v_valid),
        .ext_v_index(v_index), .ext_v_word(v_word),
        .retire_valid(retire_valid), .retire_pc(retire_pc)
    );

    onechipbook12_sdram #(.INIT_CLOCKS(SDRAM_INIT_CLOCKS)) sdram (
        .clk(clk), .reset(reset),
        .i_req(i_req), .i_addr(i_addr), .i_ready(i_ready), .i_rdata(i_rdata),
        .d_valid(d_valid), .d_write(d_write), .d_addr(d_addr), .d_size(d_size),
        .d_wdata(d_wdata), .d_busy(d_busy), .d_store_busy(d_store_busy), .d_ready(d_ready), .d_early(d_early), .d_rdata(d_rdata),
        .v_req(v_req), .v_line(v_line), .v_base(v_base), .v_valid(v_valid),
        .v_index(v_index), .v_word(v_word),
        .sd_cke(sd_cke), .sd_cs_n(sd_cs_n_ram), .sd_ras_n(sd_ras_n), .sd_cas_n(sd_cas_n),
        .sd_we_n(sd_we_n), .sd_ba(sd_ba), .sd_a(sd_a), .sd_dqm(sd_dqm),
        .sd_dq_out(sd_dq_out), .sd_dq_oe(sd_dq_oe), .sd_dq_in(sd_dq_in)
    );
endmodule
