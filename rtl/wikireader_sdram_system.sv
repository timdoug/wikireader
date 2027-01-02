// The fabric (wikireader_fabric.sv) with SDR SDRAM as its external memory
// (wikireader_sdram.sv): the system of the OneChipBook-12 and MiSTer
// boards. The fabric is built with the stock boot path from the MBR flash
// image, SD DMA on its SPI pins, and internal RAM in the board's
// fabric_lane_ram. The display scanner, the input devices and the SD card
// sit on the board's side of the ports.
module wikireader_sdram_system #(
    parameter integer CLOCK_HZ = 60000000,
    parameter SHARED_REG_RAM = 0,
    parameter FETCH_BOOT_ROM = 0,
    parameter [5:0] TIMER_CHANNELS = 6'h3f,
    parameter integer READ_LATENCY = 3,
    parameter integer INIT_CLOCKS = 10000,
    parameter integer REFRESH_CLOCKS = 320,
    parameter DOUBLE_RATE = 0,
    parameter COMPACT_SDRAM = 0,
    parameter integer FETCH_LINE_BITS = 5,
    parameter FAST_SCK = 0,
    parameter [3:0] BOARD_STRAPS = 4'hf,
    parameter integer NATIVE_WIDTH = 0,
    parameter KEYBOARD_PORT = 0,
    parameter DEVICE_FAMILY = "Cyclone",
    parameter RAM_BLOCK_TYPE = "M4K"
) (
    input  wire        clk, reset_n,
    output wire        reset,
    output wire [1:0]  led_n,

    input  wire        scan_fetch, scan_load, scan_row_start,
    input  wire [7:0]  scan_fetch_x, scan_x, scan_y,
    output wire        scan_black,

    input  wire [2:0]  buttons,
    input  wire        uart_rx, touch_rx, sd_miso,
    output wire        uart_tx, sd_clk, sd_mosi, sd_cs_n,
    output wire        keyboard_access, keyboard_write, keyboard_word,
    output wire [31:0] keyboard_wdata,
    input  wire [31:0] keyboard_rdata,
    input  wire        keyboard_interrupt,

    output wire        sd_cke, sd_cs_n_ram, sd_ras_n, sd_cas_n, sd_we_n,
    output wire [1:0]  sd_ba,
    output wire [12:0] sd_a,
    output wire [1:0]  sd_dqm,
    output wire [15:0] sd_dq_out,
    output wire        sd_dq_oe,
    input  wire [15:0] sd_dq_in,

    output wire [18:0] native_base,
    input  wire        native_req,
    input  wire [20:0] native_line,
    input  wire [2:0]  native_index,
    output wire [1:0]  native_valid,
    output wire [31:0] native_word,
    output wire        retire_valid,
    output wire [31:0] retire_pc
);
    wire i_req, i_ready, d_valid, d_write, d_busy, d_store_busy, d_ready, d_early;
    wire [24:0] i_addr, d_addr;
    wire [15:0] i_rdata;
    wire [1:0] d_size;
    wire [31:0] d_wdata, d_rdata;
    // A 16-line cache with full-word fills leaves 64 words for the ROM.
    localparam SHARE_FETCH = FETCH_BOOT_ROM && FETCH_LINE_BITS == 4 && DOUBLE_RATE;
    wire [5:0] fetch_index;
    wire [31:0] boot_word;
    wire v_req;
    wire [20:0] v_line, v_base;
    wire [1:0] v_valid;
    wire [2:0] v_index;
    wire [31:0] v_word;

    wikireader_fabric #(
        .LANE_RAM(1), .SHARED_REG_RAM(SHARED_REG_RAM), .FAST_SCK(FAST_SCK),
        .FETCH_BOOT_ROM(SHARE_FETCH), .NATIVE_WIDTH(NATIVE_WIDTH),
        .TIMER_CHANNELS(TIMER_CHANNELS), .CLOCK_HZ(CLOCK_HZ),
        .BOARD_STRAPS(BOARD_STRAPS), .KEYBOARD_PORT(KEYBOARD_PORT)
    ) fabric (
        .clk(clk), .reset_n(reset_n), .reset(reset), .led_n(led_n), .power_off(),
        .native_base(native_base), .native_req(native_req), .native_line(native_line),
        .native_index(native_index), .native_valid(native_valid), .native_word(native_word),
        .scan_fetch(scan_fetch), .scan_load(scan_load), .scan_row_start(scan_row_start),
        .scan_fetch_x(scan_fetch_x), .scan_x(scan_x), .scan_y(scan_y), .scan_black(scan_black),
        .buttons(buttons), .uart_rx(uart_rx), .touch_rx(touch_rx), .uart_tx(uart_tx),
        .sd_miso(sd_miso), .sd_clk(sd_clk), .sd_mosi(sd_mosi), .sd_cs_n(sd_cs_n),
        .keyboard_access(keyboard_access), .keyboard_write(keyboard_write),
        .keyboard_word(keyboard_word), .keyboard_wdata(keyboard_wdata),
        .keyboard_rdata(keyboard_rdata), .keyboard_interrupt(keyboard_interrupt),
        .eth_clk(1'b0), .eth_crs_dv(1'b0), .eth_rx_er(1'b0), .eth_mdio_in(1'b1), .eth_rxd(2'b00),
        .eth_tx_en(), .eth_mdc(), .eth_mdio_out(), .eth_mdio_drive(), .eth_txd(),
        .ext_i_req(i_req), .ext_i_addr(i_addr), .ext_i_ready(i_ready), .ext_i_rdata(i_rdata),
        .ext_i_upper(16'b0), .fetch_index(fetch_index), .boot_word(boot_word),
        .ext_d_valid(d_valid), .ext_d_write(d_write), .ext_d_addr(d_addr), .ext_d_size(d_size),
        .ext_d_wdata(d_wdata), .ext_d_busy(d_busy), .ext_d_store_busy(d_store_busy),
        .ext_d_ready(d_ready), .ext_d_early(d_early), .ext_d_rdata(d_rdata),
        .ext_v_req(v_req), .ext_v_line(v_line), .ext_v_base(v_base), .ext_v_valid(v_valid),
        .ext_v_index(v_index), .ext_v_word(v_word),
        .retire_valid(retire_valid), .retire_pc(retire_pc)
    );

    wikireader_sdram #(
        .READ_LATENCY(READ_LATENCY), .INIT_CLOCKS(INIT_CLOCKS), .REFRESH_CLOCKS(REFRESH_CLOCKS),
        .FETCH_BOOT_ROM(SHARE_FETCH), .COMPACT(COMPACT_SDRAM), .DOUBLE_RATE(DOUBLE_RATE), .FETCH_LINE_BITS(FETCH_LINE_BITS),
        .DEVICE_FAMILY(DEVICE_FAMILY), .RAM_BLOCK_TYPE(RAM_BLOCK_TYPE)
    ) sdram (
        .clk(clk), .reset(reset),
        .fetch_index(fetch_index), .boot_word(boot_word),
        .i_req(i_req), .i_addr(i_addr), .i_ready(i_ready), .i_rdata(i_rdata),
        .d_valid(d_valid), .d_write(d_write), .d_addr(d_addr), .d_size(d_size),
        .d_wdata(d_wdata), .d_busy(d_busy), .d_store_busy(d_store_busy), .d_ready(d_ready),
        .d_early(d_early), .d_rdata(d_rdata),
        .v_req(v_req), .v_line(v_line), .v_base(v_base), .v_valid(v_valid),
        .v_index(v_index), .v_word(v_word),
        .sd_cke(sd_cke), .sd_cs_n(sd_cs_n_ram), .sd_ras_n(sd_ras_n), .sd_cas_n(sd_cas_n),
        .sd_we_n(sd_we_n), .sd_ba(sd_ba), .sd_a(sd_a), .sd_dqm(sd_dqm),
        .sd_dq_out(sd_dq_out), .sd_dq_oe(sd_dq_oe), .sd_dq_in(sd_dq_in)
    );
endmodule
