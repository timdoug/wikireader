// The WikiReader fabric on the OneChipBook-12, up to the pins: the SDRAM,
// the EPCS boot flash, the VGA output, the link to the keyboard controller,
// the microSD card in SPI mode and the console UART. buttons and touch_rx add
// to those from the keyboard. The CPU clock and the pixel clock come from the board's PLL
// (top.sv) or the simulation.
module onechipbook12_system #(
    parameter integer CLOCK_HZ = 42954545,
    parameter integer SDRAM_INIT_CLOCKS = 10000
) (
    input  wire        clk, pclk, reset_n,
    input  wire [2:0]  buttons,
    input  wire        uart_rx, touch_rx, sd_miso, link_clk, link_data_in,
    output wire        link_data_out, link_data_drive,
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
    wire [18:0] native_base;
    wire native_req;
    wire [20:0] native_line;
    wire [2:0] native_index;
    wire [1:0] native_valid;
    wire [31:0] native_word;
    wire reset, black, fetch, load, row_start;
    wire [7:0] x, y, fetch_x;

    wire [2:0] key_buttons;
    wire key_touch_rx, pointer_shown;
    wire [7:0] pointer_x, pointer_y;
    wire keyboard_access, keyboard_write, keyboard_word, keyboard_interrupt;
    wire [31:0] keyboard_wdata, keyboard_rdata;
    onechipbook12_keyboard #(.CLOCK_HZ(CLOCK_HZ)) keyboard (
        .clk(clk), .reset(reset), .link_clk(link_clk), .link_data_in(link_data_in),
        .link_data_out(link_data_out), .link_data_drive(link_data_drive),
        .buttons(key_buttons), .touch_rx(key_touch_rx),
        .pointer_x(pointer_x), .pointer_y(pointer_y), .pointer_shown(pointer_shown),
        .access(keyboard_access), .write(keyboard_write), .word(keyboard_word),
        .wdata(keyboard_wdata), .rdata(keyboard_rdata), .irq(keyboard_interrupt)
    );

    onechipbook12_vga vga (
        .clk(clk), .reset(reset),
        .native_base(native_base), .native_req(native_req), .native_line(native_line),
        .native_index(native_index), .native_valid(native_valid), .native_word(native_word),
        .scan_fetch(fetch), .scan_load(load), .scan_row_start(row_start),
        .scan_fetch_x(fetch_x), .scan_x(x), .scan_y(y), .scan_black(black),
        .pointer_x(pointer_x), .pointer_y(pointer_y), .pointer_shown(pointer_shown),
        .pclk(pclk), .vga_hs(vga_hs), .vga_vs(vga_vs),
        .vga_r(vga_r), .vga_g(vga_g), .vga_b(vga_b)
    );

    wikireader_sdram_system #(
        .NATIVE_WIDTH(1024), .SHARED_REG_RAM(1), .CLOCK_HZ(CLOCK_HZ),
        // The 52 M4K blocks are all in use, so the boot ROM is logic.
        .BOOT_ROM_LOGIC(1),
        .INIT_CLOCKS(SDRAM_INIT_CLOCKS),
        // Keep both caches. Share the row comparator and post one store.
        .COMPACT_SDRAM(1), .DOUBLE_RATE(1), .READ_LATENCY(2), .FETCH_LINE_BITS(4), .FAST_SCK(1),
        // Board revision 14 (8 ^ 6), which the firmware reads as a board
        // with the keyboard port.
        .BOARD_STRAPS(4'h6), .KEYBOARD_PORT(1)
    ) soc (
        .clk(clk), .reset_n(reset_n), .reset(reset), .led_n(led_n),
        .native_base(native_base), .native_req(native_req), .native_line(native_line),
        .native_index(native_index), .native_valid(native_valid), .native_word(native_word),
        .scan_fetch(fetch), .scan_load(load), .scan_row_start(row_start),
        .scan_fetch_x(fetch_x), .scan_x(x), .scan_y(y), .scan_black(black),
        .buttons(buttons | key_buttons), .uart_rx(uart_rx), .touch_rx(touch_rx && key_touch_rx),
        .uart_tx(uart_tx),
        .sd_miso(sd_miso), .sd_clk(sd_clk), .sd_mosi(sd_mosi), .sd_cs_n(sd_cs_n),
        .keyboard_access(keyboard_access), .keyboard_write(keyboard_write),
        .keyboard_word(keyboard_word), .keyboard_wdata(keyboard_wdata),
        .keyboard_rdata(keyboard_rdata), .keyboard_interrupt(keyboard_interrupt),
        .sd_cke(sd_cke), .sd_cs_n_ram(sd_cs_n_ram), .sd_ras_n(sd_ras_n), .sd_cas_n(sd_cas_n),
        .sd_we_n(sd_we_n), .sd_ba(sd_ba), .sd_a(sd_a), .sd_dqm(sd_dqm),
        .sd_dq_out(sd_dq_out), .sd_dq_oe(sd_dq_oe), .sd_dq_in(sd_dq_in),
        .retire_valid(retire_valid), .retire_pc(retire_pc)
    );

endmodule
