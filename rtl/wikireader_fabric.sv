// The WikiReader fabric of every FPGA board: the C33 core, internal RAM,
// the boot ROM, the I/O block, the LCD controller, and ports for a board's
// external memory, display scanner, SD card and console.
//
// The core's fetch port reads internal RAM, the boot ROM and the external
// memory cache. The data port is shared with the SD card DMA controller
// and reaches internal RAM, external memory and the peripherals.
//
// The display scanner sits outside the fabric. It walks the 240x208 guest
// image (scan_x, scan_y) and gets each dot's colour on scan_black. scan_fetch
// marks the clock eight dots ahead of the 32-dot group at scan_fetch_x,
// scan_load the first clock of a group's first dot, and scan_row_start the
// first clock of each line that shows a guest row, with scan_y holding the
// row (see panel_480x272.sv).
module wikireader_fabric #(
    parameter STOCK_BOOT = 0,
    parameter RUNTIME_IO = 1,
    parameter GOWIN_RAM = 0,
    // Internal RAM as four byte lanes of fabric_lane_ram, a module the
    // board supplies (the OneChipBook-12's maps each lane to M4K blocks).
    parameter LANE_RAM = 0,
    parameter ITERATIVE_MULTIPLY = 0,
    parameter integer RAM_BITS = 25,
    parameter SD_DMA = 0,
    parameter SD_LINK = 0,
    // The SPI controller's SCK at twice the selected rate (wikireader_spi).
    parameter FAST_SCK = 0,
    parameter WIDE_FETCH = 0,
    parameter PIPE_RAM_WRITE = 0,
    // Read the LCD, GPIO, interrupt, clock and SDRAM registers back from
    // one 128-word RAM with a registered read address, a single block RAM,
    // instead of each block's own distributed RAM.
    parameter SHARED_REG_RAM = 0,
    // The timer channels built (wikireader_timer16).
    parameter [5:0] TIMER_CHANNELS = 6'h3f,
    parameter integer CLOCK_HZ = 27000000,
    parameter integer TIMER_HZ = CLOCK_HZ,
    // A 512 x 32 block can also hold the 256-word boot ROM.
    parameter PACK_BOOT_ROM = 0,
    // Build the boot ROM from logic, for a device with every block RAM in
    // use (Quartus attributes).
    parameter BOOT_ROM_LOGIC = 0,
    // The board revision straps and the PS/2 keyboard port
    // (wikireader_boot_io).
    parameter [3:0] BOARD_STRAPS = 4'hf,
    parameter integer NATIVE_WIDTH = 0,
    parameter PS2_PORT = 0,
    // The Ethernet MAC (wikireader_boot_io), and with it the board-features
    // word at 0x301af8.
    parameter ETHERNET = 0
) (
    input  wire       clk,
    input  wire       reset_n,
    output reg        reset,
    output wire [1:0] led_n,
    // P63 driven high, the guest power-off request (wikireader_gpio).
    output wire       power_off,
    input  wire       scan_fetch, scan_load, scan_row_start,
    input  wire [7:0] scan_fetch_x, scan_x, scan_y,
    output wire       scan_black,
    input  wire [2:0] buttons,
    input  wire       uart_rx, touch_rx, sd_miso,
    output wire       uart_tx, sd_clk, sd_mosi, sd_cs_n,
    // A scan code byte from the keyboard of the board, used with PS2_PORT.
    input  wire       ps2_valid,
    input  wire [7:0] ps2_byte,
    // The RMII PHY and the MDIO bus, used with ETHERNET.
    input  wire       eth_clk, eth_crs_dv, eth_rx_er, eth_mdio_in,
    input  wire [1:0] eth_rxd,
    output wire       eth_tx_en, eth_mdc, eth_mdio_out, eth_mdio_drive,
    output wire [1:0] eth_txd,
    // The SD card's byte link, used with SD_LINK.
    output wire       sd_link_strobe,
    output wire [7:0] sd_link_tx,
    input  wire       sd_link_ready,
    input  wire [7:0] sd_link_rx,

    // External memory. The fetch port follows the core's instruction port.
    // ext_d_valid marks a data request accepted on this clock edge, and
    // ext_d_busy holds every data request off, and ext_d_early marks a
    // read's data on ext_d_rdata a cycle ahead of its ext_d_ready.
    output wire        ext_i_req,
    output wire [RAM_BITS-1:0] ext_i_addr,
    input  wire        ext_i_ready,
    input  wire [15:0] ext_i_rdata, ext_i_upper,
    output wire        ext_d_valid, ext_d_write,
    output wire [RAM_BITS-1:0] ext_d_addr,
    output wire [1:0]  ext_d_size,
    output wire [31:0] ext_d_wdata,
    input  wire        ext_d_busy, ext_d_store_busy, ext_d_ready, ext_d_early,
    input  wire [31:0] ext_d_rdata,
    // The external memory's display row buffer: a request for two lines,
    // and the lines it holds.
    output wire        ext_v_req,
    output wire [RAM_BITS-5:0] ext_v_line,
    input  wire [RAM_BITS-5:0] ext_v_base,
    input  wire [1:0]  ext_v_valid,
    output wire [2:0]  ext_v_index,
    input  wire [31:0] ext_v_word,
    output wire [RAM_BITS-7:0] native_base,
    input  wire        native_req,
    input  wire [RAM_BITS-5:0] native_line,
    input  wire [2:0]  native_index,
    output wire [1:0]  native_valid,
    output wire [31:0] native_word,
    output wire        retire_valid,
    output wire [31:0] retire_pc
);
    // A reset lasts 64 clocks past the button's release (128 with the
    // shared register RAM), the time taken by the peripherals' register RAMs
    // to return to their reset values.
    localparam integer RESET_BITS = SHARED_REG_RAM ? 7 : 6;
    reg [2:0] reset_sync = 3'b111;
    reg [RESET_BITS-1:0] reset_count = 0;
    initial reset = 1;
    always @(posedge clk) begin
        reset_sync <= {reset_sync[1:0], !reset_n};
        if (reset_sync[2]) begin
            reset_count <= 0;
            reset <= 1;
        end else begin
            reset_count <= reset_count + 1'b1;
            if (&reset_count)
                reset <= 0;
        end
    end
    wire sleeping, fault;

    wire c_i_req, c_i_ready, c_d_req, c_d_write, c_d_busy, c_d_ready, c_d_early;
    wire [31:0] c_i_addr, c_d_addr, c_d_wdata, d_rdata;
    wire [15:0] c_i_rdata, c_i_upper;
    wire [1:0] c_d_size;
    wire dma_valid, dma_write;
    wire [31:0] dma_addr, dma_wdata;
    wire [1:0] dma_size;
    wire sdram_command, ivram_area0;
    wire irq_valid, wake, slp_auto_wake;
    wire [7:0] irq_vector;
    wire [3:0] irq_level;
    wire [15:0] retire_insn;
    // The board clock keeps running during guest clock changes. A completed
    // SLP in the E07's automatic wake mode resumes on the following edge.
    wire core_wake = wake || (retire_valid && retire_insn == 16'h0040 && slp_auto_wake);

    // Both ready signals come from a block RAM's tag output through a
    // compare, and the core gates most of its state with them. The markers
    // make the mapper place them last in the logic they feed. They exist
    // only during synthesis (late_lib.v).
    wire core_i_ready, core_d_ready;
`ifdef PRIMER_LATE_HINTS
    primer_late ready_hint_i (.A(c_i_ready), .Y(core_i_ready));
    primer_late ready_hint_d (.A(c_d_ready), .Y(core_d_ready));
`else
    assign core_i_ready = c_i_ready;
    assign core_d_ready = c_d_ready;
`endif
    c33_core #(.WIDE_FETCH(WIDE_FETCH), .ITERATIVE_MULTIPLY(ITERATIVE_MULTIPLY), .EXTENDED(0)) core (
        .clk(clk), .reset(reset),
        .i_req(c_i_req), .i_addr(c_i_addr), .i_ready(core_i_ready), .i_rdata(c_i_rdata), .i_upper(c_i_upper),
        .d_copy(),
        .d_req(c_d_req), .d_write(c_d_write), .d_addr(c_d_addr), .d_size(c_d_size),
        .d_wdata(c_d_wdata), .d_busy(c_d_busy), .d_ready(core_d_ready), .snoop(29'b0), .d_early(c_d_early),
        .d_rdata(d_rdata),
        .irq_valid(irq_valid), .irq_vector(irq_vector), .irq_level(irq_level), .irq_ack(),
        .nmi(1'b0), .wake(core_wake), .sleeping(sleeping), .fault(fault),
        .retire_valid(retire_valid), .retire_pc(retire_pc), .retire_pair(), .retire_prefix(),
        .retire_insn(retire_insn),
        .extended(1'b0), .i_fault(1'b0), .i_cause(4'd0), .d_fault(1'b0), .d_cause(4'd0),
        .d_xlat_ok(1'b1), .d_paddr(32'd0), .mem_idle(1'b1),
        .i_user(), .i_hint(), .d_hint(), .d_soon(), .d_access(), .d_user(), .d_probe(), .d_phys(), .xlat_on(), .ptbr_value(),
        .tlb_flush(), .walk_abort(), .fault_clear(), .fetch_restart(), .double_fault(),
        .df_pc(), .df_psr(), .df_address(), .df_vector(), .df_stage()
    );
    assign led_n = {~fault, ~sleeping};

    // The three internal RAM windows occupy three banks of 2048 words:
    // A0RAM, then IVRAM across the second bank and half of the third, then
    // DSTRAM in the third bank's upper half. The result holds a mapped flag,
    // the bank and the word within it. The bank and word are correct only
    // for a mapped address, which bits 19, 14 and 13 place: an access to
    // any other address is discarded. The region compares on the upper
    // address bits then feed only the mapped flag and stay off the RAMs'
    // address inputs.
    function automatic [13:0] ram_slot(input [31:0] a, input area0);
        reg low, a0, moved, iv, ds;
        begin
            low = a[31:15] == 0;
            a0 = low && a[14:13] == 0;
            moved = area0 && low && (a[14:13] == 1 || (a[14:13] == 2 && !a[12]));
            iv = !area0 && a[31:14] == 18'h00020 && !(a[13] && a[12]);
            ds = a[31:11] == 21'h000108;
            ram_slot = {a0 || moved || iv || ds,
                        a[19] ? (a[14] ? 2'd2 : {a[13], !a[13]}) : a[14:13],
                        a[12] || (a[19] && a[14]), a[11:2]};
        end
    endfunction
    function automatic external(input [31:0] a);
        external = STOCK_BOOT != 0 && a[31:RAM_BITS] == (32-RAM_BITS)'(32'h10000000 >> RAM_BITS) && !sdram_command;
    endfunction

    // ------------------------------------------------------------------
    // Data port
    // ------------------------------------------------------------------
    // The DMA controller takes the port ahead of the core. Each accepted
    // request is answered by exactly one of the three ready strobes.
    reg pend, pend_dma, ram_ready, io_strobe, io_ready;
    wire dma_grant = SD_DMA != 0 && dma_valid && !(pend && pend_dma);
    // The core is told the port is busy while a DMA transfer is outstanding,
    // so its request must not be accepted on the edge that completes one.
    wire dma_outstanding = pend && pend_dma;
    wire p_req = dma_grant || (c_d_req && !dma_outstanding);
    wire p_write = dma_grant ? dma_write : c_d_write;
    wire [31:0] p_addr = dma_grant ? dma_addr : c_d_addr;
    wire [1:0] p_size = dma_grant ? dma_size : c_d_size;
    wire [31:0] p_wdata = dma_grant ? dma_wdata : c_d_wdata;
    wire any_ready = ram_ready || io_ready || ext_d_ready;
    wire p_busy = p_write ? ext_d_store_busy : ext_d_busy;
    wire p_accept = p_req && !p_busy && (!pend || any_ready);
    wire [13:0] p_slot = ram_slot(p_addr, ivram_area0);
    wire p_ram = p_slot[13];
    wire p_external = external(p_addr);
    wire io_accept = p_accept && !p_ram && !p_external;
    assign c_d_busy = (c_d_write ? ext_d_store_busy : ext_d_busy) || dma_grant || dma_outstanding;
    assign c_d_ready = any_ready && !pend_dma;
    assign c_d_early = ext_d_early && !pend_dma;
    wire dma_ready = any_ready && pend_dma;
    assign ext_d_valid = p_accept && p_external;
    assign ext_d_write = p_write;
    assign ext_d_addr = p_addr[RAM_BITS-1:0];
    assign ext_d_size = p_size;
    assign ext_d_wdata = p_wdata;

    // The peripherals take a registered request in the cycle after it is
    // accepted and their answer is registered again.
    reg io_write;
    reg [31:0] io_addr, io_wdata, io_data;
    reg [1:0] io_size, ram_byte, b_bank;
    wire [4:0] io_shift = {io_addr[1:0], 3'b0};
    wire [31:0] b_word;
    assign d_rdata = ram_ready ? b_word >> {ram_byte, 3'b0} : io_ready ? io_data : ext_d_rdata;
    always @(posedge clk) begin
        io_write <= p_write;
        io_addr <= p_addr;
        io_size <= p_size;
        io_wdata <= p_wdata;
        ram_byte <= p_addr[1:0];
        b_bank <= p_slot[12:11];
        if (reset) begin
            pend <= 0;
            pend_dma <= 0;
            ram_ready <= 0;
            io_strobe <= 0;
            io_ready <= 0;
        end else begin
            if (any_ready)
                pend <= 0;
            if (p_accept) begin
                pend <= 1;
                pend_dma <= dma_grant;
            end
            ram_ready <= p_accept && p_ram;
            io_strobe <= io_accept;
            io_ready <= io_strobe;
        end
    end

    // ------------------------------------------------------------------
    // Fetch port and the video reads that share its RAM port
    // ------------------------------------------------------------------
    wire [31:0] pixel_address, lcd_read;
    wire [3:0] lcd_storage_lanes, boot_storage_lanes;
    wire [31:0] lcd_storage_wdata, boot_storage_wdata, storage_word;
    wire [7:0] x = scan_x, y = scan_y, fetch_x = scan_fetch_x;
    wire pixel_valid;
    wire video_fetch = scan_fetch, video_load = scan_load, video_row_start = scan_row_start;
    reg [2:0] video_column;
    reg [7:0] video_row;
    reg [6:0] video_stage;
    reg [13:0] video_slot;
    reg video_take;
    reg [31:0] next_word, shown_word;
    reg next_valid, shown_valid;
    // An image in external memory is read a row at a time. At the start
    // of a scan line the row's first word address goes through the LCD
    // controller, and the two memory lines from there are requested.
    reg video_row_probe, video_ext, video_hit, video_second;
    reg [1:0] video_word;
    wire [RAM_BITS-5:0] ext_v_next = ext_v_base + 1'b1;
    // FPGA-only LCD extension. A tagged word selects a 128-byte aligned
    // RAM address. Any ordinary MADD write hands scanout back to the LCD.
    reg [RAM_BITS-7:0] wide_base;
    wire extension = NATIVE_WIDTH != 0 && io_addr == 32'h00301afc;
    // The board-features word, in a reserved word of the LCD controller: the
    // tag 0x5746 and a bit for each device that a WikiReader is without.
    // Bit 0 is the Ethernet MAC.
    wire features = ETHERNET != 0 && io_addr == 32'h00301af8;
    always @(posedge clk) begin
        if (reset)
            wide_base <= 0;
        else if (io_strobe && io_write) begin
            if (extension && io_size == 2)
                wide_base <= {io_wdata[31:RAM_BITS] == (32-RAM_BITS)'(32'h10000000 >> RAM_BITS) &&
                              io_wdata[6:0] == 7'h55, io_wdata[RAM_BITS-1:7]};
            else if (io_addr[31:2] == 30'h000c069c)
                wide_base <= 0;
        end
    end
    assign native_base = NATIVE_WIDTH != 0 ? wide_base : '0;
    assign native_word = ext_v_word;
    assign native_valid = ext_v_valid;
    reg lcd_req;
    reg [RAM_BITS-5:0] lcd_line;
    assign ext_v_req = native_base[RAM_BITS-7] ? native_req : lcd_req;
    assign ext_v_line = native_base[RAM_BITS-7] ? native_line : lcd_line;
    assign ext_v_index = native_base[RAM_BITS-7] ? native_index : {video_second, video_word};

    wire [13:0] i_slot = ram_slot(c_i_addr, ivram_area0);
    wire [10:0] a_index = video_take ? video_slot[10:0] : i_slot[10:0];
    wire [31:0] a_word;
    reg [1:0] a_bank;
    reg i_ram, i_ext, i_rom, i_none, i_half;
    wire [31:0] rom_word;
    assign ext_i_req = c_i_req && external(c_i_addr);
    assign ext_i_addr = c_i_addr[RAM_BITS-1:0];
    assign c_i_ready = i_ram || ext_i_ready || (i_rom && !io_strobe) || i_none;
    assign c_i_rdata = i_ram ? (i_half ? a_word[31:16] : a_word[15:0]) :
                       i_ext ? ext_i_rdata :
                       i_rom ? (i_half ? rom_word[31:16] : rom_word[15:0]) : 16'b0;
    assign c_i_upper = i_ram ? a_word[31:16] : i_ext ? ext_i_upper : i_rom ? rom_word[31:16] : 16'b0;
    wire i_rom_selected = STOCK_BOOT != 0 && c_i_addr[31:10] == 22'h003001;
    always @(posedge clk) begin
        a_bank <= video_take ? video_slot[12:11] : i_slot[12:11];
        i_half <= c_i_addr[1];
        i_ram <= c_i_req && !video_take && i_slot[13];
        i_ext <= external(c_i_addr);
        i_rom <= c_i_req && i_rom_selected;
        i_none <= c_i_req && !i_slot[13] && !external(c_i_addr) && !i_rom_selected;
        if (reset) begin
            i_ram <= 0;
            i_rom <= 0;
            i_none <= 0;
        end
    end

    // A group's word address leaves the LCD controller three clocks after
    // the coordinates are held, and the word is read two clocks later.
    wikireader_lcdc #(.REGISTERED(1), .SHARED_STORAGE(SHARED_REG_RAM)) lcd (
        .clk(clk), .reset(reset),
        .write(io_strobe && io_write && io_addr[31:8] == 24'h00301a),
        .size(io_size), .offset(io_addr[7:0]), .wdata(io_wdata), .rdata(lcd_read),
        .storage_lanes(lcd_storage_lanes), .storage_wdata(lcd_storage_wdata),
        .storage_word(storage_word),
        .x({video_column, 5'b0}), .y(video_row), .pixel_valid(pixel_valid),
        .pixel_address(pixel_address), .pixel_bit(), .ivram_area0(ivram_area0)
    );
    always @(posedge clk) begin
        if (video_fetch) begin
            video_column <= fetch_x[7:5];
            video_row <= y;
            video_row_probe <= 0;
        end else if (video_row_start) begin
            video_column <= 0;
            video_row <= y;
            video_row_probe <= 1;
        end
        video_stage <= {video_stage[5:0], video_fetch || video_row_start};
        video_slot <= ram_slot(pixel_address, ivram_area0);
        video_ext <= external(pixel_address);
        video_second <= pixel_address[RAM_BITS-1:4] != ext_v_base;
        video_hit <= (pixel_address[RAM_BITS-1:4] == ext_v_base && ext_v_valid[0]) ||
                     (pixel_address[RAM_BITS-1:4] == ext_v_next && ext_v_valid[1]);
        video_word <= pixel_address[3:2];
        video_take <= video_stage[4] && !video_row_probe;
        lcd_req <= video_stage[4] && video_row_probe && pixel_valid && external(pixel_address);
        lcd_line <= pixel_address[RAM_BITS-1:4];
        if (video_stage[6] && !video_row_probe) begin
            next_word <= video_ext ? ext_v_word : a_word;
            next_valid <= pixel_valid && (video_ext ? video_hit : video_slot[13]);
        end
        if (video_load) begin
            shown_word <= next_word;
            shown_valid <= next_valid;
        end
        if (reset) begin
            video_stage <= 0;
            video_take <= 0;
            video_row_probe <= 0;
            lcd_req <= 0;
        end
    end

    assign scan_black = shown_valid && shown_word[{x[4:3], ~x[2:0]}];

    // ------------------------------------------------------------------
    // Internal RAM
    // ------------------------------------------------------------------
    wire b_write = p_accept && p_write && p_ram;
    wire [3:0] b_lanes = (p_size == 0 ? 4'b0001 : p_size == 1 ? 4'b0011 : 4'b1111) << p_addr[1:0];
    wire [31:0] b_wdata = p_wdata << {p_addr[1:0], 3'b0};
    genvar bank, lane;
    generate if (GOWIN_RAM) begin : vendor_ram
        // The DPBs initialize to zero, matching the stock boot's empty
        // internal RAM.
        wire [31:0] a_q [0:2], b_q [0:2];
        for (bank = 0; bank < 3; bank = bank + 1) begin : bank_ram
            for (lane = 0; lane < 4; lane = lane + 1) begin : lane_ram
                primer_dpram #(.ADDR_BITS(11), .WIDTH(8), .GOWIN_RAM(1)) ram (
                    .clk(clk), .a_addr(a_index), .a_dout(a_q[bank][8*lane +: 8]),
                    .b_we({1'b0, b_write && p_slot[12:11] == bank && b_lanes[lane]}),
                    .b_addr(p_slot[10:0]), .b_din(b_wdata[8*lane +: 8]),
                    .b_dout(b_q[bank][8*lane +: 8])
                );
            end
        end
        assign a_word = a_q[a_bank];
        assign b_word = b_q[b_bank];
    end else if (LANE_RAM) begin : lane_ram
        wire [12:0] a_slot = {video_take ? video_slot[12:11] : i_slot[12:11], a_index};
        for (lane = 0; lane < 4; lane = lane + 1) begin : lane_block
            fabric_lane_ram ram (
                .clk(clk), .a_addr(a_slot), .a_dout(a_word[lane*8 +: 8]),
                .b_we(b_write && b_lanes[lane]), .b_addr(p_slot[12:0]),
                .b_din(b_wdata[lane*8 +: 8]), .b_dout(b_word[lane*8 +: 8])
            );
        end
    end else begin : inferred_ram
        reg [31:0] ram [0:5631] /* verilator public_flat_rd */;
        reg [31:0] a_q, b_q;
        wire [12:0] a_slot = {video_take ? video_slot[12:11] : i_slot[12:11], a_index};
        if (STOCK_BOOT) begin : stock_init
            initial $readmemh("build/primer-stock/ram.hex", ram);
        end else begin : display_init
            initial $readmemh("build/primer-display.hex", ram);
        end
        if (PIPE_RAM_WRITE) begin : posted
            // Replicate the two read ports on BRAM. Both copies take the
            // previous cycle's registered write. Forward its enabled bytes
            // on an address collision, including instruction and LCD reads.
            reg [12:0] write_slot;
            reg [31:0] write_data, forward_data;
            reg [3:0] enables, forward_a, forward_b;
            always @(posedge clk) begin
                write_slot <= p_slot[12:0];
                write_data <= b_wdata;
                enables <= !reset && b_write ? b_lanes : 4'b0;
                forward_data <= write_data;
                forward_a <= a_slot == write_slot ? enables : 4'b0;
                forward_b <= p_slot[12:0] == write_slot ? enables : 4'b0;
            end
            for (lane = 0; lane < 4; lane = lane + 1) begin : write_lane
                always @(posedge clk)
                    if (enables[lane])
                        ram[write_slot][lane*8 +: 8] <= write_data[lane*8 +: 8];
                assign a_word[lane*8 +: 8] = forward_a[lane] ? forward_data[lane*8 +: 8] : a_q[lane*8 +: 8];
                assign b_word[lane*8 +: 8] = forward_b[lane] ? forward_data[lane*8 +: 8] : b_q[lane*8 +: 8];
            end
        end else begin : direct
            for (lane = 0; lane < 4; lane = lane + 1) begin : write_lane
                always @(posedge clk)
                    if (b_write && b_lanes[lane])
                        ram[p_slot[12:0]][lane*8 +: 8] <= b_wdata[lane*8 +: 8];
            end
            assign a_word = a_q;
            assign b_word = b_q;
        end
        always @(posedge clk) begin
            a_q <= ram[a_slot];
            b_q <= ram[p_slot[12:0]];
        end
    end endgenerate

    // ------------------------------------------------------------------
    // Boot ROM and peripherals
    // ------------------------------------------------------------------
    wire [31:0] boot_io_data;
    wire [31:0] reset_entry = STOCK_BOOT ? 32'h00c00400 : 32'h00000400;
    localparam PACKED_ROM = STOCK_BOOT && SHARED_REG_RAM && PACK_BOOT_ROM;
    // On the next clock io_strobe stalls a competing instruction fetch.
    wire [7:0] rom_index = io_accept ? p_addr[9:2] : c_i_addr[9:2];
    generate if (STOCK_BOOT) begin : stock
        if (PACKED_ROM) begin : packed_boot
            assign rom_word = storage_word;
        end else if (BOOT_ROM_LOGIC) begin : logic_boot
            (* ramstyle = "logic", romstyle = "logic" *) reg [31:0] boot_rom [0:255];
            reg [31:0] rom_q;
            initial $readmemh("build/primer-stock/boot.hex", boot_rom);
            always @(posedge clk)
                rom_q <= boot_rom[rom_index];
            assign rom_word = rom_q;
        end else begin : separate_boot
            (* ram_style = "block" *) reg [31:0] boot_rom [0:255];
            reg [31:0] rom_q;
            initial $readmemh("build/primer-stock/boot.hex", boot_rom);
            always @(posedge clk)
                rom_q <= boot_rom[rom_index];
            assign rom_word = rom_q;
        end
        wikireader_boot_io #(.RAM_BITS(RAM_BITS), .RUNTIME_IO(RUNTIME_IO), .SD_DMA(SD_DMA), .SD_LINK(SD_LINK), .FAST_SCK(FAST_SCK),
                             .CLOCK_HZ(CLOCK_HZ), .TIMER_HZ(TIMER_HZ),
                             .SHARED_STORAGE(SHARED_REG_RAM), .TIMER_CHANNELS(TIMER_CHANNELS),
                             .BOARD_STRAPS(BOARD_STRAPS), .PS2_PORT(PS2_PORT),
                             .ETHERNET(ETHERNET)) boot_io (
            .clk(clk), .reset(reset), .access(io_strobe && io_addr[31:16] == 16'h0030),
            .write(io_write), .addr(io_addr[15:0]), .size(io_size), .wdata(io_wdata),
            .rdata(boot_io_data), .storage_lanes(boot_storage_lanes),
            .storage_wdata(boot_storage_wdata), .storage_word(storage_word),
            .buttons(buttons), .sd_miso(sd_miso), .console_rx(uart_rx),
            .touch_rx(touch_rx), .ps2_valid(ps2_valid), .ps2_byte(ps2_byte),
            .early_addr(p_addr[15:0]),
            .eth_clk(eth_clk), .eth_crs_dv(eth_crs_dv), .eth_rx_er(eth_rx_er),
            .eth_mdio_in(eth_mdio_in), .eth_rxd(eth_rxd), .eth_tx_en(eth_tx_en),
            .eth_mdc(eth_mdc), .eth_mdio_out(eth_mdio_out),
            .eth_mdio_drive(eth_mdio_drive), .eth_txd(eth_txd),
            .sd_clk(sd_clk), .sd_mosi(sd_mosi), .sd_cs_n(sd_cs_n), .console_tx(uart_tx),
            .sdram_command(sdram_command), .irq_valid(irq_valid), .wake(wake),
            .irq_vector(irq_vector), .irq_level(irq_level), .slp_auto_wake(slp_auto_wake),
            .power_off(power_off),
            .dma_valid(dma_valid), .dma_write(dma_write), .dma_addr(dma_addr),
            .dma_size(dma_size), .dma_wdata(dma_wdata),
            .dma_ready(dma_ready), .dma_rdata(d_rdata),
            .sd_link_strobe(sd_link_strobe), .sd_link_tx(sd_link_tx),
            .sd_link_ready(sd_link_ready), .sd_link_rx(sd_link_rx)
        );
    end else begin : display
        assign sd_link_strobe = 0;
        assign sd_link_tx = 0;
        assign rom_word = 0;
        assign boot_io_data = 0;
        assign eth_tx_en = 0;
        assign eth_txd = 0;
        assign eth_mdc = 0;
        assign eth_mdio_out = 0;
        assign eth_mdio_drive = 0;
        assign boot_storage_lanes = 0;
        assign boot_storage_wdata = 0;
        assign sd_clk = 0;
        assign sd_mosi = 1;
        assign sd_cs_n = 1;
        assign uart_tx = 1;
        assign sdram_command = 0;
        assign irq_valid = 0;
        assign wake = 0;
        assign irq_vector = 0;
        assign irq_level = 0;
        assign slp_auto_wake = 0;
        assign power_off = 0;
        assign dma_valid = 0;
        assign dma_write = 0;
        assign dma_addr = 0;
        assign dma_size = 0;
        assign dma_wdata = 0;
    end endgenerate

    // The shared register RAM. The read address is registered from the
    // request as it is accepted, so the accessed word is at the output while
    // the peripherals see the request, and a write merges its byte lanes
    // into that word. While reset is asserted the words are rewritten with
    // their reset values, one a clock.
    function automatic [6:0] storage_index(input [31:0] address);
        if (address[31:8] == 24'h00301a)
            storage_index = {1'b0, address[7:2]};
        else if (address[15:8] == 8'h03)
            storage_index = {2'b10, address[6:2]};
        else if (address[15:8] == 8'h02)
            storage_index = {3'b110, !address[5], address[4:2]};
        else
            storage_index = {3'b111, address[15:8] == 8'h16, address[4:2]};
    endfunction
    // Words 0-63 are the LCD registers, 64-95 the GPIO, 96-111 the
    // interrupt registers, 112-119 the clock registers and 120-127 the
    // SDRAM registers. The reset values are those of the blocks' own
    // register RAMs.
    function automatic [31:0] storage_reset(input [6:0] index);
        case (index)
            7'd66: storage_reset = 32'h0005_0000;
            7'd67: storage_reset = 32'h0000_0038;
            7'd74: storage_reset = 32'h0080_0000;
            7'd80, 7'd81: storage_reset = 32'hffff_0000;
            7'd111: storage_reset = 32'h0100_0000;
            7'd112: storage_reset = 32'h0000_0008;
            7'd113: storage_reset = 32'h3f0f_ffff;
            7'd114: storage_reset = 32'h0077_0003;
            7'd115: storage_reset = 32'h0010_1804;
            7'd116: storage_reset = 32'h0000_f000;
            default: storage_reset = 32'h0;
        endcase
    endfunction
    generate if (SHARED_REG_RAM) begin : shared_reg_ram
        localparam ADDR_BITS = PACKED_ROM ? 9 : 7;
        reg [31:0] storage [0:(1 << ADDR_BITS)-1];
        reg [31:0] storage_q;
        wire [ADDR_BITS-1:0] read_index;
        if (PACKED_ROM) begin : with_boot
            // Register writes and reset only address words 0..127. The
            // upper half is read-only and uses the same synchronous port.
            // A data read of the ROM window at 0x300400 reads the upper half.
            initial $readmemh("build/primer-stock/boot.hex", storage, 256, 511);
            wire read_regs = io_accept && p_addr[31:16] == 16'h0030 && p_addr[15:10] != 6'b000001;
            assign read_index = read_regs ? {2'b00, storage_index(p_addr)} : {1'b1, rom_index};
        end else begin : regs_only
            assign read_index = storage_index(p_addr);
        end
        reg [6:0] sweep = 0;
        wire [3:0] lanes = lcd_storage_lanes | boot_storage_lanes;
        wire [31:0] mask = {{8{lanes[3]}}, {8{lanes[2]}}, {8{lanes[1]}}, {8{lanes[0]}}};
        wire [31:0] data = lcd_storage_lanes != 0 ? lcd_storage_wdata : boot_storage_wdata;
        always @(posedge clk) begin
            sweep <= reset ? sweep + 7'd1 : 7'd0;
            if (reset)
                storage[ADDR_BITS'(sweep)] <= storage_reset(sweep);
            else if (lanes != 0)
                storage[ADDR_BITS'(storage_index(io_addr))] <= (storage_q & ~mask) | (data & mask);
            storage_q <= storage[read_index];
        end
        assign storage_word = storage_q;
    end else begin : local_reg_rams
        assign storage_word = 0;
    end endgenerate

    always @(posedge clk) begin
        if (io_strobe) begin
            if (extension)
                io_data <= {16'h5752, 16'(NATIVE_WIDTH)};
            else if (features)
                io_data <= 32'h57460001;
            else if (io_addr[31:8] == 24'h00301a)
                io_data <= lcd_read;
            else if (io_addr == 32'h00c00000)
                io_data <= reset_entry;
            else if (STOCK_BOOT && io_addr[31:10] == 22'h003001)
                io_data <= rom_word >> io_shift;
            else if (STOCK_BOOT && io_addr[31:2] == 30'h00008000)
                io_data <= 32'h21070e06 >> io_shift;
            else if (io_addr[31:16] == 16'h0030)
                io_data <= boot_io_data;
            else
                io_data <= 0;
        end
    end
endmodule
