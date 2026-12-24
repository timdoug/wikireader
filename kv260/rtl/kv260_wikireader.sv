// The WikiReader on the KV260's fabric.
//
// The Primer's stock board fabric (C33 core, S1C33E07 peripherals, LCD
// controller, boot ROM and flash, and the external memory cache) runs at
// CLOCK_HZ, 140 MHz, with the 16-bit timers counting at the WikiReader's
// 60 MHz. Around it:
//
// - the cache's DDR3 application port goes to a 1 MiB second-level cache
//   (kv260_l2.sv) and on to the PS DDR through an AXI HP port, at the
//   ARM's guest RAM buffer;
// - the SD card is kv260_sd_card.sv, its blocks served by the ARM, and
//   bytes reach it over the SPI controller's parallel link, a byte every
//   three clocks, instead of on SCK;
// - the console and the touch panel's serial line come from ARM FIFOs;
// - the LCD's 240x208 image is captured from the panel signals into a
//   bitmap for the ARM to show.
//
// The ARM reaches it all through an AXI-Lite register block in the CPU
// clock domain.
//
//   0x0000  ID, "WRKV"
//   0x0004  control: 0 run (CPU out of reset), 1 SD interrupt enable,
//           2 console interrupt enable
//   0x0008  status: 0 sleeping, 1 CPU fault, 2 console byte waiting,
//           3 SD request waiting, 4 touch FIFO full, 5 console input full,
//           6 console overflow, 7 guest powered off
//
// Grifo powers the guest off by driving P63 high. The guest is then held in
// reset and the panel image reads blank, until a touch byte written to
// 0x0028 switches it on again; that byte is dropped. The image stays blank
// until the first whole panel frame after power-on.
//   0x000c  buttons: 0 random, 1 search, 2 history
//   0x0010  guest RAM physical address, low word
//   0x0014  guest RAM physical address, high word
//   0x0018  completed panel frames
//   0x001c  CPU clocks since run, low word
//   0x0020  console output: a read pops a byte, bit 8 set when one was waiting
//   0x0024  console input: write sends a byte
//   0x0028  touch input: write sends a byte of the touch serial protocol
//   0x002c  AXI error responses
//   0x0030  SD card size in 512-byte blocks
//   0x0034  SD flags: 0 writes kept
//   0x0038  SD request: 31 waiting, 30 write, 1:0 buffer
//   0x003c  SD request block
//   0x0040  SD done: write to complete the request
//   0x0044  SD blocks queued for reading
//   0x0048  SD blocks written
//   0x004c  last completed SD request duration in fabric clocks
//   0x0050  nominal fabric frequency in Hz
//   0x0054  address of the last retired instruction
//   0x0058  instructions retired since run, low word
//   0x0800-0x0dff  SD buffers: read 0, read 1, write, 512 bytes each
//   0x2000-0x3fff  panel image: 208 rows of eight words, bit x of word
//                  x/32 set for a black pixel
module kv260_wikireader #(
    parameter integer CLOCK_HZ = 140000000,
    // The guest's MCLK, the 16-bit timers' rate.
    parameter integer TIMER_HZ = 60000000,
    parameter WIDE_FETCH = 0,
    parameter PIPE_RAM_WRITE = 1,
    parameter integer CACHE_INDEX_BITS = 12,
    // The second-level cache and the AXI master run on clk, and axi_clk
    // and axi_resetn are unused. The block design then clocks the HP port
    // with the WikiReader clock.
    parameter SAME_CLOCK = 1,
    parameter integer ADDR_BITS = 49
) (
    input  wire                 clk,
    input  wire                 resetn,
    input  wire                 axi_clk,
    input  wire                 axi_resetn,
    output wire                 irq,

    input  wire [15:0]          s_axi_awaddr,
    input  wire                 s_axi_awvalid,
    output reg                  s_axi_awready,
    input  wire [31:0]          s_axi_wdata,
    input  wire [3:0]           s_axi_wstrb,
    input  wire                 s_axi_wvalid,
    output reg                  s_axi_wready,
    output wire [1:0]           s_axi_bresp,
    output reg                  s_axi_bvalid,
    input  wire                 s_axi_bready,
    input  wire [15:0]          s_axi_araddr,
    input  wire                 s_axi_arvalid,
    output reg                  s_axi_arready,
    output reg  [31:0]          s_axi_rdata,
    output wire [1:0]           s_axi_rresp,
    output reg                  s_axi_rvalid,
    input  wire                 s_axi_rready,

    output wire [ADDR_BITS-1:0] m_axi_awaddr,
    output wire [7:0]           m_axi_awlen,
    output wire [2:0]           m_axi_awsize,
    output wire [1:0]           m_axi_awburst,
    output wire [3:0]           m_axi_awcache,
    output wire [2:0]           m_axi_awprot,
    output wire                 m_axi_awvalid,
    input  wire                 m_axi_awready,
    output wire [127:0]         m_axi_wdata,
    output wire [15:0]          m_axi_wstrb,
    output wire                 m_axi_wlast,
    output wire                 m_axi_wvalid,
    input  wire                 m_axi_wready,
    input  wire [1:0]           m_axi_bresp,
    input  wire                 m_axi_bvalid,
    output wire                 m_axi_bready,
    output wire [ADDR_BITS-1:0] m_axi_araddr,
    output wire [7:0]           m_axi_arlen,
    output wire [2:0]           m_axi_arsize,
    output wire [1:0]           m_axi_arburst,
    output wire [3:0]           m_axi_arcache,
    output wire [2:0]           m_axi_arprot,
    output wire                 m_axi_arvalid,
    input  wire                 m_axi_arready,
    input  wire [127:0]         m_axi_rdata,
    input  wire [1:0]           m_axi_rresp,
    input  wire                 m_axi_rlast,
    input  wire                 m_axi_rvalid,
    output wire                 m_axi_rready,

    output wire                 retire_valid,
    output wire [31:0]          retire_pc
);
    reg reset = 1;
    always @(posedge clk)
        reset <= !resetn;

    // ------------------------------------------------------------------
    // Registers written by the ARM
    // ------------------------------------------------------------------
    reg run, sd_irq_enable, console_irq_enable;
    reg [2:0] buttons;
    reg [63:0] ram_base;
    reg [31:0] sd_blocks;
    reg sd_writable;
    reg [31:0] frames, run_clocks, last_pc, retired;

    // ------------------------------------------------------------------
    // The board fabric
    // ------------------------------------------------------------------
    wire sleeping_n, fault_n;
    wire guest_on, power_press;
    wire uart_tx, uart_rx, touch_rx;
    wire sd_clk, sd_mosi, sd_cs_n, sd_miso;
    wire touch_scl_low, touch_sda_low;
    wire lcd_dclk, lcd_de, lcd_hs, lcd_vs;
    wire [5:0] lcd_g;
    wire app_cmd_ready, app_wr_ready, app_rd_valid, app_cmd_en, app_wr_en;
    wire [2:0] app_cmd;
    wire [27:0] app_addr;
    wire [127:0] app_wdata, app_rdata;
    wire [15:0] app_mask;

    wire mem_clk = SAME_CLOCK ? clk : axi_clk;
    wire mem_resetn = SAME_CLOCK ? resetn : axi_resetn;
    wire sd_link_strobe, sd_link_ready;
    wire [7:0] sd_link_tx, sd_link_rx;
`ifdef VERILATOR
    // The simulation's cycle profile: an SD transfer, sleep, a data access
    // waiting on a peripheral or DMA, a data access waiting on DDR, and an
    // empty decode stage during a line fill for the fetch port.
    wire [4:0] profile_activity /* verilator public_flat_rd */;
`endif
    wikireader_primer20k_stock_soc #(
        .WIDE_FETCH(WIDE_FETCH), .PIPE_RAM_WRITE(PIPE_RAM_WRITE), .GOWIN_RAM(0), .SD_DMA(1), .SD_LINK(1), .SAME_CLOCK(SAME_CLOCK),
        .PACK_BOOT_ROM(0),
        .CACHE_INDEX_BITS(CACHE_INDEX_BITS),
        .CLOCK_HZ(CLOCK_HZ), .TIMER_HZ(TIMER_HZ), .PANEL_DIV(CLOCK_HZ / 9500000)
    ) soc (
        .clk(clk), .app_clk(mem_clk), .reset_n(resetn && run),
        .buttons(buttons), .uart_rx(uart_rx), .touch_rx(touch_rx),
        // The touch bridge's GT911 probe on I2C fails, so touches arrive
        // in the serial protocol.
        .touch_scl_in(!touch_scl_low), .touch_sda_in(!touch_sda_low),
        .touch_scl_low(touch_scl_low), .touch_sda_low(touch_sda_low),
        .touch_reset_n(), .touch_int_low(),
        .power_press(power_press), .guest_on(guest_on),
        .sd_miso(sd_miso), .uart_tx(uart_tx),
        .sd_clk(sd_clk), .sd_mosi(sd_mosi), .sd_cs_n(sd_cs_n),
        .sd_link_strobe(sd_link_strobe), .sd_link_tx(sd_link_tx),
        .sd_link_ready(sd_link_ready), .sd_link_rx(sd_link_rx),
        .led_n({fault_n, sleeping_n}), .lcd_dclk(lcd_dclk), .lcd_de(lcd_de),
        .lcd_hs(lcd_hs), .lcd_vs(lcd_vs), .lcd_bl(), .lcd_r(), .lcd_g(lcd_g), .lcd_b(),
        .retire_valid(retire_valid), .retire_pc(retire_pc),
`ifdef VERILATOR
        .profile_activity(profile_activity),
`endif
        .app_calibrated(1'b1), .app_cmd_ready(app_cmd_ready),
        .app_wr_ready(app_wr_ready), .app_rd_valid(app_rd_valid),
        .app_cmd_en(app_cmd_en), .app_wr_en(app_wr_en), .app_cmd(app_cmd),
        .app_addr(app_addr), .app_wdata(app_wdata), .app_mask(app_mask), .app_rdata(app_rdata)
    );

    // ------------------------------------------------------------------
    // Guest RAM in the PS DDR
    // ------------------------------------------------------------------
    // The address is set while the CPU is held in reset, so two
    // synchronizer stages see it settled.
    (* async_reg = "true" *) reg [63:0] base_meta, base_axi;
    (* async_reg = "true" *) reg [1:0] axi_errors_sync;
    wire [31:0] axi_errors;
    always @(posedge mem_clk) begin
        base_meta <= ram_base;
        base_axi <= base_meta;
    end
    wire [31:0] l2_misses /* verilator public_flat_rd */;
    wire [31:0] l2_writebacks /* verilator public_flat_rd */;
    wire [31:0] l2_reads /* verilator public_flat_rd */;
    wire [31:0] l2_writes /* verilator public_flat_rd */;
    // The first-level cache addresses x16 DDR3 columns: the 16-byte line
    // number sits above three column bits, with the 16 MiB half in a bank
    // bit.
    wire [20:0] app_line = {app_addr[24], app_addr[22:3]};
    kv260_l2 #(.ADDR_BITS(ADDR_BITS)) ddr (
        .clk(mem_clk), .reset(!mem_resetn), .ram_base(base_axi),
        .mapped(1'b0), .map_write(1'b0), .map_index(14'd0), .map_frame(18'd0),
        .wt_first(21'b0), .wt_end(21'b0),
        .stream_line(21'b0), .stream_taken(1'b0), .stream_hit(), .stream_data(),
        .app_cmd_ready(app_cmd_ready), .app_wr_ready(app_wr_ready),
        .app_cmd_en(app_cmd_en), .app_wr_en(app_wr_en), .app_cmd(app_cmd),
        .app_line(app_line), .app_wdata(app_wdata), .app_mask(app_mask),
        .app_rd_valid(app_rd_valid), .app_rdata(app_rdata),
        .m_axi_awaddr(m_axi_awaddr), .m_axi_awlen(m_axi_awlen), .m_axi_awsize(m_axi_awsize),
        .m_axi_awburst(m_axi_awburst), .m_axi_awcache(m_axi_awcache), .m_axi_awprot(m_axi_awprot),
        .m_axi_awvalid(m_axi_awvalid), .m_axi_awready(m_axi_awready),
        .m_axi_wdata(m_axi_wdata), .m_axi_wstrb(m_axi_wstrb), .m_axi_wlast(m_axi_wlast),
        .m_axi_wvalid(m_axi_wvalid), .m_axi_wready(m_axi_wready),
        .m_axi_bresp(m_axi_bresp), .m_axi_bvalid(m_axi_bvalid), .m_axi_bready(m_axi_bready),
        .m_axi_araddr(m_axi_araddr), .m_axi_arlen(m_axi_arlen), .m_axi_arsize(m_axi_arsize),
        .m_axi_arburst(m_axi_arburst), .m_axi_arcache(m_axi_arcache), .m_axi_arprot(m_axi_arprot),
        .m_axi_arvalid(m_axi_arvalid), .m_axi_arready(m_axi_arready),
        .m_axi_rdata(m_axi_rdata), .m_axi_rresp(m_axi_rresp), .m_axi_rlast(m_axi_rlast),
        .m_axi_rvalid(m_axi_rvalid), .m_axi_rready(m_axi_rready),
        .errors(axi_errors), .misses(l2_misses), .writebacks(l2_writebacks),
        .reads(l2_reads), .writes(l2_writes)
    );
    // The error count is read for diagnosis only; a torn value is harmless.
    (* async_reg = "true" *) reg [31:0] errors_meta, errors_cpu;
    always @(posedge clk) begin
        errors_meta <= axi_errors;
        errors_cpu <= errors_meta;
    end

    // ------------------------------------------------------------------
    // SD card, console and touch
    // ------------------------------------------------------------------
    wire sd_request, sd_request_write;
    wire [1:0] sd_request_buffer;
    wire [31:0] sd_request_block, sd_buffer_rdata, sd_blocks_read, sd_blocks_written;
    reg sd_done, sd_buffer_write;
    // Count from request assertion through the edge that accepts DONE. The
    // interval includes interrupt delivery, host I/O and the AXI-Lite copy.
    reg [31:0] sd_age, sd_last_cycles;
    always @(posedge clk) begin
        if (!resetn || !run) begin
            sd_age <= 0;
            sd_last_cycles <= 0;
        end else if (sd_request) begin
            if (sd_done)
                sd_last_cycles <= (&sd_age) ? sd_age : sd_age + 1'b1;
            if (!(&sd_age))
                sd_age <= sd_age + 1'b1;
        end else begin
            sd_age <= 0;
        end
    end

    reg [8:0] sd_buffer_word;
    reg [31:0] sd_buffer_wdata;
    // Power-off cuts the card supply on a WikiReader, so the card starts
    // from power-up at the next boot.
    kv260_sd_card card (
        .clk(clk), .reset(reset || !run || !guest_on), .sck(sd_clk), .mosi(sd_mosi), .cs_n(sd_cs_n),
        .link_strobe(sd_link_strobe), .link_tx(sd_link_tx),
        .link_ready(sd_link_ready), .link_rx(sd_link_rx),
        .miso(sd_miso), .blocks(sd_blocks), .writable(sd_writable),
        .request(sd_request), .request_write(sd_request_write),
        .request_buffer(sd_request_buffer), .request_block(sd_request_block), .done(sd_done),
        .arm_write(sd_buffer_write), .arm_word(sd_buffer_word), .arm_wdata(sd_buffer_wdata),
        .arm_rdata(sd_buffer_rdata), .blocks_read(sd_blocks_read), .blocks_written(sd_blocks_written)
    );

    reg console_pop, console_push, touch_push;
    reg [7:0] push_data;
    wire console_valid, console_overflow, console_full, touch_full;
    wire [7:0] console_data;
    kv260_uart_rx #(.CLOCK_HZ(CLOCK_HZ), .BAUD(57600)) console_out (
        .clk(clk), .reset(reset), .rx(uart_tx), .pop(console_pop),
        .valid(console_valid), .data(console_data), .overflow(console_overflow)
    );
    kv260_uart_tx #(.CLOCK_HZ(CLOCK_HZ), .BAUD(57600)) console_in (
        .clk(clk), .reset(reset), .push(console_push), .data(push_data),
        .full(console_full), .tx(uart_rx)
    );
    // A touch while the guest is off is the power switch, not a touch.
    assign power_press = touch_push && !guest_on;
    kv260_uart_tx #(.CLOCK_HZ(CLOCK_HZ), .BAUD(9600)) touch_in (
        .clk(clk), .reset(reset), .push(touch_push && guest_on), .data(push_data),
        .full(touch_full), .tx(touch_rx)
    );

    // ------------------------------------------------------------------
    // Panel capture
    // ------------------------------------------------------------------
    // The panel shows the guest image centred in 480x272: columns 120 to
    // 359 of rows 32 to 239. Pixels are counted from the falling vertical
    // sync and sampled on rising dot clocks.
    reg last_dclk, last_vs;
    reg [8:0] px;
    reg [8:0] py;
    reg [31:0] pixels;
    reg capture_write;
    reg [10:0] capture_word;
    reg [31:0] capture_data;
    reg [31:0] image [0:2047] /* verilator public_flat_rd */;
    reg [31:0] image_q;
    reg [10:0] image_read;
    // Set by the first whole frame after power-on, cleared at power-off.
    reg image_valid;
    wire [8:0] gx = px - 9'd120;
    wire [8:0] gy = py - 9'd32;
    wire in_guest = px >= 120 && px < 360 && py >= 32 && py < 240;
    always @(posedge clk) begin
        last_dclk <= lcd_dclk;
        capture_write <= 0;
        if (lcd_dclk && !last_dclk) begin
            last_vs <= lcd_vs;
            if (last_vs && !lcd_vs) begin
                px <= 0;
                py <= 0;
                if (py == 272) begin
                    frames <= frames + 1'b1;
                    image_valid <= guest_on;
                end
            end else if (lcd_de) begin
                if (in_guest) begin
                    pixels <= {!lcd_g[0], pixels[31:1]};
                    if (gx[4:0] == 31 || gx == 239) begin
                        capture_write <= 1;
                        capture_word <= {gy[7:0], gx[7:5]};
                        capture_data <= gx == 239 ? {16'b0, !lcd_g[0], pixels[31:17]}
                                                  : {!lcd_g[0], pixels[31:1]};
                    end
                end
                if (px == 479) begin
                    px <= 0;
                    py <= py + 1'b1;
                end else begin
                    px <= px + 1'b1;
                end
            end
        end
        if (!guest_on)
            image_valid <= 0;
        if (reset) begin
            frames <= 0;
            image_valid <= 0;
        end
    end
    always @(posedge clk) begin
        if (capture_write)
            image[capture_word] <= capture_data;
        image_q <= image[image_read];
    end

    // ------------------------------------------------------------------
    // AXI-Lite
    // ------------------------------------------------------------------
    assign s_axi_bresp = 2'b00;
    assign s_axi_rresp = 2'b00;
    reg [15:0] waddr, raddr;
    reg have_waddr, have_wdata;
    reg [31:0] wdata;
    reg [1:0] read_stage;
    reg [31:0] reg_data;
    wire [31:0] status = {24'b0, !guest_on, console_overflow, console_full, touch_full, sd_request,
                          console_valid, !fault_n, !sleeping_n};
    assign irq = (sd_irq_enable && sd_request) || (console_irq_enable && console_valid);

    // Where the CPU is, for board debugging without a probe.
    always @(posedge clk) begin
        if (reset || !run) begin
            last_pc <= 0;
            retired <= 0;
        end else if (retire_valid) begin
            last_pc <= retire_pc;
            retired <= retired + 1'b1;
        end
    end

    always @(posedge clk) begin
        sd_done <= 0;
        sd_buffer_write <= 0;
        console_pop <= 0;
        console_push <= 0;
        touch_push <= 0;
        if (run)
            run_clocks <= run_clocks + 1'b1;
        if (reset) begin
            s_axi_awready <= 0;
            s_axi_wready <= 0;
            s_axi_bvalid <= 0;
            s_axi_arready <= 0;
            s_axi_rvalid <= 0;
            have_waddr <= 0;
            have_wdata <= 0;
            read_stage <= 0;
            run <= 0;
            sd_irq_enable <= 0;
            console_irq_enable <= 0;
            buttons <= 0;
            ram_base <= 0;
            sd_blocks <= 0;
            sd_writable <= 0;
            run_clocks <= 0;
        end else begin
            // Writes: take the address and data, apply them, respond.
            s_axi_awready <= !have_waddr && !s_axi_awready && s_axi_awvalid;
            s_axi_wready <= !have_wdata && !s_axi_wready && s_axi_wvalid;
            if (s_axi_awready) begin
                waddr <= s_axi_awaddr;
                have_waddr <= 1;
            end
            if (s_axi_wready) begin
                wdata <= s_axi_wdata;
                have_wdata <= 1;
            end
            if (have_waddr && have_wdata && !s_axi_bvalid) begin
                have_waddr <= 0;
                have_wdata <= 0;
                s_axi_bvalid <= 1;
                if (waddr[15:11] == 5'b00001) begin
                    sd_buffer_write <= 1;
                    sd_buffer_word <= waddr[10:2];
                    sd_buffer_wdata <= wdata;
                end else if (waddr[15:11] == 0) case (waddr[10:2])
                    9'h001: begin
                        if (!run && wdata[0])
                            run_clocks <= 0;
                        run <= wdata[0];
                        sd_irq_enable <= wdata[1];
                        console_irq_enable <= wdata[2];
                    end
                    9'h003: buttons <= wdata[2:0];
                    9'h004: ram_base[31:0] <= wdata;
                    9'h005: ram_base[63:32] <= wdata;
                    9'h009: begin console_push <= 1; push_data <= wdata[7:0]; end
                    9'h00a: begin touch_push <= 1; push_data <= wdata[7:0]; end
                    9'h00c: sd_blocks <= wdata;
                    9'h00d: sd_writable <= wdata[0];
                    9'h010: sd_done <= 1;
                    default: begin end
                endcase
            end
            if (s_axi_bvalid && s_axi_bready)
                s_axi_bvalid <= 0;

            // Reads: two clocks for the memories, then respond.
            s_axi_arready <= 0;
            if (read_stage == 0 && !s_axi_rvalid && s_axi_arvalid && !s_axi_arready &&
                !(have_waddr && have_wdata)) begin
                s_axi_arready <= 1;
                raddr <= s_axi_araddr;
                read_stage <= 1;
                sd_buffer_word <= s_axi_araddr[10:2];
                image_read <= s_axi_araddr[12:2];
                case (s_axi_araddr[11:2])
                    10'h000: reg_data <= 32'h57524b56;
                    10'h001: reg_data <= {29'b0, console_irq_enable, sd_irq_enable, run};
                    10'h002: reg_data <= status;
                    10'h003: reg_data <= {29'b0, buttons};
                    10'h004: reg_data <= ram_base[31:0];
                    10'h005: reg_data <= ram_base[63:32];
                    10'h006: reg_data <= frames;
                    10'h007: reg_data <= run_clocks;
                    10'h008: begin
                        reg_data <= {23'b0, console_valid, console_data};
                        console_pop <= console_valid && s_axi_araddr[15:11] == 0;
                    end
                    10'h00b: reg_data <= errors_cpu;
                    10'h00c: reg_data <= sd_blocks;
                    10'h00d: reg_data <= {31'b0, sd_writable};
                    10'h00e: reg_data <= {sd_request, sd_request_write, 28'b0, sd_request_buffer};
                    10'h00f: reg_data <= sd_request_block;
                    10'h011: reg_data <= sd_blocks_read;
                    10'h012: reg_data <= sd_blocks_written;
                    10'h013: reg_data <= sd_last_cycles;
                    10'h014: reg_data <= CLOCK_HZ;
                    10'h015: reg_data <= last_pc;
                    10'h016: reg_data <= retired;
                    default: reg_data <= 0;
                endcase
            end else if (read_stage == 1) begin
                read_stage <= 2;
            end else if (read_stage == 2) begin
                read_stage <= 0;
                s_axi_rvalid <= 1;
                s_axi_rdata <= raddr[15:13] == 3'b001 ? (image_valid ? image_q : 32'b0) :
                               raddr[15:11] == 5'b00001 ? sd_buffer_rdata : reg_data;
            end
            if (s_axi_rvalid && s_axi_rready)
                s_axi_rvalid <= 0;
        end
    end
endmodule
