// The WikiReader fabric on a MiSTer (DE10-Nano with the SDRAM module), up
// to the framework's ports: the SDRAM pins, the virtual SD card's sector
// interface on hps_io, the keyboard, mouse and joystick events from hps_io,
// the console UART and the video output. The WikiReader's boot flash is a
// block RAM image of the MBR flash (wikireader_flash.sv).
//
// The SD card is MiSTer's SPI-mode SD card on the fabric's SPI pins, so
// the boot loader, Grifo and Linux drive it with the SPI commands of a real
// card. sd_card.sv is the framework's sys/sd_card.sv brought to the SD
// specification where Linux depends on it (make-sd-card.py). Its sectors come
// from the image mounted in the OSD.
module mister_system #(
    parameter integer CLOCK_HZ = 60000000,
    parameter integer SDRAM_INIT_CLOCKS = 12000,
    // 8192 refreshes in 64 ms: one each 7.8 us.
    parameter integer SDRAM_REFRESH_CLOCKS = 460
) (
    input  wire        clk, reset_n,

    // hps_io events: ps2_key[10] and ps2_mouse[24] toggle with each event.
    input  wire [10:0] ps2_key,
    input  wire [24:0] ps2_mouse,
    input  wire [31:0] joystick,

    input  wire        uart_rx,
    output wire        uart_tx,

    // hps_io's sector interface for the mounted image.
    input  wire        img_mounted,
    input  wire [63:0] img_size,
    output wire [31:0] sd_lba,
    output wire        sd_rd, sd_wr,
    input  wire        sd_ack,
    input  wire [8:0]  sd_buff_addr,
    input  wire [7:0]  sd_buff_dout,
    output wire [7:0]  sd_buff_din,
    input  wire        sd_buff_wr,

    output wire        ce_pix, hsync, vsync, hblank, vblank,
    output wire [7:0]  video_r, video_g, video_b,

    output wire        sd_cke, sd_cs_n_ram, sd_ras_n, sd_cas_n, sd_we_n,
    output wire [1:0]  sd_ba,
    output wire [12:0] sd_a,
    output wire [1:0]  sd_dqm,
    output wire [15:0] sd_dq_out,
    output wire        sd_dq_oe,
    input  wire [15:0] sd_dq_in,

    output wire [1:0]  led_n,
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

    wire [2:0] buttons;
    wire touch_rx, pointer_shown;
    wire [7:0] pointer_x, pointer_y;
    mister_input #(.CLOCK_HZ(CLOCK_HZ)) input_events (
        .clk(clk), .reset(reset),
        .ps2_key(ps2_key), .ps2_mouse(ps2_mouse), .joystick(joystick),
        .buttons(buttons), .touch_rx(touch_rx),
        .pointer_x(pointer_x), .pointer_y(pointer_y), .pointer_shown(pointer_shown)
    );

    mister_video video (
        .clk(clk), .reset(reset),
        .scan_fetch(fetch), .scan_load(load), .scan_row_start(row_start),
        .scan_fetch_x(fetch_x), .scan_x(x), .scan_y(y), .scan_black(black),
        .pointer_x(pointer_x), .pointer_y(pointer_y), .pointer_shown(pointer_shown),
        .ce_pix(ce_pix), .hsync(hsync), .vsync(vsync), .hblank(hblank), .vblank(vblank),
        .r(video_r), .g(video_g), .b(video_b)
    );

    wire sd_clk, sd_mosi, sd_miso, sd_cs_n;
    wikireader_primer20k_soc #(
        .STOCK_BOOT(1), .SD_DMA(1), .LANE_RAM(1), .CLOCK_HZ(CLOCK_HZ)
    ) soc (
        .clk(clk), .reset_n(reset_n), .reset(reset), .led_n(led_n),
        .scan_fetch(fetch), .scan_load(load), .scan_row_start(row_start),
        .scan_fetch_x(fetch_x), .scan_x(x), .scan_y(y), .scan_black(black),
        .buttons(buttons), .uart_rx(uart_rx), .touch_rx(touch_rx),
        .uart_tx(uart_tx),
        .sd_miso(sd_miso), .sd_clk(sd_clk), .sd_mosi(sd_mosi), .sd_cs_n(sd_cs_n),
        .ext_i_req(i_req), .ext_i_addr(i_addr), .ext_i_ready(i_ready), .ext_i_rdata(i_rdata),
        .ext_d_valid(d_valid), .ext_d_write(d_write), .ext_d_addr(d_addr), .ext_d_size(d_size),
        .sd_link_strobe(), .sd_link_tx(), .sd_link_ready(1'b0), .sd_link_rx(8'h00),
        .ext_i_upper(16'b0),
        .ext_d_wdata(d_wdata), .ext_d_busy(d_busy), .ext_d_store_busy(d_store_busy),
        .ext_d_ready(d_ready), .ext_d_early(d_early), .ext_d_rdata(d_rdata),
        .ext_v_req(v_req), .ext_v_line(v_line), .ext_v_base(v_base), .ext_v_valid(v_valid),
        .ext_v_index(v_index), .ext_v_word(v_word),
        .retire_valid(retire_valid), .retire_pc(retire_pc)
    );

    // The fabric's fastest SPI clock is a quarter of the CPU clock, within
    // the limit of sd_card.sv: half of clk_spi.
    wire card_miso;
    wikireader_sd_card #(.WIDE(0), .OCTAL(0)) card (
        .clk_sys(clk), .reset(reset),
        .sdhc(1'b1), .img_mounted(img_mounted), .img_size(img_size),
        .sd_lba(sd_lba), .sd_rd(sd_rd), .sd_wr(sd_wr), .sd_ack(sd_ack),
        .sd_buff_addr(sd_buff_addr), .sd_buff_dout(sd_buff_dout), .sd_buff_din(sd_buff_din),
        .sd_buff_wr(sd_buff_wr),
        .clk_spi(clk), .ss(sd_cs_n), .sck(sd_clk), .mosi(sd_mosi), .miso(card_miso)
    );
    assign sd_miso = card_miso;

    // Read data is captured on the falling clock edge, in the pins' input
    // registers, and passes to the controller's input register on the next
    // rising edge: a READ command's first beat reaches the controller four
    // clocks after the command. The SDRAM clock runs 7.9 ns behind the CPU
    // clock (quartus/rtl/pll/pll_0002.v). In TimeQuest the SDRAM clock
    // phases that meet the command pins' checks span 4.0-13.6 ns, and with
    // the falling-edge capture those that meet the read data's span
    // 4.5-11.5 ns. Captured on a rising edge, the read data's span 12.8-19.8
    // ns (or 3.2 ns and below a clock earlier), so the two sets overlap by
    // less than a nanosecond or not at all.
    reg [15:0] dq_fall;
    always @(negedge clk)
        dq_fall <= sd_dq_in;

    onechipbook12_sdram #(
        .READ_LATENCY(4), .INIT_CLOCKS(SDRAM_INIT_CLOCKS),
        .REFRESH_CLOCKS(SDRAM_REFRESH_CLOCKS),
        .DEVICE_FAMILY("Cyclone V"), .RAM_BLOCK_TYPE("M10K")
    ) sdram (
        .clk(clk), .reset(reset),
        .i_req(i_req), .i_addr(i_addr), .i_ready(i_ready), .i_rdata(i_rdata),
        .d_valid(d_valid), .d_write(d_write), .d_addr(d_addr), .d_size(d_size),
        .d_wdata(d_wdata), .d_busy(d_busy), .d_store_busy(d_store_busy), .d_ready(d_ready),
        .d_early(d_early), .d_rdata(d_rdata),
        .v_req(v_req), .v_line(v_line), .v_base(v_base), .v_valid(v_valid),
        .v_index(v_index), .v_word(v_word),
        .sd_cke(sd_cke), .sd_cs_n(sd_cs_n_ram), .sd_ras_n(sd_ras_n), .sd_cas_n(sd_cas_n),
        .sd_we_n(sd_we_n), .sd_ba(sd_ba), .sd_a(sd_a), .sd_dqm(sd_dqm),
        .sd_dq_out(sd_dq_out), .sd_dq_oe(sd_dq_oe), .sd_dq_in(dq_fall)
    );
endmodule
