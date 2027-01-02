// External memory for the OneChipBook-12 and MiSTer systems: 32 MB of 16-bit
// SDR SDRAM on the CPU clock, behind the fabric's fetch, data and display ports.
//
// The SDRAM runs CAS latency 2 with sequential bursts of eight reads and
// single-location writes. Each of the four banks keeps its last row open.
// Byte address bits 9:1 select the column, 11:10 the bank and 24:12 the
// row, so neighbouring kilobytes sit in different banks.
//
// Fetch: a direct-mapped cache of 16 or 32 16-byte lines, its words in one
// block RAM and its tags in the second port of the data cache's tag RAM. A
// request registered on one edge is answered in the following cycle. A miss
// reads the line starting at the missed halfword, from the clock of the miss
// when no other access waits. Each halfword answers a request for it from
// the clock it arrives, and the following line is then read. A line is
// marked stale when its fill starts and when a store lands on it, and a
// complete fill that no store to its line overlapped clears the mark.
//
// Data: a write-through cache of 32 16-byte lines, direct mapped, in two block
// RAMs. An access looks up its line in the clock after it is accepted. A
// read hit's word goes out with d_early in that clock, and the hit is
// answered in the clock after. A read miss reads the line as a burst of
// eight, its own halfwords first, is answered once they arrive and keeps the
// port busy until the line is in. A store updates a line it hits, is
// answered in the clock after it is accepted and waits in a buffer for
// its WRITE. Reads that hit go ahead and return the value right-justified.
// d_store_busy holds back a store while the buffer is full.
//
// By default two stores can wait. An open row gets its command in the
// selection clock and a second store can follow the first immediately.
// COMPACT buffers one store and checks the selected row one clock later.
// Both modes wait out write recovery only before a PRECHARGE.
//
// Display: v_req reads lines v_line and v_line + 1 into a block RAM whose
// read port is clocked on the falling edge, so v_word follows v_index within
// the cycle.
module wikireader_sdram #(
    // Clocks from a READ command leaving its register to its first beat in
    // the input register. CAS latency 2 puts the beat on the third edge
    // after the command is driven.
    parameter integer READ_LATENCY = 3,
    parameter integer INIT_CLOCKS = 10000,
    parameter integer REFRESH_CLOCKS = 320,
    // 1: the SDRAM clock runs at twice clk. Commands keep one SDRAM clock
    // in each clk cycle, the first (the board gates sd_cs_n to it), and a
    // burst's beats arrive two a cycle: the earlier one taken on clk's
    // falling edge, the later one on the rising edge after it. Bursts start
    // at a word, so each pair of beats is one word. READ_LATENCY then
    // counts clocks to the pair.
    parameter DOUBLE_RATE = 0,
    // Select a request before testing for an open row. This shares a
    // single row comparator across ports and buffers just one store.
    parameter COMPACT = 0,
    // The fetch cache holds 2**FETCH_LINE_BITS lines of 16 bytes (4 or 5).
    parameter integer FETCH_LINE_BITS = 5,
    parameter FETCH_BOOT_ROM = 0,
    // The cache RAMs' altsyncram family and block type (EP1C12: M4K).
    parameter DEVICE_FAMILY = "Cyclone",
    parameter RAM_BLOCK_TYPE = "M4K"
) (
    input  wire        clk, reset,

    input  wire [5:0]  fetch_index,
    output wire [31:0] boot_word,
    input  wire        i_req,
    input  wire [24:0] i_addr,
    output wire        i_ready,
    output wire [15:0] i_rdata,

    input  wire        d_valid, d_write,
    input  wire [24:0] d_addr,
    input  wire [1:0]  d_size,
    input  wire [31:0] d_wdata,
    output wire        d_busy, d_store_busy,
    output reg         d_ready,
    output wire        d_early,
    output wire [31:0] d_rdata,

    input  wire        v_req,
    input  wire [20:0] v_line,
    output reg  [20:0] v_base,
    output reg  [1:0]  v_valid,
    input  wire [2:0]  v_index,
    output wire [31:0] v_word,

    output reg         sd_cke = 0, sd_cs_n = 1, sd_ras_n = 1, sd_cas_n = 1, sd_we_n = 1,
    output reg  [1:0]  sd_ba,
    output reg  [12:0] sd_a,
    output reg  [1:0]  sd_dqm,
    output reg  [15:0] sd_dq_out,
    output reg         sd_dq_oe,
    input  wire [15:0] sd_dq_in
);
    localparam [3:0] CMD_NOP = 4'b0111, CMD_ACT = 4'b0011, CMD_READ = 4'b0101,
                     CMD_WRITE = 4'b0100, CMD_BST = 4'b0110, CMD_PRE = 4'b0010,
                     CMD_REF = 4'b0001, CMD_MRS = 4'b0000;
    // Single-location writes, CAS latency 2, sequential bursts of eight.
    localparam [12:0] MODE = 13'h0223;
    // Clocks from a command to the next one that depends on it.
    localparam [15:0] T_RP = DOUBLE_RATE ? 1 : 2, T_RCD = DOUBLE_RATE ? 1 : 2, T_RFC = 3,
                      T_WR = DOUBLE_RATE ? 1 : 2;
    // The beat index of a burst's last clock.
    localparam [3:0] LAST_BEAT = DOUBLE_RATE ? 4'd3 : 4'd7;

    // State of the command sequencer and the access in progress. op_stale marks
    // a fill whose line was stored to after its read began.
    localparam [3:0] S_INIT = 0, S_INIT_PRE = 1, S_INIT_MRS = 2, S_IDLE = 3, S_WAIT = 4,
                     S_ACT = 5, S_ISSUE = 6, S_DATA = 7, S_REFRESH = 8;
    localparam [1:0] OP_FETCH = 0, OP_VIDEO = 1, OP_READ = 2, OP_WRITE = 3;
    reg [3:0] state, after_wait;
    reg [1:0] op;
    reg [24:0] op_addr;
    reg op_stale;
    wire op_busy = state == S_ACT || state == S_ISSUE || state == S_DATA ||
                   (state == S_WAIT && after_wait != S_IDLE && after_wait != S_REFRESH);

    // Input registers for the data pins: dq on the rising edge, and with
    // DOUBLE_RATE dq_fall on the falling edge, held for the cycle in
    // dq_fall_q. in_pair holds the beats of this clock, the earlier one in
    // its low half; a single beat fills both halves.
    reg [15:0] dq, dq_fall, dq_fall_q;
    always @(posedge clk) begin
        dq <= sd_dq_in;
        dq_fall_q <= dq_fall;
    end
    always @(negedge clk)
        dq_fall <= sd_dq_in;
    wire [31:0] in_pair = DOUBLE_RATE ? {dq, dq_fall_q} : {dq, dq};
    // Each clock's beats a clock later, and those before them, for the
    // block RAM writes.
    reg [31:0] beat_data, beat_prev;
    always @(posedge clk) begin
        beat_data <= in_pair;
        beat_prev <= beat_data;
    end
    // Whether halfword address a falls in a clock's beats that carry line
    // halfword h of line l.
    function automatic beats_cover(input [23:0] a, input [20:0] l, input [2:0] h);
        beats_cover = DOUBLE_RATE ? a[23:1] == {l, h[2:1]} : a == {l, h};
    endfunction

    // ------------------------------------------------------------------
    // Fetch line buffers
    // ------------------------------------------------------------------
    // Each fill_ready bit tracks one RAM write, a word at double rate
    // and a halfword at single rate.
    localparam integer BEAT_LSB = DOUBLE_RATE ? 2 : 1;
    localparam integer FL = FETCH_LINE_BITS;
    reg [(1 << FL) - 1:0] stale;
    // A line's index, and its tag {address bits 24:4 + FETCH_LINE_BITS}.
    function automatic [4:0] fidx(input [24:0] a);
        fidx = 5'(a[FL + 3:4]);
    endfunction
    function automatic [16:0] ftag(input [24:0] a);
        ftag = 17'(a[24:FL + 4]);
    endfunction
    reg i_req_q;
    reg [24:0] i_addr_q;
    wire [20:0] i_line_q = i_addr_q[24:4];
    reg fill_we;
    reg [2:0] fill_waddr;
    reg [20:0] fill_line;
    reg [(16 >> BEAT_LSB)-1:0] fill_ready;
    wire [31:0] fetch_q;
    // A fill's writes take the line from op_addr, which holds until the
    // clock after the last beat.
    generate if (FETCH_BOOT_ROM) begin : shared_fetch
        // With full-word fills, a simple dual-port RAM suffices. Fills
        // write only the upper half and never disturb the boot program.
        reg [31:0] words [0:127];
        reg [31:0] q;
        wire [6:0] index = {i_req, fetch_index};
        initial $readmemh("build/primer-stock/boot-cache.hex", words);
        always @(posedge clk) begin
            if (fill_we)
                words[{1'b1, op_addr[7:4], fill_waddr[2:1]}] <= beat_data;
            q <= words[index];
        end
        assign fetch_q = q;
        assign boot_word = q;
    end else begin : separate_fetch
        assign boot_word = 0;
        wikireader_sdram_cache_ram #(.DEVICE_FAMILY(DEVICE_FAMILY), .RAM_BLOCK_TYPE(RAM_BLOCK_TYPE)) fetch_ram (
            .clk(clk), .we(fill_we), .waddr({fidx(op_addr), fill_waddr[2:1]}),
            .lanes(DOUBLE_RATE ? 4'b1111 : fill_waddr[0] ? 4'b1100 : 4'b0011), .wdata(beat_data),
            .raddr({fidx(i_addr), i_addr[3:2]}), .q(fetch_q)
        );
    end endgenerate
    // A fill writes its line's tag in the clock after its READ, and port B
    // returns no tag to the lookup in the clock after that.
    reg ftag_we, ftag_bad;
    wire [16:0] ftag_q;
    // A fill's beat also answers the request for its halfword in the clock
    // it arrives, unless a store to the line came first. A store in that
    // clock spoils the rest of the fill. The beat then counts as a halfword
    // already in the core's fetch queue, which stores leave alone.
    // The beats of the two clocks before also answer requests until a read
    // of the block RAM returns them, unless a store to the line came before.
    wire beat_hit;
    reg prev2_valid;
    reg [23:0] prev2_addr;
    wire prev1_hit = fill_we && !op_stale && beats_cover(i_addr_q[24:1], op_addr[24:4], fill_waddr);
    wire prev2_hit = prev2_valid && beats_cover(i_addr_q[24:1], prev2_addr[23:3], prev2_addr[2:0]);
    wire ram_hit = !stale[i_addr_q[FL + 3:4]] && !ftag_bad && ftag_q == ftag(i_addr_q);
    wire fill_hit = i_line_q == fill_line && fill_ready[i_addr_q[3:BEAT_LSB]];
    assign i_ready = i_req_q && (ram_hit || fill_hit || beat_hit || prev1_hit || prev2_hit);
    wire [31:0] hit_word = beat_hit ? in_pair : prev1_hit ? beat_data : prev2_hit ? beat_prev : fetch_q;
    assign i_rdata = i_addr_q[1] ? hit_word[31:16] : hit_word[15:0];

    // ------------------------------------------------------------------
    // Display line buffer
    // ------------------------------------------------------------------
    // A word is written once its upper halfword arrives, so the buffer is
    // one 32-bit block RAM. Quartus builds RAMs of eight words from logic,
    // so it is declared with sixteen.
    (* ramstyle = "M4K" *) reg [31:0] video_ram [0:15];
    reg video_we;
    reg [2:0] video_waddr;
    reg [31:0] video_q;
    always @(posedge clk)
        if (video_we)
            video_ram[{1'b0, video_waddr}] <= DOUBLE_RATE ? beat_data : {beat_data[15:0], beat_prev[15:0]};
    always @(negedge clk)
        video_q <= video_ram[{1'b0, v_index}];
    assign v_word = video_q;

    // ------------------------------------------------------------------
    // Requests
    // ------------------------------------------------------------------
    // An accepted access in its lookup clock, a read miss until its line is
    // in, and a store until its WRITE is issued.
    reg look_valid, look_write;
    reg [24:0] look_addr;
    reg [1:0] look_size;
    reg [31:0] look_wdata;
    // A read miss keeps look_addr and look_size: the port takes no access
    // until its line is in.
    reg r_pending;
    // Stores wait in two entries, w_* first and w2_* behind it.
    reg w_pending, w2_pending;
    reg [24:0] w_addr, w2_addr;
    reg [1:0] w_size, w2_size;
    reg [31:0] w_wdata, w2_wdata;
    // cache_we and tag_we cover a fill's last writes, which a lookup on the
    // same edge would miss.
    reg cache_we, tag_we;
    wire sweeping;
    assign d_busy = look_valid || r_pending || cache_we || tag_we || sweeping;
    assign d_store_busy = d_busy || (COMPACT ? w_pending : w2_pending);

    // Cache tags {valid, address bits 24:9} by address bits 8:4 in port A
    // of tag_ram, and data words by address bits 8:2. Reads are registered
    // from the request's address. After reset the tags are cleared, during
    // the SDRAM's start-up, and a fill's tag is written from op_addr in the
    // clock after its last beat; the port takes no access in those clocks.
    wire [16:0] tag_q;
    reg [5:0] tag_sweep;
    assign sweeping = !tag_sweep[5];
    wire tag_write = tag_we || sweeping;
    wikireader_sdram_tag_ram #(.DEVICE_FAMILY(DEVICE_FAMILY), .RAM_BLOCK_TYPE(RAM_BLOCK_TYPE)) tag_ram (
        .clk(clk),
        .we_a(tag_write), .addr_a(sweeping ? tag_sweep[4:0] : tag_we ? op_addr[8:4] : d_addr[8:4]),
        .wdata_a({!sweeping, op_addr[24:9]}), .q_a(tag_q),
        .we_b(ftag_we), .addr_b(fidx(ftag_we ? op_addr : i_addr)),
        .wdata_b(ftag(op_addr)), .q_b(ftag_q)
    );
    // A fill's beats are written from registers, and a store's update in
    // its lookup clock.
    reg [1:0] cache_waddr;
    reg [3:0] cache_lanes;
    wire [31:0] cache_q;
    wire look_hit = tag_q == {1'b1, look_addr[24:9]};
    wire store_update = look_valid && look_write && look_hit;
    wire [3:0] store_lanes = (look_size == 0 ? 4'b0001 : look_size == 1 ? 4'b0011 : 4'b1111)
                             << look_addr[1:0];
    wikireader_sdram_cache_ram #(.DEVICE_FAMILY(DEVICE_FAMILY), .RAM_BLOCK_TYPE(RAM_BLOCK_TYPE)) cache_ram (
        .clk(clk), .we(store_update || cache_we),
        .waddr(store_update ? look_addr[8:2] : {op_addr[8:4], cache_waddr}),
        .lanes(store_update ? store_lanes : cache_lanes),
        .wdata(store_update ? look_wdata : beat_data),
        .raddr(d_addr[8:2]), .q(cache_q)
    );
    // A miss blocks lookups. At double rate its first pair and a hit
    // can use the same byte selector and zero extension. A burst starts
    // at the containing word, with halfword selection on bit 1 alone.
    wire from_pair = DOUBLE_RATE && r_pending;
    wire [31:0] read_word = from_pair ? in_pair : cache_q;
    wire [1:0] read_lane = !from_pair || look_size == 0 ? look_addr[1:0] :
                           look_size == 1 ? {look_addr[1], 1'b0} : 2'b0;
    wire [31:0] look_word = read_word >> {read_lane, 3'b0};
    wire [31:0] read_data = look_size == 0 ? {24'b0, look_word[7:0]} :
                            look_size == 1 ? {16'b0, look_word[15:0]} : look_word;
    // A read hit's word goes out in its lookup clock with d_early, the
    // clock before d_ready.
    reg [31:0] d_rdata_q;
    assign d_early = look_valid && !look_write && look_hit;
    assign d_rdata = look_valid ? look_word : d_rdata_q;
`ifdef VERILATOR
    // Read lookups for the board model's profile: bit 1 a lookup, bit 0 a hit.
    wire [1:0] profile_lookup /* verilator public_flat_rd */ =
        {look_valid && !look_write, look_hit};
    wire [3:0] profile_sdram /* verilator public_flat_rd */ =
        {op_busy, state == S_ACT || state == S_WAIT, op_busy ? op : {1'b0, state == S_REFRESH}};
`endif

    // Fetch line to read: the missed line, then the following one.
    reg f_pending, f_prefetch;
    reg [20:0] f_line;
    reg [2:0] f_start;
    // Display lines wanted. A request that arrives during a display read
    // makes that read's data stale.
    reg [1:0] v_pending;
    reg v_stale;

    // ------------------------------------------------------------------
    // Command sequencer
    // ------------------------------------------------------------------
    reg [15:0] wait_count;
    reg [1:0] init_refreshes;
    reg [9:0] refresh_count;
    reg refresh_due;
    reg [3:0] open;
    reg [12:0] open_row [0:3];
    // Clocks until a WRITE's recovery time allows a PRECHARGE.
    reg [1:0] write_recovery;
    // Whether the row of each waiting access is open.
    wire [24:0] video_addr = {v_base + {20'b0, !v_pending[0]}, 4'b0};
    wire [24:0] fetch_addr = {f_line, f_start, 1'b0};
    wire video_open = open[video_addr[11:10]] && open_row[video_addr[11:10]] == video_addr[24:12];
    wire store_open = open[w_addr[11:10]] && open_row[w_addr[11:10]] == w_addr[24:12];
    wire [31:0] store_data = d_size == 0 ? {4{d_wdata[7:0]}} : d_size == 1 ? {2{d_wdata[15:0]}} : d_wdata;
    wire read_open = open[look_addr[11:10]] && open_row[look_addr[11:10]] == look_addr[24:12];
    wire fetch_open = open[fetch_addr[11:10]] && open_row[fetch_addr[11:10]] == fetch_addr[24:12];

    // The clock in which the first store issues its last WRITE.
    // A byte or halfword store to an open row is issued from S_IDLE.
    wire idle_store = !COMPACT && state == S_IDLE && !refresh_due && !(v_pending != 0 && !v_req) &&
                      w_pending && store_open && w_size != 2;
    reg op_second;
    reg [3:0] beat_index;
    reg [READ_LATENCY:0] read_pipe;

    wire [1:0] op_bank = op_addr[11:10];
    wire [12:0] op_row = op_addr[24:12];
    wire [8:0] op_column = op_addr[9:1];
    wire row_open = open[op_bank] && open_row[op_bank] == op_row;
    wire issuing = state == S_ISSUE || (COMPACT && state == S_ACT && row_open);
    wire w_done = (op == OP_WRITE && ((issuing && w_size != 2) || state == S_DATA)) || idle_store;
    wire beat_valid = read_pipe[READ_LATENCY] || beat_index != 0;
    // The halfword of the line that this beat of a burst carries.
    wire [2:0] fill_half = op_column[2:0] + (DOUBLE_RATE ? {beat_index[1:0], 1'b0} : beat_index[2:0]);

    // settle covers a filled line for the two clocks after its last beat,
    // until a read of the block RAM returns the beat. A fresh fill, one
    // that no store to its line overlapped, then clears the line index's
    // stale mark.
    reg [1:0] settle;
    reg [20:0] settle_line;
    reg settle_fresh;

    // A second store to an open row follows the first store's last WRITE
    // straight to its own, unless a refresh or a display read waits.
    wire chain_open = open[w2_addr[11:10]] && open_row[w2_addr[11:10]] == w2_addr[24:12];
    assign beat_hit = state == S_DATA && op == OP_FETCH && beat_valid && !op_stale &&
                      beats_cover(i_addr_q[24:1], op_addr[24:4], fill_half);
    // A fetch miss in this clock. S_IDLE starts its read at once when no
    // other access waits.
    wire fetch_miss = i_req_q && !i_ready && !ftag_bad && !(f_pending && f_line == i_line_q) &&
                      !(op_busy && op == OP_FETCH && op_addr[24:4] == i_line_q && !op_stale) &&
                      !(settle != 0 && settle_line == i_line_q);
    wire [24:0] miss_addr = DOUBLE_RATE ? {i_addr_q[24:2], 2'b0} : {i_addr_q[24:1], 1'b0};
    wire [24:0] read_addr = DOUBLE_RATE ? {look_addr[24:2], 2'b0} : look_addr;
    wire miss_open = open[miss_addr[11:10]] && open_row[miss_addr[11:10]] == miss_addr[24:12];
    task automatic chain_store;
        if (!COMPACT && w2_pending && chain_open && !refresh_due && v_pending == 0 && !v_req) begin
            op_addr <= w2_addr;
            state <= S_ISSUE;
        end
    endtask

    // The state that issues the next command, t clocks after this one's.
    task automatic wait_then(input [15:0] t, input [3:0] next);
        if (t <= 1) begin
            state <= next;
        end else begin
            wait_count <= t - 16'd2;
            after_wait <= next;
            state <= S_WAIT;
        end
    endtask

    task automatic command(input [3:0] c);
        {sd_cs_n, sd_ras_n, sd_cas_n, sd_we_n} <= c;
    endtask

    // The READ or WRITE of an access to an open row.
    task automatic issue(input [1:0] o, input [24:0] a);
        sd_ba <= a[11:10];
        sd_a <= {4'b0000, a[9:1]};
        beat_index <= 0;
        if (o == OP_WRITE) begin
            command(CMD_WRITE);
            sd_dq_oe <= 1;
            // A byte or halfword is replicated across the word.
            sd_dq_out <= w_wdata[15:0];
            sd_dqm <= w_size != 0 ? 2'b00 : a[0] ? 2'b01 : 2'b10;
            write_recovery <= 2'(T_WR - 1);
        end else begin
            command(CMD_READ);
            sd_dqm <= 2'b00;
            read_pipe[0] <= 1;
            // A fetch writes its line's tag, and the line is marked stale
            // in that clock.
            if (o == OP_FETCH) begin
                ftag_we <= 1;
                if (settle != 0 && fidx({settle_line, 4'b0}) == fidx(a))
                    settle_fresh <= 0;
            end
        end
        // A byte or halfword store is done with its command.
        if (o == OP_WRITE && w_size != 2) begin
            state <= S_IDLE;
            chain_store();
        end else begin
            state <= S_DATA;
        end
    endtask

    always @(posedge clk) begin
        command(CMD_NOP);
        sd_dq_oe <= 0;
        sd_dqm <= 2'b11;
        fill_we <= 0;
        ftag_we <= 0;
        ftag_bad <= ftag_we;
        video_we <= 0;
        tag_we <= 0;
        cache_we <= 0;
        look_valid <= 0;
        d_ready <= 0;
        read_pipe <= {read_pipe[READ_LATENCY-1:0], 1'b0};
        i_req_q <= i_req;
        i_addr_q <= i_addr;
        prev2_valid <= fill_we && !op_stale &&
                       !(d_valid && d_write && d_addr[24:4] == op_addr[24:4]);
        prev2_addr <= {op_addr[24:4], fill_waddr};
        settle <= {settle[0], 1'b0};
        if (settle[1] && settle_fresh)
            stale[settle_line[FL - 1:0]] <= 0;
        if (ftag_we)
            stale[op_addr[FL + 3:4]] <= 1;
        if (prev2_valid && prev2_addr[23:3] == fill_line)
            fill_ready[prev2_addr[2:BEAT_LSB-1]] <= 1;
        if (state == S_IDLE) begin
            op_stale <= 0;
            v_stale <= 0;
        end

        if (write_recovery != 0)
            write_recovery <= write_recovery - 1'b1;
        if (refresh_count != 0)
            refresh_count <= refresh_count - 1'b1;
        else
            refresh_due <= 1;

        // Accept a data access. A store is answered at once.
        if (d_valid) begin
            look_valid <= 1;
            look_write <= d_write;
            look_addr <= d_addr;
            look_size <= d_size;
            if (d_write)
                look_wdata <= store_data;
            d_ready <= d_write;
            if (d_write) begin
                // A store spoils a fill of its line in progress or
                // settling.
                if (settle != 0 && settle_line == d_addr[24:4])
                    settle_fresh <= 0;
                if (state == S_IDLE ? (f_pending && f_line == d_addr[24:4]) ||
                                      (fetch_miss && i_line_q == d_addr[24:4]) :
                    op == OP_FETCH && op_addr[24:4] == d_addr[24:4])
                    op_stale <= 1;
            end
        end

        // Lookup: a store updates the line it hits, a read hit is answered
        // and a read miss waits for its line. A store marks its fetch line
        // stale.
        if (look_valid && look_write) begin
            stale[look_addr[FL + 3:4]] <= 1;
            if (look_addr[24:4] == fill_line)
                fill_ready <= 0;
        end
        if (sweeping)
            tag_sweep <= tag_sweep + 1'b1;

        if (look_valid && !look_write) begin
            if (look_hit) begin
                d_ready <= 1;
                d_rdata_q <= read_data;
            end else begin
                r_pending <= 1;
            end
        end

        // A fetch miss asks for its line, replacing a queued request.
        if (fetch_miss) begin
            f_pending <= 1;
            f_prefetch <= 0;
            f_line <= i_line_q;
            f_start <= DOUBLE_RATE ? {i_addr_q[3:2], 1'b0} : i_addr_q[3:1];
        end

        if (v_req) begin
            v_pending <= 2'b11;
            v_base <= v_line;
            v_valid <= 0;
            if (op_busy && op == OP_VIDEO)
                v_stale <= 1;
        end

        case (state)
        S_INIT: begin
            sd_cke <= 1;
            if (wait_count == 0) begin
                command(CMD_PRE);
                sd_a[10] <= 1;
                wait_count <= T_RP;
                state <= S_INIT_PRE;
            end else begin
                wait_count <= wait_count - 1'b1;
            end
        end
        S_INIT_PRE: begin
            if (wait_count != 0) begin
                wait_count <= wait_count - 1'b1;
            end else if (init_refreshes != 2) begin
                command(CMD_REF);
                init_refreshes <= init_refreshes + 1'b1;
                wait_count <= T_RFC;
            end else begin
                command(CMD_MRS);
                sd_ba <= 0;
                sd_a <= MODE;
                wait_count <= 2;
                state <= S_INIT_MRS;
            end
        end
        S_INIT_MRS: begin
            if (wait_count != 0)
                wait_count <= wait_count - 1'b1;
            else
                state <= S_IDLE;
        end
        S_WAIT: begin
            if (wait_count != 0)
                wait_count <= wait_count - 1'b1;
            else
                state <= after_wait;
        end
        S_REFRESH: begin
            command(CMD_REF);
            refresh_due <= 0;
            refresh_count <= 10'(REFRESH_CLOCKS - 1);
            wait_then(T_RFC, S_IDLE);
        end
        S_IDLE: begin
            // COMPACT checks only the winner's row in S_ACT. Otherwise
            // check each port here so an open row can issue immediately.
            if (refresh_due) begin
                if (open != 0 && write_recovery == 0) begin
                    command(CMD_PRE);
                    sd_a[10] <= 1;
                    open <= 0;
                    wait_then(T_RP, S_REFRESH);
                end else if (open == 0) begin
                    state <= S_REFRESH;
                end
            end else if (v_pending != 0 && !v_req) begin
                op <= OP_VIDEO;
                op_second <= !v_pending[0];
                op_addr <= video_addr;
                if (!COMPACT && video_open)
                    issue(OP_VIDEO, video_addr);
                else
                    state <= S_ACT;
            end else if (w_pending) begin
                op <= OP_WRITE;
                op_addr <= w_addr;
                if (!COMPACT && store_open)
                    issue(OP_WRITE, w_addr);
                else
                    state <= S_ACT;
            end else if (r_pending) begin
                op <= OP_READ;
                op_addr <= read_addr;
                if (!COMPACT && read_open)
                    issue(OP_READ, read_addr);
                else
                    state <= S_ACT;
            end else if (fetch_miss) begin
                op <= OP_FETCH;
                op_addr <= miss_addr;
                if (!COMPACT && miss_open)
                    issue(OP_FETCH, miss_addr);
                else
                    state <= S_ACT;
            end else if (f_pending) begin
                op <= OP_FETCH;
                op_addr <= fetch_addr;
                if (!COMPACT && fetch_open)
                    issue(OP_FETCH, fetch_addr);
                else
                    state <= S_ACT;
            end
        end
        S_ACT: begin
            // Open the row, closing another row in the bank first.
            if (row_open) begin
                if (COMPACT)
                    issue(op, op_addr);
                else
                    state <= S_ISSUE;
            end else if (open[op_bank]) begin
                if (write_recovery == 0) begin
                    command(CMD_PRE);
                    sd_ba <= op_bank;
                    sd_a[10] <= 0;
                    open[op_bank] <= 0;
                    wait_then(T_RP, S_ACT);
                end
            end else begin
                command(CMD_ACT);
                sd_ba <= op_bank;
                sd_a <= op_row;
                open[op_bank] <= 1;
                open_row[op_bank] <= op_row;
                wait_then(T_RCD, S_ISSUE);
            end
        end
        S_ISSUE: issue(op, op_addr);
        S_DATA: begin
            if (op == OP_WRITE) begin
                // A word's upper half goes to the following column.
                command(CMD_WRITE);
                sd_ba <= op_bank;
                sd_a <= {4'b0000, op_column + 9'd1};
                sd_dq_oe <= 1;
                sd_dqm <= 2'b00;
                sd_dq_out <= w_wdata[31:16];
                write_recovery <= 2'(T_WR - 1);
                state <= S_IDLE;
                chain_store();
            end else begin
                sd_dqm <= 2'b00;
                if (beat_valid) begin
                    beat_index <= beat_index + 1'b1;
                    case (op)
                    OP_FETCH: begin
                        fill_we <= 1;
                        fill_waddr <= fill_half;
                        if (beat_index == 0) begin
                            fill_line <= op_addr[24:4];
                            fill_ready <= 0;
                        end
                    end
                    OP_VIDEO: begin
                        video_we <= DOUBLE_RATE || beat_index[0];
                        video_waddr <= {op_second, DOUBLE_RATE ? beat_index[1:0] : beat_index[2:1]};
                    end
                    default: begin
                        // The burst starts at the read's own halfword and
                        // wraps within the line.
                        cache_we <= 1;
                        cache_waddr <= fill_half[2:1];
                        cache_lanes <= DOUBLE_RATE ? 4'b1111 : fill_half[0] ? 4'b1100 : 4'b0011;
                        if (DOUBLE_RATE) begin
                            // The first pair is the read's word.
                            if (beat_index == 0) begin
                                d_rdata_q <= read_data;
                                d_ready <= 1;
                            end
                        end else begin
                            if (beat_index == 0)
                                d_rdata_q <= look_size == 0 ? {24'b0, op_addr[0] ? dq[15:8] : dq[7:0]} :
                                           {16'b0, dq};
                            else if (beat_index == 1)
                                d_rdata_q[31:16] <= dq;
                            if (beat_index == (look_size == 2 ? 4'd1 : 4'd0))
                                d_ready <= 1;
                        end
                    end
                    endcase
                    if (beat_index == LAST_BEAT) begin
                        state <= S_IDLE;
                        case (op)
                        OP_FETCH: begin
                            settle <= 2'b01;
                            settle_line <= op_addr[24:4];
                            settle_fresh <= !op_stale && !(d_valid && d_write &&
                                                           d_addr[24:4] == op_addr[24:4]);
                            // Read the following line ahead unless a miss
                            // replaced the request meanwhile.
                            if (f_pending && f_line == op_addr[24:4]) begin
                                f_line <= op_addr[24:4] + 1'b1;
                                f_start <= 0;
                                f_prefetch <= 1;
                                f_pending <= !f_prefetch;
                            end
                        end
                        OP_VIDEO: begin
                            if (!v_stale && !v_req) begin
                                v_pending[op_second] <= 0;
                                v_valid[op_second] <= 1;
                            end
                        end
                        default: begin
                            r_pending <= 0;
                            tag_we <= 1;
                        end
                        endcase
                    end
                end
            end
        end
        default: state <= S_IDLE;
        endcase

        // The first store leaves with its last WRITE and the second moves
        // up. In compact mode d_store_busy keeps a second store out
        // until the first has left, so the second entry drops out.
        if (w_done) begin
            if (!COMPACT) begin
                w_addr <= w2_addr;
                w_size <= w2_size;
                w_wdata <= w2_wdata;
            end
            w_pending <= !COMPACT && w2_pending;
            w2_pending <= 0;
        end
        if (d_valid && d_write) begin
            if (COMPACT || !w_pending || (w_done && !w2_pending)) begin
                w_pending <= 1;
                w_addr <= d_addr;
                w_size <= d_size;
                w_wdata <= store_data;
            end else begin
                w2_pending <= 1;
                w2_addr <= d_addr;
                w2_size <= d_size;
                w2_wdata <= store_data;
            end
        end

        if (reset) begin
            state <= S_INIT;
            wait_count <= INIT_CLOCKS[15:0];
            init_refreshes <= 0;
            refresh_count <= 10'(REFRESH_CLOCKS - 1);
            refresh_due <= 0;
            open <= 0;
            write_recovery <= 0;
            stale <= '1;
            fill_ready <= 0;
            ftag_we <= 0;
            prev2_valid <= 0;
            i_req_q <= 0;
            settle <= 0;
            look_valid <= 0;
            r_pending <= 0;
            w_pending <= 0;
            w2_pending <= 0;
            d_ready <= 0;
            tag_sweep <= 0;
            tag_we <= 0;
            cache_we <= 0;
            f_pending <= 0;
            f_prefetch <= 0;
            v_pending <= 0;
            v_valid <= 0;
            read_pipe <= 0;
            sd_cke <= 0;
            command(CMD_NOP);
        end
    end
endmodule

// The data cache's 128 words, with a byte-enabled write port and a read
// port registered from its address. Quartus gets an explicit altsyncram.
module wikireader_sdram_cache_ram #(
    parameter DEVICE_FAMILY = "Cyclone",
    parameter RAM_BLOCK_TYPE = "M4K"
) (
    input  wire        clk,
    input  wire        we,
    input  wire [6:0]  waddr,
    input  wire [3:0]  lanes,
    input  wire [31:0] wdata,
    input  wire [6:0]  raddr,
    output wire [31:0] q
);
`ifdef VERILATOR
    reg [31:0] ram [0:127];
    reg [31:0] q_r;
    integer i, lane;
    initial for (i = 0; i < 128; i = i + 1) ram[i] = 0;
    always @(posedge clk) begin
        for (lane = 0; lane < 4; lane = lane + 1)
            if (we && lanes[lane])
                ram[waddr][lane*8 +: 8] <= wdata[lane*8 +: 8];
        q_r <= ram[raddr];
    end
    assign q = q_r;
`else
    altsyncram #(
        .intended_device_family(DEVICE_FAMILY), .lpm_type("altsyncram"),
        .operation_mode("DUAL_PORT"), .ram_block_type(RAM_BLOCK_TYPE),
        .width_a(32), .widthad_a(7), .numwords_a(128), .width_byteena_a(4),
        .width_b(32), .widthad_b(7), .numwords_b(128),
        .outdata_reg_b("UNREGISTERED"), .address_reg_b("CLOCK0"),
        .read_during_write_mode_mixed_ports("DONT_CARE"),
        .power_up_uninitialized("FALSE")
    ) ram (
        .clock0(clk),
        .address_a(waddr), .wren_a(we), .byteena_a(lanes), .data_a(wdata),
        .address_b(raddr), .q_b(q)
    );
`endif
endmodule

// The two caches' tags in one true dual-port block RAM: port A holds the
// data cache's 32 tags, port B the fetch cache's. Each port reads or writes
// in a clock, and its read is registered from its address.
module wikireader_sdram_tag_ram #(
    parameter DEVICE_FAMILY = "Cyclone",
    parameter RAM_BLOCK_TYPE = "M4K"
) (
    input  wire        clk,
    input  wire        we_a,
    input  wire [4:0]  addr_a,
    input  wire [16:0] wdata_a,
    output wire [16:0] q_a,
    input  wire        we_b,
    input  wire [4:0]  addr_b,
    input  wire [16:0] wdata_b,
    output wire [16:0] q_b
);
`ifdef VERILATOR
    reg [16:0] ram [0:63];
    reg [16:0] qa_r, qb_r;
    integer i;
    initial for (i = 0; i < 64; i = i + 1) ram[i] = 0;
    always @(posedge clk) begin
        if (we_a)
            ram[{1'b0, addr_a}] <= wdata_a;
        qa_r <= we_a ? wdata_a : ram[{1'b0, addr_a}];
        if (we_b)
            ram[{1'b1, addr_b}] <= wdata_b;
        qb_r <= we_b ? wdata_b : ram[{1'b1, addr_b}];
    end
    assign q_a = qa_r;
    assign q_b = qb_r;
`else
    altsyncram #(
        .intended_device_family(DEVICE_FAMILY), .lpm_type("altsyncram"),
        .operation_mode("BIDIR_DUAL_PORT"), .ram_block_type(RAM_BLOCK_TYPE),
        .width_a(17), .widthad_a(6), .numwords_a(64),
        .width_b(17), .widthad_b(6), .numwords_b(64),
        .outdata_reg_a("UNREGISTERED"), .outdata_reg_b("UNREGISTERED"),
        .address_reg_b("CLOCK0"), .indata_reg_b("CLOCK0"), .wrcontrol_wraddress_reg_b("CLOCK0"),
        .read_during_write_mode_mixed_ports("DONT_CARE"),
        .power_up_uninitialized("FALSE")
    ) ram (
        .clock0(clk),
        .address_a({1'b0, addr_a}), .wren_a(we_a), .data_a(wdata_a), .q_a(q_a),
        .address_b({1'b1, addr_b}), .wren_b(we_b), .data_b(wdata_b), .q_b(q_b)
    );
`endif
endmodule
