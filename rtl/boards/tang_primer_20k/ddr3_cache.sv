// First-level cache in front of the DDR3 application port.
//
// The tag and data arrays are shared by the fetch and data ports. A
// one-line victim buffer keeps code displaced by a data fill. Stores
// update a cached copy and always go to memory through the
// write-combining buffer.
//
// After a line is filled for the fetch port, the following line is read
// ahead into a buffer outside the cache when the cache doesn't hold it.
// A fetch miss on that line is filled from the buffer.
//
// The display reads a row of the guest image as two lines straight from
// DDR3 into a separate buffer, so scanning an image in external memory
// leaves the contents of the cache alone. A store still in the
// write-combining buffer reaches the display one row or frame later.
module primer_ddr3_cache #(
    parameter integer INDEX_BITS = 10,
    parameter GOWIN_RAM = 0,
    // The cached range: 2^LINE_BITS lines of 16 bytes, 32 MiB by default.
    parameter integer LINE_BITS = 21
) (
    input  wire         reset_n,
    input  wire         cpu_clk,

    // Fetch port. A request registered on one edge is answered in the
    // following cycle.
    input  wire         i_req,
    input  wire [LINE_BITS+3:0] i_addr,
    output wire         i_ready,
    output wire [15:0]  i_rdata,
    output wire [15:0]  i_upper,

    // Data port, for aligned bytes, halfwords and words. d_valid marks a
    // request accepted on this edge. d_busy is high while a load can't be
    // accepted and d_store_busy while a store can't.
    input  wire         d_valid, d_write,
    input  wire [LINE_BITS+3:0] d_addr,
    input  wire [1:0]   d_size,
    input  wire [31:0]  d_wdata,
    output wire         d_busy, d_store_busy, d_ready,
    output wire [31:0]  d_rdata,

    // Display row buffer. v_req requests line v_line and the one after it.
    // v_base and v_valid describe the contents of the buffer. v_word is the
    // 32-bit word at v_index, whose high bit selects the second line.
    input  wire         v_req,
    input  wire [LINE_BITS-1:0] v_line,
    output reg  [LINE_BITS-1:0] v_base,
    output reg  [1:0]   v_valid,
    input  wire [2:0]   v_index,
    output wire [31:0]  v_word,

    input  wire         app_clk, app_calibrated,
    input  wire         app_cmd_ready, app_wr_ready,
    output wire         app_cmd_en, app_wr_en,
    output wire [2:0]   app_cmd,
    output wire [27:0]  app_addr,
    output wire [127:0] app_wdata,
    output wire [15:0]  app_mask,
    input  wire         app_rd_valid,
    input  wire [127:0] app_rdata
);
    localparam integer TAG_BITS = LINE_BITS - INDEX_BITS;

    (* async_reg = "true" *) reg [1:0] cpu_reset_pipe, app_reset_pipe;
    wire cpu_reset = cpu_reset_pipe[1], app_reset = app_reset_pipe[1];
    always @(posedge cpu_clk or negedge reset_n)
        if (!reset_n) cpu_reset_pipe <= 2'b11;
        else cpu_reset_pipe <= {cpu_reset_pipe[0], 1'b0};
    always @(posedge app_clk or negedge reset_n)
        if (!reset_n) app_reset_pipe <= 2'b11;
        else app_reset_pipe <= {app_reset_pipe[0], 1'b0};

    // ------------------------------------------------------------------
    // Line fill engine and data port state
    // ------------------------------------------------------------------
    // E_SETTLE follows a fill for the data port. E_PROBE and E_PROBED
    // follow a fill for the fetch port and look up the tag of the next line.
    localparam [3:0] E_IDLE = 0, E_REQUEST = 1, E_WAIT = 2, E_AHEAD = 3, E_CLAIM = 4,
                     E_WRITE = 5, E_SETTLE = 6, E_PROBE = 7, E_PROBED = 8, E_CLEAR = 9;
    localparam [1:0] B_CHECK = 0, B_RELOOK = 1, B_FILL = 2, B_BLOCKED = 3;
    localparam [1:0] P_NONE = 0, P_WANTED = 1, P_FLIGHT = 2, P_VALID = 3;
    reg [3:0] engine;
    reg [LINE_BITS-1:0] fill_line;
    reg fill_for_data, fill_from_ahead;
    reg [INDEX_BITS-1:0] clear_index;
    // The engine has the data port in these states.
    wire engine_port = engine == E_WRITE || engine == E_PROBE || engine == E_CLEAR;
    wire fill_pending = engine != E_IDLE;
    wire [INDEX_BITS-1:0] fill_index = fill_line[INDEX_BITS-1:0];
    wire [LINE_BITS-1:0] next_line = fill_line + {{(LINE_BITS-1){1'b0}}, 1'b1};

    reg b_pending, b_write;
    reg [1:0] b_state, b_size;
    reg [LINE_BITS+3:0] b_addr;
    reg [31:0] b_wdata;
    wire [LINE_BITS-1:0] b_line = b_addr[LINE_BITS+3:4];
    wire b_store_check = b_pending && b_write && b_state == B_CHECK;

    reg victim_valid;
    reg [LINE_BITS-1:0] victim_line;
    reg [127:0] victim_data;

    reg [1:0] ahead_state;
    reg [LINE_BITS-1:0] ahead_line;
    reg [127:0] ahead_data;
    reg ahead_cancelled;

    localparam [1:0] V_NONE = 0, V_WANTED = 1, V_FLIGHT = 2;
    reg [1:0] video_state;
    reg video_second, video_discard;
    // The row buffer is distributed RAM, filled from the mailbox a word a
    // clock. v_copy[2] marks a copy in progress and v_copy[1:0] the word.
    reg [2:0] v_copy;
    reg v_copy_second;
    reg [31:0] v_store [0:7];
    assign v_word = v_store[v_index];

    // ------------------------------------------------------------------
    // Memories
    // ------------------------------------------------------------------
    reg i_req_q;
    reg [LINE_BITS+3:0] i_addr_q;
    wire [TAG_BITS:0] a_tag, b_tag;
    wire [127:0] a_line, b_line_data;
    reg [127:0] mailbox_rdata;
    wire [127:0] fill_data = fill_from_ahead ? ahead_data : mailbox_rdata;

    // The addresses of the data port come from the engine or the held
    // request while one of them has the port, and from the next request
    // otherwise. The check cycle of a store leaves the tag port to the
    // next request. The engine reads the line it is about to replace as it
    // claims the port.
    wire b_relook = b_pending && b_state == B_RELOOK;
    wire b_released = !b_pending || b_state == B_BLOCKED || b_state == B_FILL;
    wire claim_read = engine == E_CLAIM && b_released;
    wire [INDEX_BITS-1:0] b_data_addr = engine_port || claim_read ? fill_index :
                                        b_store_check || b_relook ? b_addr[INDEX_BITS+3:4] :
                                        d_addr[INDEX_BITS+3:4];
    wire [INDEX_BITS-1:0] b_tag_addr = engine == E_CLEAR ? clear_index :
                                       engine == E_PROBE ? next_line[INDEX_BITS-1:0] :
                                       engine == E_WRITE || claim_read ? fill_index :
                                       b_relook ? b_addr[INDEX_BITS+3:4] : d_addr[INDEX_BITS+3:4];
    wire [15:0] byte_enable = (b_size == 0 ? 16'h1 : b_size == 1 ? 16'h3 : 16'hf) << b_addr[3:0];
    wire [31:0] store_word = b_size == 0 ? {4{b_wdata[7:0]}} : b_size == 1 ? {2{b_wdata[15:0]}} : b_wdata;
    wire [127:0] store_data = {4{store_word}};
    wire store_commit;
    wire fill_write = engine == E_WRITE;
    wire b_tag_we = fill_write || engine == E_CLEAR;
    wire [TAG_BITS:0] b_tag_din = engine == E_CLEAR ? {(TAG_BITS+1){1'b0}} :
                                  {1'b1, fill_line[LINE_BITS-1:INDEX_BITS]};

    genvar half;
    generate for (half = 0; half < 8; half = half + 1) begin : data_half
        primer_dpram #(.ADDR_BITS(INDEX_BITS), .WIDTH(16), .GOWIN_RAM(GOWIN_RAM)) ram (
            .clk(cpu_clk), .a_addr(i_addr[INDEX_BITS+3:4]), .a_dout(a_line[16*half +: 16]),
            .b_we(fill_write ? 2'b11 : store_commit ? byte_enable[2*half +: 2] : 2'b00),
            .b_addr(b_data_addr),
            .b_din(fill_write ? fill_data[16*half +: 16] : store_data[16*half +: 16]),
            .b_dout(b_line_data[16*half +: 16])
        );
    end endgenerate
    primer_dpram #(.ADDR_BITS(INDEX_BITS), .WIDTH(TAG_BITS + 1), .GOWIN_RAM(GOWIN_RAM)) tags (
        .clk(cpu_clk), .a_addr(i_addr[INDEX_BITS+3:4]), .a_dout(a_tag),
        .b_we({2{b_tag_we}}), .b_addr(b_tag_addr), .b_din(b_tag_din), .b_dout(b_tag)
    );

    // ------------------------------------------------------------------
    // Lookups
    // ------------------------------------------------------------------
    // A line being replaced misses on both ports until the cycle after the
    // write, which covers a fetch lookup made on the edge of that write.
    wire a_filling = fill_pending && engine != E_PROBED && i_addr_q[INDEX_BITS+3:4] == fill_index;
    wire a_hit = a_tag[TAG_BITS] && a_tag[TAG_BITS-1:0] == i_addr_q[LINE_BITS+3:INDEX_BITS+4] && !a_filling;
    wire victim_hit = victim_valid && victim_line == i_addr_q[LINE_BITS+3:4];
    wire [31:0] i_port = a_line[{i_addr_q[3:2], 5'b0} +: 32];
    assign i_ready = i_req_q && (a_hit || victim_hit);
    assign i_rdata = victim_hit ? victim_data[{i_addr_q[3:1], 4'b0} +: 16] :
                                  (i_addr_q[1] ? i_port[31:16] : i_port[15:0]);
    wire [6:0] upper_bit = {i_addr_q[3:2], 5'b10000};
    assign i_upper = victim_hit ? victim_data[upper_bit +: 16] : i_port[31:16];
    wire a_miss = i_req_q && !a_hit && !a_filling && !victim_hit;

    reg b_first, load_lookup, store_hit_q;
    wire b_filling = fill_pending && b_addr[INDEX_BITS+3:4] == fill_index;
    // A load gets one check per tag lookup. A miss issues another lookup
    // after the fill. Only a store can stall in B_CHECK and use a saved hit.
    wire tag_hit = b_tag[TAG_BITS] && b_tag[TAG_BITS-1:0] == b_addr[LINE_BITS+3:INDEX_BITS+4];
    wire b_checking = b_pending && b_state == B_CHECK;
    wire store_accept;
    wire load_done = load_lookup && tag_hit && !b_filling;
    wire store_done = b_checking && b_write && !b_filling && store_accept;
    assign store_commit = store_done && (b_first ? tag_hit : store_hit_q);
    assign d_ready = load_done || store_done;
    assign d_rdata = b_line_data[{b_addr[3:2], 5'b0} +: 32] >> {b_addr[1:0], 3'b0};
    // A store writes the line on the edge after the lookup, so a load
    // can't be accepted during the check of a store.
    assign d_store_busy = cpu_reset || engine == E_CLAIM || engine_port;
    assign d_busy = d_store_busy || b_store_check;

    // ------------------------------------------------------------------
    // DDR3 mailbox, shared by line reads and the store buffer
    // ------------------------------------------------------------------
    reg cpu_busy, request, response, mailbox_ahead, mailbox_video;
    (* async_reg = "true" *) reg [1:0] request_sync, response_sync, calibrated_sync;
    reg [LINE_BITS-1:0] mailbox_line;
    reg mailbox_write;
    reg [15:0] mailbox_bytes;
    reg [127:0] mailbox_wdata;
    wire completed = cpu_busy && response_sync[1] == request;
    wire mailbox_available = !cpu_busy || completed;
    wire calibrated = calibrated_sync[1];

    reg [LINE_BITS-1:0] store_line_addr;
    reg [15:0] store_bytes;
    reg [127:0] store_line;
    reg [3:0] store_age;
    wire store_pending = |store_bytes;
    wire same_store_line = store_line_addr == b_line;
    wire store_wanted = b_checking && b_write && !b_filling;
    // A line for the display stays in the mailbox while it is copied to the
    // row buffer, so the next read waits for the copy.
    wire v_hold = v_copy[2] || (completed && mailbox_video);
    // The display reads go first whenever the engine leaves the mailbox
    // free: the scanner shows a row a fixed time after the request, and
    // under a steady run of fills, read aheads and stores a display read
    // that waited for an idle engine missed that time. A display read
    // ahead of a store drain can show the old contents of the stored line
    // for one frame.
    wire send_video = mailbox_available && video_state == V_WANTED && calibrated && !v_hold &&
                      (engine == E_IDLE || engine == E_REQUEST || engine == E_AHEAD);
    // Drain before a line read, a store to another line, or after a bounded
    // residence time.
    wire send_store = mailbox_available && store_pending && !send_video &&
                      ((&store_age) || engine == E_REQUEST || (store_wanted && !same_store_line));
    // A store to another line is taken in the clock that drains the
    // pending one.
    assign store_accept = calibrated && (!store_pending || same_store_line || (mailbox_available && !send_video));
    wire send_read = mailbox_available && !store_pending && engine == E_REQUEST && calibrated &&
                     !v_hold && !send_video;
    wire send_ahead = mailbox_available && !store_pending && ahead_state == P_WANTED &&
                      (engine == E_IDLE || engine == E_AHEAD) && calibrated && !v_hold && !send_video;

    // ------------------------------------------------------------------
    // Control
    // ------------------------------------------------------------------
    // A fill for the data port starts after a load misses. A request held
    // behind the engine releases the port and looks again afterwards.
    wire b_start_fill = b_checking && !b_write && !load_done && !fill_pending;
    wire a_start_fill = a_miss && !fill_pending && !b_start_fill;
    wire ahead_match = ahead_state != P_NONE && !ahead_cancelled && ahead_line == i_addr_q[LINE_BITS+3:4];
    wire probe_hit = b_tag[TAG_BITS] && b_tag[TAG_BITS-1:0] == next_line[LINE_BITS-1:INDEX_BITS];

    always @(posedge cpu_clk) begin
        i_req_q <= i_req;
        i_addr_q <= i_addr;
        if (cpu_reset) begin
            i_req_q <= 0;
            b_pending <= 0;
            load_lookup <= 0;
            b_state <= B_CHECK;
            // Clear every tag before the first lookup can hit.
            engine <= E_CLEAR;
            clear_index <= 0;
            request <= 0;
            response_sync <= 0;
            calibrated_sync <= 0;
            cpu_busy <= 0;
            store_bytes <= 0;
            store_age <= 0;
            ahead_state <= P_NONE;
            ahead_cancelled <= 0;
            victim_valid <= 0;
            video_state <= V_NONE;
            video_second <= 0;
            video_discard <= 0;
            v_valid <= 0;
            v_copy <= 0;
        end else begin
            response_sync <= {response_sync[0], response};
            calibrated_sync <= {calibrated_sync[0], app_calibrated};

            // Data port
            b_first <= d_valid || b_relook;
            load_lookup <= d_valid ? !d_write : b_relook && !b_write;
            if (b_first)
                store_hit_q <= tag_hit;
            // A valid request arrives only when the previous one has
            // completed. Sample the bus into an available slot without
            // routing the late translation and exception decision to
            // the clock enable of every address and data register.
            if (!b_pending || d_ready) begin
                b_write <= d_write;
                b_size <= d_size;
                b_addr <= d_addr;
                b_wdata <= d_wdata;
            end
            if (d_valid) begin
                b_pending <= 1;
                b_state <= B_CHECK;
            end else if (d_ready) begin
                b_pending <= 0;
            end else if (b_pending) begin
                case (b_state)
                    B_CHECK: begin
                        if (b_start_fill)
                            b_state <= B_FILL;
                        else if (!b_write)
                            b_state <= fill_pending ? B_BLOCKED : B_RELOOK;
                        else if (b_filling)
                            b_state <= B_BLOCKED;
                    end
                    B_RELOOK: b_state <= B_CHECK;
                    B_BLOCKED: if (!fill_pending) b_state <= B_RELOOK;
                    default: begin end
                endcase
            end

            // Fill engine
            case (engine)
                E_IDLE, E_SETTLE: begin
                    engine <= E_IDLE;
                    fill_from_ahead <= 0;
                    if (b_start_fill) begin
                        engine <= E_REQUEST;
                        fill_line <= b_line;
                        fill_for_data <= 1;
                    end else if (a_start_fill) begin
                        engine <= ahead_match ? E_AHEAD : E_REQUEST;
                        fill_line <= i_addr_q[LINE_BITS+3:4];
                        fill_for_data <= 0;
                    end
                end
                E_REQUEST: if (send_read) engine <= E_WAIT;
                E_WAIT: if (completed) engine <= E_CLAIM;
                // The line was requested ahead. A store to it in the
                // meantime leaves an ordinary read.
                E_AHEAD: begin
                    if (ahead_state == P_NONE) begin
                        engine <= E_REQUEST;
                    end else if (ahead_state == P_VALID) begin
                        engine <= E_CLAIM;
                        fill_from_ahead <= 1;
                    end
                end
                E_CLAIM: if (b_released) engine <= E_WRITE;
                E_WRITE: begin
                    if (fill_for_data) begin
                        engine <= E_SETTLE;
                        b_state <= B_RELOOK;
                    end else begin
                        engine <= E_PROBE;
                    end
                end
                E_PROBE: engine <= E_PROBED;
                E_PROBED: engine <= E_IDLE;
                default: begin
                    clear_index <= clear_index + 1'b1;
                    if (&clear_index)
                        engine <= E_IDLE;
                end
            endcase

            // A store to the victim leaves the copy stale.
            if (store_done && b_line == victim_line)
                victim_valid <= 0;
            if (fill_write && fill_for_data && b_tag[TAG_BITS]) begin
                victim_valid <= 1;
                victim_line <= {b_tag[TAG_BITS-1:0], fill_index};
                victim_data <= b_line_data;
            end

            // Read ahead
            if (engine == E_WRITE && fill_from_ahead)
                ahead_state <= P_NONE;
            if (engine == E_PROBED && !probe_hit && ahead_state != P_FLIGHT && fill_line != {LINE_BITS{1'b1}}) begin
                ahead_state <= P_WANTED;
                ahead_line <= next_line;
            end
            if (send_ahead)
                ahead_state <= P_FLIGHT;
            if (completed && mailbox_ahead) begin
                ahead_data <= mailbox_rdata;
                ahead_state <= ahead_cancelled ? P_NONE : P_VALID;
                ahead_cancelled <= 0;
            end
            // A read ahead launched on the store edge also sees old DDR
            // data. Keep it in flight and discard the response, just like
            // a read launched before the store entered the buffer.
            if (store_done && b_line == ahead_line) begin
                if (send_ahead || (ahead_state == P_FLIGHT && !(completed && mailbox_ahead)))
                    ahead_cancelled <= 1;
                else
                    ahead_state <= P_NONE;
            end

            // Display row buffer. A request during a read restarts the
            // row once that read has returned.
            if (send_video)
                video_state <= V_FLIGHT;
            if (completed && mailbox_video) begin
                if (video_discard) begin
                    video_discard <= 0;
                    video_second <= 0;
                    video_state <= V_WANTED;
                end else begin
                    v_copy <= 3'b100;
                    v_copy_second <= video_second;
                    video_second <= 1;
                    video_state <= video_second ? V_NONE : V_WANTED;
                end
            end
            if (v_copy[2]) begin
                v_copy <= v_copy + 3'd1;
                if (v_copy[1:0] == 2'd3)
                    v_valid[v_copy_second] <= 1;
            end
            if (v_req) begin
                v_base <= v_line;
                v_valid <= 0;
                v_copy <= 0;
                if (send_video || (video_state == V_FLIGHT && !(completed && mailbox_video))) begin
                    video_discard <= 1;
                end else begin
                    video_discard <= 0;
                    video_second <= 0;
                    video_state <= V_WANTED;
                end
            end

            // Mailbox and store buffer
            if (completed)
                cpu_busy <= 0;
            if (send_store || send_read || send_ahead || send_video) begin
                mailbox_line <= send_store ? store_line_addr : send_read ? fill_line :
                                send_ahead ? ahead_line : v_base + {{(LINE_BITS-1){1'b0}}, video_second};
                mailbox_write <= send_store;
                mailbox_ahead <= send_ahead;
                mailbox_video <= send_video;
                request <= !request;
                cpu_busy <= 1;
            end
            if (store_pending && !(&store_age))
                store_age <= store_age + 1'b1;
            if (send_store) begin
                mailbox_bytes <= store_bytes;
                mailbox_wdata <= store_line;
                store_bytes <= 0;
            end
            if (store_done) begin
                if (!store_pending || send_store) begin
                    store_line_addr <= b_line;
                    store_age <= 0;
                    store_bytes <= byte_enable;
                end else begin
                    store_bytes <= store_bytes | byte_enable;
                end
            end
        end
    end

    always @(posedge cpu_clk)
        if (v_copy[2])
            v_store[{v_copy_second, v_copy[1:0]}] <= mailbox_rdata[{v_copy[1:0], 5'b0} +: 32];

    genvar byte_lane;
    generate for (byte_lane = 0; byte_lane < 16; byte_lane = byte_lane + 1) begin : combine_bytes
        always @(posedge cpu_clk)
            if (store_done && byte_enable[byte_lane])
                store_line[byte_lane*8 +: 8] <= store_data[byte_lane*8 +: 8];
    end endgenerate

    // ------------------------------------------------------------------
    // Application clock domain
    // ------------------------------------------------------------------
    // Each payload is stable through the two synchronizer stages of the
    // other clock domain and until it is consumed there.
    reg waiting_for_read, wanted;

    // The IP takes rank, bank, row, and x16 column fields. The 1 Gbit chip
    // has 13 row bits. Put each 16 MiB region in a separate bank and keep A13 low.
    // The three low column bits align each BL8 burst.
    wire [22:0] ddr_line = 23'(mailbox_line);
    assign app_addr = {1'b0, ddr_line[22:20], 1'b0, ddr_line[19:0], 3'b0};
    assign app_cmd = mailbox_write ? 3'b000 : 3'b001;
    wire accepted = wanted && app_cmd_ready && (!mailbox_write || app_wr_ready);
    assign app_cmd_en = accepted;
    assign app_wr_en = app_cmd_en && mailbox_write;
    assign app_wdata = mailbox_wdata;
    assign app_mask = ~mailbox_bytes;

    always @(posedge app_clk) begin
        if (app_reset) begin
            request_sync <= 0;
            response <= 0;
            waiting_for_read <= 0;
            wanted <= 0;
        end else begin
            request_sync <= {request_sync[0], request};
            if (accepted)
                wanted <= 0;
            else if (!waiting_for_read && request_sync[1] != response && app_calibrated)
                wanted <= 1;
            if (accepted) begin
                if (mailbox_write)
                    response <= request_sync[1];
                else
                    waiting_for_read <= 1;
            end
            if (waiting_for_read && app_rd_valid) begin
                mailbox_rdata <= app_rdata;
                response <= request_sync[1];
                waiting_for_read <= 0;
            end
        end
    end
endmodule

// Block RAM with a read port and a read/write port. The second port has a
// write enable for each byte, and a write leaves its output unchanged.
module primer_dpram #(
    parameter integer ADDR_BITS = 11,
    parameter integer WIDTH = 8,
    parameter GOWIN_RAM = 0
) (
    input  wire                 clk,
    input  wire [ADDR_BITS-1:0] a_addr,
    output wire [WIDTH-1:0]     a_dout,
    input  wire [1:0]           b_we,
    input  wire [ADDR_BITS-1:0] b_addr,
    input  wire [WIDTH-1:0]     b_din,
    output wire [WIDTH-1:0]     b_dout
);
    generate if (GOWIN_RAM) begin : vendor
        // An 8-bit block holds 2048 entries and a 16-bit block 1024. The
        // 16-bit mode takes its byte enables on the two low address bits.
        localparam integer BLOCK_BITS = WIDTH <= 8 ? 11 : 10;
        localparam integer BLOCKS = 1 << (ADDR_BITS - BLOCK_BITS);
        localparam integer BLOCK_WIDTH = WIDTH <= 8 ? 8 : 16;
        wire [15:0] a_q [0:BLOCKS-1], b_q [0:BLOCKS-1];
        wire [13:0] a_ad = WIDTH <= 8 ? {a_addr[10:0], 3'b0} : {a_addr[9:0], 4'b0011};
        wire [13:0] b_ad = WIDTH <= 8 ? {b_addr[10:0], 3'b0} : {b_addr[9:0], 2'b00, b_we};
        wire b_write = WIDTH <= 8 ? b_we[0] : |b_we;
        // On GW2A silicon, a port in normal or write-through mode that
        // writes one address corrupts bits of the address it read last
        // (yosys issue 6365). Port B reads and writes, so it runs in
        // read-before-write mode.
        genvar block;
        for (block = 0; block < BLOCKS; block = block + 1) begin : block_ram
            wire a_select, b_select;
            if (BLOCKS == 1) begin : single
                assign a_select = 1'b1;
                assign b_select = 1'b1;
            end else begin : several
                assign a_select = a_addr[ADDR_BITS-1:BLOCK_BITS] == block;
                assign b_select = b_addr[ADDR_BITS-1:BLOCK_BITS] == block;
            end
            DPB #(.BIT_WIDTH_0(BLOCK_WIDTH), .BIT_WIDTH_1(BLOCK_WIDTH),
                  .READ_MODE0(1'b0), .READ_MODE1(1'b0),
                  .WRITE_MODE0(2'b00), .WRITE_MODE1(2'b10)) ram (
                .CLKA(clk), .CEA(a_select), .OCEA(1'b1), .RESETA(1'b0), .WREA(1'b0),
                .BLKSELA(3'b0), .ADA(a_ad), .DIA(16'b0), .DOA(a_q[block]),
                .CLKB(clk), .CEB(b_select), .OCEB(1'b1), .RESETB(1'b0), .WREB(b_write),
                .BLKSELB(3'b0), .ADB(b_ad), .DIB({{(16-WIDTH){1'b0}}, b_din}), .DOB(b_q[block])
            );
        end
        if (BLOCKS == 1) begin : direct
            assign a_dout = a_q[0][WIDTH-1:0];
            assign b_dout = b_q[0][WIDTH-1:0];
        end else begin : selected
            reg [ADDR_BITS-BLOCK_BITS-1:0] a_block, b_block;
            always @(posedge clk) begin
                a_block <= a_addr[ADDR_BITS-1:BLOCK_BITS];
                b_block <= b_addr[ADDR_BITS-1:BLOCK_BITS];
            end
            assign a_dout = a_q[a_block][WIDTH-1:0];
            assign b_dout = b_q[b_block][WIDTH-1:0];
        end
    end else begin : inferred
        localparam integer LOW = WIDTH <= 8 ? WIDTH : 8;
        reg [WIDTH-1:0] ram [0:(1<<ADDR_BITS)-1];
        reg [WIDTH-1:0] a_q, b_q;
        integer i;
        initial for (i = 0; i < (1 << ADDR_BITS); i = i + 1) ram[i] = 0;
        always @(posedge clk) begin
            a_q <= ram[a_addr];
            if (b_we[0])
                ram[b_addr][LOW-1:0] <= b_din[LOW-1:0];
            // Read-before-write: a write returns the old contents.
            b_q <= ram[b_addr];
        end
        if (WIDTH > 8) begin : high_byte
            always @(posedge clk)
                if (b_we[1])
                    ram[b_addr][WIDTH-1:8] <= b_din[WIDTH-1:8];
        end
        assign a_dout = a_q;
        assign b_dout = b_q;
    end endgenerate
endmodule
