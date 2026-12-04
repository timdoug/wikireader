// Tang Primer 20K Dock and the shared fabric behind its pins.
module wikireader_primer20k_soc #(
    parameter STOCK_BOOT = 0,
    parameter RUNTIME_IO = 1,
    parameter GOWIN_RAM = 0,
    parameter PIPELINED = 0,
    parameter DECODE_AFTER_FETCH = 0,
    parameter SD_DMA = 0,
    parameter EARLY_RAM = 0
) (
    input  wire       clk,
    input  wire       reset_n,
    output wire [1:0] led_n,
    output wire       lcd_dclk,
    output wire       lcd_de,
    output wire       lcd_hs,
    output wire       lcd_vs,
    output wire       lcd_bl,
    output wire [4:0] lcd_r,
    output wire [5:0] lcd_g,
    output wire [4:0] lcd_b,
    input  wire [2:0] buttons,
    input  wire       uart_rx, touch_rx, sd_miso,
    output wire       uart_tx, sd_clk, sd_mosi, sd_cs_n,

    output wire        ext_valid, ext_fetch, ext_peek, ext_write,
    output wire [24:0] ext_addr, ext_peek_addr,
    output wire [1:0]  ext_size,
    output wire [31:0] ext_wdata,
    input  wire        ext_ready, ext_peek_ready,
    input  wire [31:0] ext_rdata,
    input  wire [15:0] ext_peek_data,
    output wire retire_valid,
    output wire [31:0] retire_pc
);
    reg [2:0] reset_sync = 3'b111;
    always @(posedge clk)
        reset_sync <= {reset_sync[1:0], !reset_n};
    wire reset = reset_sync[2];
    wire sleeping, fault;

    wire mem_valid, mem_fetch, mem_data_access, mem_peek, mem_peek_advance, mem_write;
    wire [31:0] mem_addr, mem_wdata, mem_rdata;
    wire [31:0] mem_peek_addr;
    wire [15:0] mem_peek_data;
    wire [1:0] mem_size;
    wire cpu_mem_valid, cpu_mem_fetch, cpu_mem_data_access, cpu_mem_write;
    wire [31:0] cpu_mem_addr, cpu_mem_wdata;
    wire [1:0] cpu_mem_size;
    wire early_valid, early_write;
    wire [31:0] early_addr, early_wdata;
    wire [1:0] early_size;
    wire early_ram;
    wire dma_grant, dma_valid, dma_write;
    wire [31:0] dma_addr, dma_wdata;
    wire [1:0] dma_size;
    reg ready;
    wire sdram_command;
    wire irq_valid, wake, slp_auto_wake;
    wire [7:0] irq_vector;
    wire [3:0] irq_level;
    wire [15:0] retire_insn;
    // The board clock keeps running during guest clock changes. A completed
    // SLP in the E07's automatic wake mode resumes on the following edge.
    wire core_wake = wake || (retire_valid && retire_insn == 16'h0040 && slp_auto_wake);
    wire external_selected = STOCK_BOOT && mem_addr[31:25] == 7'h08 && !sdram_command;
    wire peek_external = STOCK_BOOT && mem_peek_addr[31:25] == 7'h08 && !sdram_command;
    wire local_peek = mem_peek && !peek_external && !early_ram &&
                      (!mem_data_access || external_selected || (EARLY_RAM && ready));
    wire ram_fetch_hit;
    wire demand_hit = mem_fetch && ram_fetch_hit;
    wire access_start = mem_valid && !external_selected && !ready && !demand_hit;
    wire bus_ready = external_selected ? ext_ready : ready || demand_hit;
    wire cpu_mem_ready = !dma_grant && bus_ready;

    generate if (STOCK_BOOT && SD_DMA) begin : bus_arbiter
        // Hold ownership through the response so neither master can consume
        // the other's acknowledgement. Alternate when both have work.
        reg owner_dma;
        always @(posedge clk) begin
            if (reset)
                owner_dma <= 0;
            else if (!mem_valid || bus_ready)
                owner_dma <= dma_valid && (!owner_dma || !cpu_mem_valid);
        end
        assign dma_grant = owner_dma;
    end else begin : cpu_only_bus
        assign dma_grant = 0;
    end endgenerate

    assign mem_valid = dma_grant ? dma_valid : cpu_mem_valid;
    assign mem_fetch = !dma_grant && cpu_mem_fetch;
    assign mem_data_access = dma_grant ? dma_valid : cpu_mem_data_access;
    assign mem_write = dma_grant ? dma_write : cpu_mem_write;
    assign mem_addr = dma_grant ? dma_addr : cpu_mem_addr;
    assign mem_size = dma_grant ? dma_size : cpu_mem_size;
    assign mem_wdata = dma_grant ? dma_wdata : cpu_mem_wdata;
    assign ext_valid = mem_valid && external_selected;
    assign ext_fetch = mem_fetch;
    assign ext_peek = mem_peek && peek_external;
    assign ext_addr = mem_addr[24:0];
    assign ext_peek_addr = mem_peek_addr[24:0];
    assign ext_write = mem_write;
    assign ext_size = mem_size;
    assign ext_wdata = mem_wdata;

    c33_core #(.PIPELINED(PIPELINED), .DECODE_AFTER_FETCH(DECODE_AFTER_FETCH)) core (
        .clk(clk), .reset(reset), .mem_valid(cpu_mem_valid), .mem_ready(cpu_mem_ready),
        .mem_fetch(cpu_mem_fetch), .mem_data_access(cpu_mem_data_access),
        .mem_write(cpu_mem_write), .mem_addr(cpu_mem_addr), .mem_size(cpu_mem_size),
        .mem_wdata(cpu_mem_wdata), .mem_rdata(mem_rdata),
        .mem_early_valid(early_valid), .mem_early_addr(early_addr), .mem_early_write(early_write),
        .mem_early_size(early_size), .mem_early_wdata(early_wdata),
        .mem_peek(mem_peek), .mem_peek_addr(mem_peek_addr), .mem_peek_data(mem_peek_data),
        .mem_peek_advance(mem_peek_advance),
        .mem_peek_ready(peek_external ? ext_peek_ready : local_peek && ram_fetch_hit),
        .irq_valid(irq_valid), .irq_vector(irq_vector), .irq_level(irq_level), .irq_ack(),
        .nmi(1'b0), .wake(core_wake), .sleeping(sleeping), .fault(fault),
        .retire_valid(retire_valid), .retire_pc(retire_pc), .retire_insn(retire_insn)
    );
    assign led_n = {~fault, ~sleeping};

    wire [31:0] lcd_read;
    wire [31:0] pixel_address;
    wire [2:0] pixel_bit;
    wire [7:0] x, y;
    wire pixel_valid, ivram_area0;
    wire lcd_selected = mem_addr[31:8] == 24'h00301a;

    wikireader_lcdc lcd (
        .clk(clk), .reset(reset), .write(access_start && mem_write && lcd_selected),
        .size(mem_size), .offset(mem_addr[7:0]), .wdata(mem_wdata), .rdata(lcd_read),
        .x(x), .y(y), .pixel_valid(pixel_valid), .pixel_address(pixel_address),
        .pixel_bit(pixel_bit), .ivram_area0(ivram_area0)
    );

    // The three internal RAM windows share a single dual-port memory.
    // Word offsets 0, 2048 and 5120 back A0RAM, IVRAM and DSTRAM respectively.
    localparam [12:0] UNMAPPED = 13'h1fff;
    function automatic [12:0] ram_word(input [31:0] address, input area0);
        if (address < 32'h2000)
            ram_word = {2'b0, address[12:2]};
        else if (area0 && address < 32'h5000)
            ram_word = address[14:2];
        else if (!area0 && address >= 32'h80000 && address < 32'h83000)
            ram_word = 13'd2048 + {1'b0, address[13:2]};
        else if (address >= 32'h84000 && address < 32'h84800)
            ram_word = 13'd5120 + {4'b0, address[10:2]};
        else
            ram_word = UNMAPPED;
    endfunction

    wire [31:0] boot_io_data;
    wire [31:0] boot_rom_data;
    wire [31:0] reset_entry = STOCK_BOOT ? 32'h00c00400 : 32'h00000400;
    generate if (STOCK_BOOT) begin : stock
        reg [31:0] boot_rom [0:255];
        initial $readmemh("build/primer-stock/boot.hex", boot_rom);
        assign boot_rom_data = boot_rom[mem_addr[9:2]];
        wikireader_boot_io #(.RUNTIME_IO(RUNTIME_IO), .SD_DMA(SD_DMA)) boot_io (
            .clk(clk), .reset(reset), .access(access_start && mem_addr[31:16] == 16'h0030),
            .write(mem_write), .addr(mem_addr[15:0]), .size(mem_size), .wdata(mem_wdata),
            .rdata(boot_io_data), .buttons(buttons), .sd_miso(sd_miso), .console_rx(uart_rx),
            .touch_rx(touch_rx),
            .sd_clk(sd_clk), .sd_mosi(sd_mosi), .sd_cs_n(sd_cs_n), .console_tx(uart_tx),
            .sdram_command(sdram_command), .irq_valid(irq_valid), .wake(wake),
            .irq_vector(irq_vector), .irq_level(irq_level), .slp_auto_wake(slp_auto_wake),
            .dma_valid(dma_valid), .dma_write(dma_write), .dma_addr(dma_addr),
            .dma_size(dma_size), .dma_wdata(dma_wdata),
            .dma_ready(dma_grant && bus_ready), .dma_rdata(mem_rdata)
        );
    end else begin : display
        assign boot_rom_data = 0;
        assign boot_io_data = 0;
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
        assign dma_valid = 0;
        assign dma_write = 0;
        assign dma_addr = 0;
        assign dma_size = 0;
        assign dma_wdata = 0;
    end endgenerate
    wire [12:0] early_word = ram_word(early_addr, ivram_area0);
    // Pre-issue only to internal RAM, while the CPU owns an idle bus.
    // A waiting DMA request would take ownership before the response.
    assign early_ram = EARLY_RAM && early_valid && !dma_grant && !dma_valid &&
                       !mem_valid && !ready && early_word != UNMAPPED;
    wire [12:0] cpu_word = early_ram ? early_word :
                           ram_word(local_peek ? mem_peek_addr : mem_addr, ivram_area0);
    wire [12:0] video_word = ram_word(pixel_address, ivram_area0);
    wire cpu_ram = cpu_word != UNMAPPED;
    wire video_ram = video_word != UNMAPPED;
    wire [4:0] cpu_shift = {mem_addr[1:0], 3'b0};
    wire [1:0] ram_byte = early_ram ? early_addr[1:0] : mem_addr[1:0];
    wire [1:0] ram_size = early_ram ? early_size : mem_size;
    wire [31:0] ram_wdata = early_ram ? early_wdata : mem_wdata;
    wire [31:0] store_data = ram_wdata << {ram_byte, 3'b0};
    wire [3:0] store_lanes = (ram_size == 0 ? 4'b0001 : ram_size == 1 ? 4'b0011 : 4'b1111)
                             << ram_byte;

    wire [31:0] cpu_data, video_data;
    reg [31:0] io_data;
    reg [4:0] response_shift;
    reg response_ram, video_valid;
    reg [4:0] video_bit;
    assign mem_rdata = external_selected ? ext_rdata :
                       demand_hit ? cpu_data >> cpu_shift :
                       response_ram ? cpu_data >> response_shift : io_data;
    assign mem_peek_data = peek_external ? ext_peek_data :
                           mem_peek_addr[1] ? cpu_data[31:16] : cpu_data[15:0];

    // The CPU port can look ahead while external memory handles a data access.
    wire ram_instruction = cpu_ram && (local_peek || (mem_fetch && !external_selected));
    wire ram_advance;
    wire [12:0] ram_port_word;
    wire lookahead = local_peek && mem_peek_addr[1] && mem_peek_advance;
    wire cpu_access = early_ram || (access_start && cpu_ram) ||
                      (local_peek && cpu_ram && !ram_fetch_hit) || ram_advance;
    wire cpu_ram_write = early_ram ? early_write : access_start && mem_write;
    primer_ram_fetch ram_fetch (
        .clk(clk), .reset(reset), .access(cpu_access), .instruction(ram_instruction),
        .word_address(cpu_word), .hit(ram_fetch_hit), .lookahead(lookahead),
        .advance(ram_advance), .read_address(ram_port_word)
    );
    genvar i;
    generate if (GOWIN_RAM) begin : vendor_ram
        primer_gowin_internal_ram ram (
            .clk(clk), .cpu_en(cpu_access), .cpu_write(cpu_ram_write),
            .lanes(store_lanes), .cpu_word(ram_port_word), .wdata(store_data), .rdata(cpu_data),
            .video_en(video_ram), .video_word(video_word), .video_data(video_data)
        );
    end else begin : inferred_ram
        reg [31:0] ram [0:5631];
        reg [31:0] cpu_q, video_q;
        if (STOCK_BOOT) begin : stock_init
            initial $readmemh("build/primer-stock/ram.hex", ram);
        end else begin : display_init
            initial $readmemh("build/primer-display.hex", ram);
        end
        for (i = 0; i < 4; i = i + 1) begin : write_lane
            always @(posedge clk)
                if (cpu_access && cpu_ram_write && store_lanes[i])
                    ram[ram_port_word][i*8 +: 8] <= store_data[i*8 +: 8];
        end
        always @(posedge clk) begin
            if (cpu_access && !cpu_ram_write)
                cpu_q <= ram[ram_port_word];
            if (video_ram)
                video_q <= ram[video_word];
        end
        assign cpu_data = cpu_q;
        assign video_data = video_q;
    end endgenerate

    always @(posedge clk) begin
        if (reset) begin
            ready <= 1'b0;
        end else begin
            ready <= access_start || early_ram;
            if (early_ram) begin
                response_ram <= 1'b1;
                response_shift <= {ram_byte, 3'b0};
            end
            if (access_start) begin
                response_ram <= cpu_ram;
                response_shift <= cpu_shift;
                if (lcd_selected)
                    io_data <= lcd_read;
                else if (mem_addr == 32'h00c00000)
                    io_data <= reset_entry;
                else if (STOCK_BOOT && mem_addr[31:10] == 22'h003001)
                    io_data <= boot_rom_data >> cpu_shift;
                else if (STOCK_BOOT && mem_addr[31:2] == 30'h00008000)
                    io_data <= 32'h21070e06 >> cpu_shift;
                else if (mem_addr[31:16] == 16'h0030)
                    io_data <= boot_io_data;
                else
                    io_data <= 0;
            end
        end
        video_valid <= pixel_valid && video_ram;
        video_bit <= {pixel_address[1:0], pixel_bit};
    end

    wire white;
    panel_480x272 video (
        .clk(clk), .reset(reset), .dclk(lcd_dclk), .de(lcd_de), .hs(lcd_hs), .vs(lcd_vs),
        .white(white), .guest_x(x), .guest_y(y), .guest_black(video_valid && video_data[video_bit])
    );
    assign lcd_bl = !reset;
    assign {lcd_r, lcd_g, lcd_b} = {16{white}};
endmodule

// Reuse the held word and start the next RAM read as its upper halfword is
// consumed. Keep the increment local to a 64-byte region so it cannot
// cross between RAM windows.
module primer_ram_fetch (
    input wire clk, reset, access, instruction, lookahead,
    input wire [12:0] word_address,
    output wire hit, advance,
    output wire [12:0] read_address
);
    reg valid;
    reg [12:0] address;
    assign hit = instruction && valid && address == word_address;
    assign advance = lookahead && hit && !(&word_address[3:0]);
    assign read_address = {word_address[12:4], word_address[3:0] + {3'b0, advance}};
    always @(posedge clk) begin
        if (reset) begin
            valid <= 0;
        end else if (access) begin
            valid <= instruction;
            address <= read_address;
        end
    end
endmodule

// The vendor flow needs an explicit hold-on-write mode for GW2A block RAM.
// Each of three banks contains 2048 words with four independent byte lanes.
// The DPBs initialize to zero, matching the stock boot's empty internal RAM.
module primer_gowin_internal_ram (
    input wire clk, cpu_en, cpu_write, video_en,
    input wire [3:0] lanes,
    input wire [12:0] cpu_word, video_word,
    input wire [31:0] wdata,
    output wire [31:0] rdata, video_data
);
    reg [1:0] cpu_bank, video_bank;
    wire [31:0] cpu_q [0:2], video_q [0:2];
    always @(posedge clk) begin
        if (cpu_en && !cpu_write)
            cpu_bank <= cpu_word[12:11];
        if (video_en)
            video_bank <= video_word[12:11];
    end
    assign rdata = cpu_q[cpu_bank];
    assign video_data = video_q[video_bank];

    genvar bank, lane;
    generate for (bank = 0; bank < 3; bank = bank + 1) begin : bank_ram
        wire cpu_select = cpu_en && cpu_word[12:11] == bank[1:0];
        wire video_select = video_en && video_word[12:11] == bank[1:0];
        for (lane = 0; lane < 4; lane = lane + 1) begin : lane_ram
            wire [15:0] a, b;
            DPB #(.BIT_WIDTH_0(8), .BIT_WIDTH_1(8),
                  .WRITE_MODE0(2'b00), .WRITE_MODE1(2'b00)) block_ram (
                .CLKA(clk), .CEA(cpu_select && (!cpu_write || lanes[lane])),
                .OCEA(1'b1), .RESETA(1'b0), .WREA(cpu_write), .BLKSELA(3'b0),
                .ADA({cpu_word[10:0], 3'b0}), .DIA({8'b0, wdata[8*lane +: 8]}), .DOA(a),
                .CLKB(clk), .CEB(video_select),
                .OCEB(1'b1), .RESETB(1'b0), .WREB(1'b0), .BLKSELB(3'b0),
                .ADB({video_word[10:0], 3'b0}), .DIB(16'b0), .DOB(b)
            );
            assign cpu_q[bank][8*lane +: 8] = a[7:0];
            assign video_q[bank][8*lane +: 8] = b[7:0];
        end
    end endgenerate
endmodule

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
    wire ext_valid;
    assign led_n = {core_led_n[1] && !ext_valid, core_led_n[0]};
    // The splash build stops at the first external RAM access. The DDR3
    // top includes the runtime I/O that runs after the loader.
    wikireader_primer20k_soc #(.STOCK_BOOT(STOCK_BOOT), .RUNTIME_IO(0)) soc (
        .clk(clk), .reset_n(reset_n), .led_n(core_led_n),
        .lcd_dclk(lcd_dclk), .lcd_de(lcd_de), .lcd_hs(lcd_hs), .lcd_vs(lcd_vs),
        .lcd_bl(lcd_bl), .lcd_r(lcd_r), .lcd_g(lcd_g), .lcd_b(lcd_b),
        .buttons(~button_n), .uart_rx(uart_rx), .touch_rx(1'b1), .uart_tx(uart_tx),
        .sd_miso(sd_miso), .sd_clk(sd_clk), .sd_mosi(sd_mosi), .sd_cs_n(sd_cs_n),
        .ext_valid(ext_valid), .ext_addr(), .ext_size(), .ext_fetch(), .ext_peek(), .ext_peek_addr(),
        .ext_write(), .ext_wdata(), .ext_ready(1'b0), .ext_peek_ready(1'b0), .ext_peek_data(16'b0),
        .ext_rdata(32'b0), .retire_valid(), .retire_pc()
    );
endmodule
