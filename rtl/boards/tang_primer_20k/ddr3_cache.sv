// First-level cache in front of the DDR3 application port.
//
// Primer shares the tag and data arrays between the two ports.
// A one-line victim buffer keeps code displaced by a data fill.
// KV260 Linux gives instructions and data separate arrays. A fill
// replaces a line only on its own side. Stores check both tags,
// update either or both cached copies and always go to memory
// through the write-combining buffer. With ASSOCIATIVE_FETCH the
// instruction store has four ways. The data cache stays direct-mapped.
//
// After a line is filled for the fetch port, the following line is read
// ahead into a buffer outside the cache when the cache doesn't hold it.
// A fetch miss on that line is filled from the buffer.
// KV260 Linux shares the buffer with data loads. After a data miss it
// fetches the next 16 bytes within the same 128-byte L2 pair. Stores
// cancel a matching read-ahead from either port.
//
// The display reads a row of the guest image as two lines straight from
// DDR3 into a buffer of its own, so scanning an image in external memory
// leaves the cache's contents alone. A store still in the write-combining
// buffer reaches the display one row or frame later.
module primer_ddr3_cache #(
    parameter integer INDEX_BITS = 10,
    parameter GOWIN_RAM = 0,
    parameter PREFETCH = 1,
    parameter DATA_PREFETCH = 0,
    parameter STREAM_BUFFER = 0,
    parameter ASSOCIATIVE_FETCH = 0,
    // Give loads a dedicated data RAM. FAST_FILL supplies
    // separate tag arrays with a second port for store checks.
    parameter EXTRA_READ_PORT = 0,
    // The KV260 L2 accepts a held valid signal, so it can steer the
    // RAM read address without waiting for its own ready signal.
    // The Primer PHY requires a strobe only on an accepted command.
    parameter APP_READY_VALID = 0,
    // With app_clk the same clock as cpu_clk, the mailbox's toggles are
    // read without synchronizer stages, a line read ends in the clock its
    // data returns, and a fetch from a line being filled is answered from
    // the returned data before the line is written.
    parameter SAME_CLOCK = 0,
    // The cached range: 2^LINE_BITS lines of 16 bytes, 32 MiB by default.
    parameter integer LINE_BITS = 21,
    // 0 leaves out line transfers (d_size 3), and halfwords and words
    // that cross a word inside a line. Only the extended core issues
    // them.
    parameter LINE_TRANSFERS = 1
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

    // Data port. d_valid marks a request accepted on this edge. d_busy
    // reports that the port can't take a load and d_store_busy that it
    // can't take a store.
    input  wire         d_valid, d_write,
    input  wire [LINE_BITS+3:0] d_addr,
    input  wire [1:0]   d_size,
    input  wire         d_copy,
    // The KV260 Linux ARM window shares this port. Hold its data
    // and byte lanes through d_ready. Its reads return a whole line.
    input  wire         d_window,
    input  wire [127:0] window_data,
    input  wire [15:0]  window_lanes,
    output wire [127:0] window_result,
    input  wire [31:0]  d_wdata,
    output wire         d_busy, d_store_busy, d_ready, d_store_ready,
    output wire [31:0]  d_rdata,

    // Display row buffer. v_req asks for line v_line and the one after it.
    // v_base and v_valid describe what the buffer holds. v_word is the
    // 32-bit word at v_index, whose high bit selects the second line.
    input  wire         v_req,
    input  wire [LINE_BITS-1:0] v_line,
    output reg  [LINE_BITS-1:0] v_base,
    output reg  [1:0]   v_valid,
    input  wire [2:0]   v_index,
    output wire [31:0]  v_word,

    output wire         stream_taken,
    output wire [LINE_BITS-1:0] stream_line,
    input  wire         stream_hit,
    input  wire [127:0] stream_data,

    input  wire         app_clk, app_calibrated,
    input  wire         app_cmd_ready, app_wr_ready,
    output wire         app_cmd_en, app_wr_en,
    output wire [2:0]   app_cmd,
    output wire [27:0]  app_addr,
    // The line of the request, for a memory port addressed by line.
    output wire [LINE_BITS-1:0] app_line,
    output wire [127:0] app_wdata,
    output wire [15:0]  app_mask,
    input  wire         app_rd_valid,
    input  wire [127:0] app_rdata
);
    localparam integer TAG_BITS = LINE_BITS - INDEX_BITS;
    localparam FAST_FILL = SAME_CLOCK && DATA_PREFETCH;
    localparam SPLIT = EXTRA_READ_PORT && FAST_FILL;
    localparam WORD_FETCH = SPLIT && INDEX_BITS == 13 && !GOWIN_RAM;
    localparam ASSOCIATIVE = WORD_FETCH && ASSOCIATIVE_FETCH;
    localparam WAYS = ASSOCIATIVE ? 4 : 1;
    localparam SET_BITS = ASSOCIATIVE ? INDEX_BITS-2 : INDEX_BITS;
    localparam CODE_TAG = LINE_BITS - SET_BITS;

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
    // follow a fill for the fetch port and look up the next line's tag.
    localparam [3:0] E_IDLE = 0, E_REQUEST = 1, E_WAIT = 2, E_AHEAD = 3, E_CLAIM = 4,
                     E_WRITE = 5, E_SETTLE = 6, E_PROBE = 7, E_PROBED = 8, E_CLEAR = 9;
    localparam [1:0] B_CHECK = 0, B_RELOOK = 1, B_FILL = 2, B_BLOCKED = 3;
    localparam [1:0] P_NONE = 0, P_WANTED = 1, P_FLIGHT = 2, P_VALID = 3;
    // Keep the late L2 hit signal local to the wait state.
    (* extract_enable = "no" *) reg [3:0] engine;
    reg [LINE_BITS-1:0] fill_line;
    reg fill_for_data, fill_from_ahead;
    reg [INDEX_BITS-1:0] clear_index;
    reg [7:0] last_data;
    reg last_valid;
    wire engine_owns_port = engine == E_WRITE || engine == E_PROBE || engine == E_CLEAR;
    wire fill_pending = engine != E_IDLE;
    wire [INDEX_BITS-1:0] fill_index = fill_line[INDEX_BITS-1:0];
    wire [LINE_BITS-1:0] next_line = fill_line + {{(LINE_BITS-1){1'b0}}, 1'b1};

    // Page offsets suffice for a direction hint. Always construct
    // the speculative address from the actual fill and check its tag.
    wire backward = last_valid && last_data == next_line[7:0];
    wire can_prefetch = backward ? (|fill_line[2:0]) : !(&fill_line[2:0]);
    wire [2:0] next_subline = backward ? fill_line[2:0] - 1'b1 : next_line[2:0];
    reg b_pending, b_write, b_copy, b_window;
    reg [1:0] b_state, b_size;
    wire b_whole = LINE_TRANSFERS != 0 && b_size == 3;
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
    // clock. v_copy[2] marks a copy in progress and v_copy[1:0] its word.
    reg [2:0] v_copy;
    reg v_copy_second;
    reg [31:0] v_store [0:7];
    assign v_word = v_store[v_index];

    // ------------------------------------------------------------------
    // Memories
    // ------------------------------------------------------------------
    reg i_req_q;
    reg [LINE_BITS+3:0] i_addr_q;
    wire [TAG_BITS:0] b_tag;
    wire [CODE_TAG:0] a_tag [0:WAYS-1];
    wire [SET_BITS-1:0] fetch_set = i_addr_q[SET_BITS+3:4];
    wire [CODE_TAG-1:0] fetch_tag = i_addr_q[LINE_BITS+3:SET_BITS+4];
    wire [3:0] hits, ways_valid, store_hits, probe_hits;
    if (!ASSOCIATIVE) begin : direct_tags
        assign hits[3:1] = 0;
        assign ways_valid[3:1] = 0;
        assign store_hits[3:1] = 0;
        assign probe_hits[3:1] = 0;
    end
    wire [1:0] hit_way = {hits[3] || hits[2], hits[3] || hits[1]};
    // When a copy or data fill writes through B, use A for the next
    // load. Replay an index collision unless the fill supplies the data.
    wire refill_read = FAST_FILL && engine == E_WRITE && fill_for_data;
    wire overlap = (b_store_check && (SPLIT || (DATA_PREFETCH && b_copy && !b_window))) || refill_read;
    wire borrow = !SPLIT && overlap;
    wire collision = overlap && (refill_read ? fill_index : b_addr[INDEX_BITS+3:4]) ==
                              d_addr[INDEX_BITS+3:4];
    wire [INDEX_BITS-1:0] a_data_addr = borrow ? d_addr[INDEX_BITS+3:4] : i_addr[INDEX_BITS+3:4];
    reg from_a;
    wire [127:0] a_line, b_ram_data, load_port;
    wire [127:0] b_line_data = SPLIT ? load_port : from_a ? a_line : b_ram_data;

    // The instruction tag still reads on A. Reuse the previous data
    // when it came from the same index without an intervening write.
    reg [INDEX_BITS-1:0] last_index;
    // Select the requested word from the preceding read on the
    // borrow edge. The index check and current tag validate it.
    reg [31:0] last_i;
    reg shadow_valid, last_write;
    wire [31:0] fetch_word;
    wire [31:0] i_port = WORD_FETCH ? fetch_word :
                         from_a ? last_i : a_line[{i_addr_q[3:2], 5'b0} +: 32];
    reg [127:0] mailbox_rdata;
    wire [127:0] fill_data = fill_from_ahead ? ahead_data : mailbox_rdata;

    // The data port's addresses come from the engine or the held request
    // when either owns the port, and from the next request otherwise. A
    // store's check cycle leaves the tag port to the next request.
    // The engine reads the line it is about to replace as it claims the
    // port.
    wire quick_install, keep_source;
    wire b_relook = b_pending && b_state == B_RELOOK;
    wire b_released = !b_pending || b_state == B_BLOCKED || b_state == B_FILL;
    wire claim_read = engine == E_CLAIM && b_released;
    wire [INDEX_BITS-1:0] b_data_addr = engine_owns_port || claim_read ? fill_index :
                                        b_store_check || b_relook || keep_source ? b_addr[INDEX_BITS+3:4] :
                                        d_addr[INDEX_BITS+3:4];
    wire [INDEX_BITS-1:0] b_tag_addr = engine == E_CLEAR ? clear_index :
                                       engine == E_PROBE ? next_line[INDEX_BITS-1:0] :
                                       engine == E_WRITE || claim_read ? fill_index :
                                       FAST_FILL || b_relook ? b_addr[INDEX_BITS+3:4] : d_addr[INDEX_BITS+3:4];
    // Rotate by words when saving the source and by bytes at the
    // store. Both source fragments use the first address's word index.
    reg [127:0] copy_data, spare;
    reg copy_pack;
    function automatic [63:0] pack565(input [127:0] pixels);
        for (int k = 0; k < 4; k++)
            pack565[16*k +: 16] = {pixels[32*k+19 +: 5], pixels[32*k+10 +: 6], pixels[32*k+3 +: 5]};
    endfunction
    reg [3:0] copy_offset;
    wire [1:0] copy_word = b_copy ? copy_offset[3:2] : b_addr[3:2];
    wire [127:0] rotated = 128'({window_result, window_result} >> {copy_word, 5'b0});
    wire [127:0] copy_aligned = 128'({copy_data, copy_data} >> {copy_offset[1:0], 3'b0});
    wire [15:0] store_lanes = b_size == 0 ? 16'h1 : b_size == 1 ? 16'h3 : 16'hf;
    // Rotate the word, so the high bytes of a store at any address are
    // in the lanes of the next word.
    wire [31:0] store_word = 32'({b_wdata, b_wdata} >> {-b_addr[1:0], 3'b0});
    wire [127:0] copy_result = SPLIT && copy_pack ? {pack565(copy_data), pack565(spare)} : copy_aligned;
    wire [127:0] store_data = b_window ? window_data : b_copy ? copy_result : {4{store_word}};
    // Enable all four banks for a saved line or a repeated word.
    wire [15:0] byte_enable = b_window ? window_lanes : b_whole ? 16'hffff :
                              store_lanes << b_addr[3:0];
    wire store_commit;
    wire fill_write = engine == E_WRITE;
    wire data_fill = fill_write && (!SPLIT || fill_for_data);
    wire b_tag_we = data_fill || quick_install || engine == E_CLEAR;
    // With separate tags, a data fill doesn't displace code.
    // Use each instruction tag RAM's second port to check for stores
    // to a cached instruction, including writes via the ARM window.
    wire [CODE_TAG:0] tag_port [0:WAYS-1];
    wire [CODE_TAG-1:0] store_tag = b_addr[LINE_BITS+3:SET_BITS+4];
    wire [1:0] store_way = {store_hits[3] || store_hits[2], store_hits[3] || store_hits[1]};
    wire code_hit = |store_hits;
    wire [1:0] fill_way, read_way;
    reg b_first, code_hit_q;
    wire store_done;
    wire update_code = store_done && (b_first ? code_hit : code_hit_q);
    wire code_fill = fill_write && !fill_for_data;
    wire [INDEX_BITS-1:0] load_addr = b_relook ? b_addr[INDEX_BITS+3:4] : d_addr[INDEX_BITS+3:4];
    wire [INDEX_BITS-1:0] code_addr = engine == E_CLEAR ? clear_index :
                                      engine == E_PROBE ? next_line[INDEX_BITS-1:0] :
                                      code_fill ? fill_index : load_addr;
`ifdef VERILATOR
    always @(posedge cpu_clk)
        if (!cpu_reset && SPLIT && ((store_done && (code_fill || quick_install)) ||
            (d_valid && (code_fill || engine == E_PROBE))))
            $fatal(1, "conflicting instruction cache writes");
`endif
    wire write_code = SPLIT ? (engine == E_CLEAR || code_fill) : b_tag_we;
    wire [TAG_BITS:0] b_tag_din = engine == E_CLEAR ? {(TAG_BITS+1){1'b0}} :
                                  {1'b1, engine == E_IDLE && FAST_FILL ? b_line[LINE_BITS-1:INDEX_BITS] :
                                                         fill_line[LINE_BITS-1:INDEX_BITS]};

    // Register data, address and enables together so a tag match
    // needn't drive every RAM on the same edge. Both caches can
    // share the payload and index of a store. A conflicting lookup
    // has to retry even if it's already replaying.
    wire [INDEX_BITS-1:0] write_addr = fill_write ? fill_index : b_addr[INDEX_BITS+3:4];
    reg [INDEX_BITS-1:0] commit_index;
    reg commit_valid, code_valid;
    always @(posedge cpu_clk) begin
        commit_index <= write_addr;
        commit_valid <= !cpu_reset && SPLIT && (data_fill || quick_install || store_commit);
        code_valid <= !cpu_reset && SPLIT && (code_fill || update_code);
        if (b_first)
            code_hit_q <= code_hit;
    end
    wire data_clash = commit_valid && commit_index == d_addr[INDEX_BITS+3:4];
    wire retry_again = commit_valid && commit_index == b_addr[INDEX_BITS+3:4] && !b_write;
    reg fetch_clash;
    always @(posedge cpu_clk)
        fetch_clash <= code_valid && commit_index[SET_BITS-1:0] == i_addr[SET_BITS+3:4];
    // The instruction store reads one word on A. Port B looks
    // up a full line alongside its tag in case a store hits.
    // Merge any modified bytes before the registered write. When
    // the write uses that port, replay a conflicting store lookup.
    reg code_valid_q;
    always @(posedge cpu_clk)
        code_valid_q <= code_valid;
    wire code_busy = WORD_FETCH && b_first && b_write && (code_valid || code_valid_q);
    if (WORD_FETCH) begin : words
        wire [SET_BITS-1:0] addr = code_valid ? commit_index[SET_BITS-1:0] : load_addr[SET_BITS-1:0];
        reg [1:0] selected;
        always @(posedge cpu_clk)
            if (code_fill || b_first)
                selected <= code_fill ? fill_way : store_way;

        // Read the ways in parallel. Merge a partial store separately
        // in each so the tag match only selects the write enable.
        wire [31:0] data [0:WAYS-1];
        for (genvar way = 0; way < WAYS; way++) begin : bank
            wire write_way = code_valid && (!ASSOCIATIVE || selected == way);
            wire [127:0] resident;
            reg [127:0] incoming;
            always @(posedge cpu_clk)
                if (code_fill || b_first)
                    for (integer k = 0; k < 16; k = k + 1)
                        incoming[8*k +: 8] <= code_fill ? fill_data[8*k +: 8] :
                            byte_enable[k] ? store_data[8*k +: 8] : resident[8*k +: 8];
            primer_instruction_ram #(.SET_BITS(SET_BITS)) ram (
                .clk(cpu_clk), .fetch(i_addr[SET_BITS+3:2]), .instruction(data[way]),
                .we(write_way), .addr(addr), .din(incoming), .dout(resident)
            );
        end
        if (ASSOCIATIVE)
            assign fetch_word = data[read_way];
        else
            assign fetch_word = data[0];
    end else begin : line_read
        assign fetch_word = 0;
    end
    genvar half;
    generate for (half = 0; half < 8; half = half + 1) begin : data_half
        wire [1:0] next_lanes = data_fill || quick_install ? 2'b11 :
                           store_commit ? byte_enable[2*half +: 2] : 2'b00;
        wire [15:0] next_data = fill_write ? fill_data[16*half +: 16] :
                           FAST_FILL && !b_write ? ahead_data[16*half +: 16] : store_data[16*half +: 16];
        reg [1:0] commit_lanes, code_lanes;
        reg [15:0] commit_data;
        always @(posedge cpu_clk) begin
            commit_lanes <= cpu_reset ? 2'b0 : next_lanes;
            code_lanes <= cpu_reset ? 2'b0 : code_fill ? 2'b11 :
                          update_code ? byte_enable[2*half +: 2] : 2'b00;
            commit_data <= next_data;
        end
        wire [1:0] lanes = SPLIT ? commit_lanes : next_lanes;
        wire [15:0] data = SPLIT ? commit_data : next_data;
        if (WORD_FETCH) begin : unused_line
            assign a_line[16*half +: 16] = 0;
            assign b_ram_data[16*half +: 16] = 0;
        end else begin : line_ram
            primer_dpram #(.ADDR_BITS(INDEX_BITS), .WIDTH(16), .GOWIN_RAM(GOWIN_RAM)) ram (
                .clk(cpu_clk), .a_addr(a_data_addr), .a_dout(a_line[16*half +: 16]),
                .b_we(SPLIT ? code_lanes : lanes), .b_addr(SPLIT ? commit_index : b_data_addr),
                .b_din(data), .b_dout(b_ram_data[16*half +: 16])
            );
        end
        if (SPLIT) begin : loads
            primer_dpram #(.ADDR_BITS(INDEX_BITS), .WIDTH(16), .GOWIN_RAM(GOWIN_RAM)) ram_d (
                .clk(cpu_clk), .a_addr(load_addr), .a_dout(load_port[16*half +: 16]),
                .b_we(lanes), .b_addr(commit_index), .b_din(data), .b_dout()
            );
        end else begin : shared
            assign load_port[16*half +: 16] = 0;
        end
    end endgenerate
    wire [INDEX_BITS-1:0] tag_addr = SPLIT ? code_addr : b_tag_addr;
    wire [CODE_TAG:0] tag_din = ASSOCIATIVE ?
        {engine != E_CLEAR, fill_line[LINE_BITS-1:SET_BITS]} : (CODE_TAG+1)'(b_tag_din);
    wire [CODE_TAG-1:0] next_tag = next_line[LINE_BITS-1:SET_BITS];
    for (genvar way = 0; way < WAYS; way++) begin : code_tags
        wire tag_we = write_code && (engine == E_CLEAR || fill_way == way);
        primer_dpram #(.ADDR_BITS(SET_BITS), .WIDTH(CODE_TAG + 1), .GOWIN_RAM(GOWIN_RAM)) tags (
            .clk(cpu_clk), .a_addr(i_addr[SET_BITS+3:4]), .a_dout(a_tag[way]),
            .b_we({2{tag_we}}), .b_addr(tag_addr[SET_BITS-1:0]),
            .b_din(tag_din), .b_dout(tag_port[way])
        );
        assign ways_valid[way] = a_tag[way][CODE_TAG];
        assign hits[way] = ways_valid[way] && a_tag[way][CODE_TAG-1:0] == fetch_tag;
        assign store_hits[way] = tag_port[way][CODE_TAG] && tag_port[way][CODE_TAG-1:0] == store_tag;
        assign probe_hits[way] = tag_port[way][CODE_TAG] && tag_port[way][CODE_TAG-1:0] == next_tag;
    end
    // A copy can submit its store on the edge that returns its source.
    // Keep a data tag read port available for its destination.
    if (FAST_FILL) begin : data_tags
        wire [INDEX_BITS-1:0] lookup = engine == E_PROBE ? next_line[INDEX_BITS-1:0] :
                                       load_addr;
        primer_dpram #(.ADDR_BITS(INDEX_BITS), .WIDTH(TAG_BITS + 1), .GOWIN_RAM(GOWIN_RAM)) tags_d (
            .clk(cpu_clk), .a_addr(lookup), .a_dout(b_tag),
            .b_we({2{b_tag_we}}), .b_addr(b_tag_addr), .b_din(b_tag_din), .b_dout()
        );
    end else begin : shared_tags
        assign b_tag = tag_port[0][TAG_BITS:0];
    end

    // ------------------------------------------------------------------
    // Lookups
    // ------------------------------------------------------------------
    // A line being replaced misses on both ports until the cycle after its
    // write, which covers a fetch lookup made on the edge of that write.
    wire fill_unsettled = fill_pending && engine != E_PROBED;
    wire a_filling = (fill_unsettled && (!SPLIT || !fill_for_data) &&
                      fetch_set == fill_index[SET_BITS-1:0]) || fetch_clash;
    wire a_hit = |hits && !a_filling;
    if (ASSOCIATIVE) begin : select_fetch
        // One block RAM per way bit. Select the word before the
        // full tags are available. A wrong selection trains the
        // table and retries without replacing a resident line.
        function automatic [14:0] key(input [LINE_BITS-1:0] line);
            key = 15'(line ^ (line >> 15));
        endfunction
        (* ram_style = "block" *) reg [1:0] hint [0:32767];
        integer k;
        initial for (k = 0; k < 32768; k = k+1) hint[k] = 0;
        reg [1:0] guess;
        always @(posedge cpu_clk) begin
            guess <= hint[key(i_addr[LINE_BITS+3:4])];
            if (code_fill || (i_req_q && a_hit))
                hint[key(code_fill ? fill_line : i_addr_q[LINE_BITS+3:4])] <=
                    code_fill ? fill_way : hit_way;
        end
        assign read_way = guess;
    end else begin : select_direct
        assign read_way = 0;
    end
    wire way_ok = !ASSOCIATIVE || hits[read_way];
    wire victim_hit = victim_valid && victim_line == i_addr_q[LINE_BITS+3:4];
    wire fill_forward = SAME_CLOCK && !fill_for_data && fill_line == i_addr_q[LINE_BITS+3:4] &&
                        (engine == E_CLAIM || engine == E_WRITE || engine == E_PROBE || engine == E_SETTLE);
    wire shadow_hit = shadow_valid && last_index == i_addr_q[INDEX_BITS+3:4];
    assign i_ready = i_req_q && ((a_hit && way_ok && (!from_a || shadow_hit)) || victim_hit || fill_forward);
    assign i_rdata = fill_forward ? fill_data[{i_addr_q[3:1], 4'b0} +: 16] :
                     victim_hit ? victim_data[{i_addr_q[3:1], 4'b0} +: 16] :
                                  (i_addr_q[1] ? i_port[31:16] : i_port[15:0]);
    wire [6:0] upper_bit = {i_addr_q[3:2], 5'b10000};
    assign i_upper = fill_forward ? fill_data[upper_bit +: 16] :
                     victim_hit ? victim_data[upper_bit +: 16] : i_port[31:16];
    wire a_miss = i_req_q && !a_hit && !a_filling && !victim_hit;

    reg load_lookup, store_hit_q;
    // On a write immediately following a data fill, use the installed
    // tag for the colliding index. The RAM output there is unspecified.
    wire after_fill = FAST_FILL && engine == E_SETTLE && fill_for_data && b_write && b_first;
    wire fill_index_match = ASSOCIATIVE && !fill_for_data ?
                            b_addr[SET_BITS+3:4] == fill_index[SET_BITS-1:0] :
                            b_addr[INDEX_BITS+3:4] == fill_index;
    wire b_filling = (fill_pending && fill_index_match && !after_fill) || code_busy;
    // A load gets one check per tag lookup. A miss issues another lookup
    // after the fill. Only a store can stall in B_CHECK and need a saved hit.
    wire tag_hit = b_tag[TAG_BITS] && b_tag[TAG_BITS-1:0] == b_addr[LINE_BITS+3:INDEX_BITS+4];
    wire store_hit = after_fill && fill_index_match ? b_line == fill_line : tag_hit;
    wire b_checking = b_pending && b_state == B_CHECK;
    wire store_accept;
    // Complete a line copy or its tail from the read-ahead register.
    // The store can look up its tag on the same edge. If a page walk
    // or the host needs the data port instead, replay that read.
    // Compare the stream buffer address at request time. A new
    // prefetch enters P_WANTED or P_FLIGHT and can't be consumed
    // immediately. A blocked request compares again on replay.
    reg stream_match;
    always @(posedge cpu_clk)
        stream_match <= ahead_line == (b_relook ? b_line : d_addr[LINE_BITS+3:4]);
    // A scalar load can also consume the buffered line on a split
    // cache. The following load keeps its own data read port.
    wire quick_scalar = SPLIT && !b_whole;
    wire quick_line = STREAM_BUFFER && FAST_FILL && !b_window && engine == E_IDLE &&
                      (quick_scalar || (b_whole && (b_copy || b_addr[3:0] == 0))) &&
                      ahead_state == P_VALID && !ahead_cancelled && stream_match;
`ifdef VERILATOR
    always @(posedge cpu_clk)
        if (!cpu_reset && STREAM_BUFFER && FAST_FILL && load_lookup && engine == E_IDLE &&
            ahead_state == P_VALID && !ahead_cancelled && stream_match != (ahead_line == b_line))
            $fatal(1, "stale stream match at %h", b_line);
`endif
    wire quick_done = quick_line && load_lookup && !tag_hit;
    // Writing the same data on a tag hit keeps the tag comparison
    // off the RAM write enable. Save a victim only for a real miss.
    assign quick_install = quick_line && load_lookup;
    // Keep the stream comparison off the data RAM addresses. The
    // duplicated tag has a free port for the next store. A new
    // load needs a fresh lookup after an aligned source or a tail.
    assign keep_source = STREAM_BUFFER && FAST_FILL && load_lookup && b_whole && !b_window &&
                         (b_copy || b_addr[3:0] == 0);
    // A different tag at the same index must wait for the
    // installation. The exact same line can be forwarded below.
    wire scalar_alias = quick_scalar && quick_install &&
                        b_addr[INDEX_BITS+3:4] == d_addr[INDEX_BITS+3:4];
    wire retry_load = collision || keep_source || data_clash || scalar_alias;
`ifdef VERILATOR
    always @(posedge cpu_clk)
        if (!cpu_reset && quick_install && tag_hit && ahead_data != b_line_data)
            $fatal(1, "inconsistent buffered line at %h", b_line);
`endif
    wire load_done = load_lookup && (tag_hit || quick_line) && !b_filling;
    assign store_done = b_checking && b_write && !b_filling && store_accept;
    assign store_commit = store_done && (b_first ? store_hit : store_hit_q);
    // On one clock the load can use the response immediately. With
    // FAST_FILL the victim was saved on the miss, so the same cycle
    // writes the line and accepts the next request. A second load from
    // this line can still use the fill data in E_SETTLE.
    wire use_ahead = DATA_PREFETCH && (fill_from_ahead || (STREAM_BUFFER && engine == E_IDLE));
    wire [127:0] load_data = use_ahead ? ahead_data : mailbox_rdata;
    wire forwarding = FAST_FILL && fill_write && fill_for_data;
    wire follow_hit = d_addr[LINE_BITS+3:4] == fill_line;
    wire forward_next = (forwarding && follow_hit) ||
                        (quick_scalar && quick_install && d_addr[LINE_BITS+3:4] == b_line);
    reg next_word;
    wire load_forward = FAST_FILL ? forwarding || next_word :
                        SAME_CLOCK && engine == E_CLAIM && fill_for_data;
    assign d_store_ready = store_done;
    // A hit on the 3 GiB configuration compares 15 tag bits.
    // Group them into five 3-bit equality tests and a sixth term
    // for validity. All other completions can work in parallel.
    if (SPLIT && TAG_BITS == 15) begin : tag_response
        (* keep = "true" *) wire [4:0] matches_tag;
        for (genvar k = 0; k < 5; k = k + 1)
            assign matches_tag[k] = b_tag[3*k +: 3] == b_addr[INDEX_BITS+4+3*k +: 3];
        (* keep = "true" *) wire live = b_tag[TAG_BITS] && load_lookup && !b_filling;
        (* keep = "true" *) wire hit_ready = live && &matches_tag;
        (* keep = "true" *) wire other_ready = load_forward || store_done ||
                                                (load_lookup && quick_line && !b_filling);
        assign d_ready = hit_ready || other_ready;
`ifdef VERILATOR
        always @(posedge cpu_clk)
            if (!cpu_reset && d_ready != (load_done || store_done || load_forward))
                $fatal(1, "cache response mismatch at %h", b_addr);
`endif
    end else begin : response_plain
        assign d_ready = load_done || store_done || load_forward;
    end
    // Keep the line through a destination page walk or a window access.
    // A window read must leave the saved data intact.
    wire bypass_load = load_forward || quick_line;
    assign window_result = bypass_load ? load_data : b_line_data;
    wire capture_copy = (load_done || load_forward) && b_whole && !b_window;
    // Only copy565.w merges a second line after an aligned first
    // read. At offset zero every lane shifts into spare, leaving
    // the second line in copy_data. Keep both across window traffic.
    always @(posedge cpu_clk)
        if (capture_copy) begin
            copy_pack <= b_copy && copy_offset == 0;
            if (!b_copy)
                copy_offset <= b_addr[3:0];
        end

    // The tail address ends one byte before the original offset.
    // A merge at the original offset brings a new head instead.
    // Save the unused bytes of both lines, so a following read can
    // continue in either direction. A window read leaves them intact.
    wire new_head = SPLIT && b_addr[3:0] == copy_offset;
    generate for (genvar lane = 0; lane < 16; lane = lane + 1) begin : save_byte
        wire [3:0] original = lane[3:0] + {copy_offset[3:2], 2'b0};
        wire reuse_byte = b_copy && ((original < copy_offset) == new_head);
        always @(posedge cpu_clk) begin
            if (capture_copy && (SPLIT || !reuse_byte))
                copy_data[8*lane +: 8] <= SPLIT && reuse_byte ?
                                           spare[8*lane +: 8] : rotated[8*lane +: 8];
            if (SPLIT && capture_copy)
                spare[8*lane +: 8] <= b_copy && !reuse_byte ?
                                       copy_data[8*lane +: 8] : rotated[8*lane +: 8];
        end
    end endgenerate
    // Select the word locally at the RAMs. Combining the full
    // line with the refill first adds a mux to all 128 bits on
    // the load-to-use path and shares its routing with the window.
    function automatic [31:0] select_word(input [127:0] line, input [3:0] at);
        select_word = LINE_TRANSFERS != 0 ? 32'(line >> {at, 3'b0}) :
                      line[{at[3:2], 5'b0} +: 32] >> {at[1:0], 3'b0};
    endfunction
    (* keep = "true" *) wire [31:0] fast_word = select_word(b_line_data, b_addr[3:0]);
    wire [31:0] fill_word = select_word(load_data, b_addr[3:0]);
    assign d_rdata = bypass_load ? fill_word : fast_word;
    // A store writes its line on the edge after the lookup. Only
    // a copy, a returning fill or separate data RAMs can
    // provide a port for a concurrent load.
    assign d_store_busy = cpu_reset || engine == E_CLAIM || (engine_owns_port && !forwarding);
    assign d_busy = cpu_reset || engine == E_CLAIM || (engine_owns_port && !forwarding) || (b_store_check && !overlap);

    // ------------------------------------------------------------------
    // DDR3 mailbox, shared by line reads and the store buffer
    // ------------------------------------------------------------------
    reg cpu_busy, request, response, mailbox_ahead, mailbox_video;
    (* async_reg = "true" *) reg [1:0] request_sync, response_sync, calibrated_sync;
    reg [LINE_BITS-1:0] mailbox_line;
    reg mailbox_write;
    reg [15:0] mailbox_bytes;
    reg [127:0] mailbox_wdata;
    wire response_seen = SAME_CLOCK ? response : response_sync[1];
    wire completed = cpu_busy && response_seen == request;
    // On the shared clock an accepted store has already handed its
    // payload to L2. Launch the next command on that same edge.
    // Reads still wait for the response and its registered data.
    wire handoff;
    wire mailbox_available = !cpu_busy || completed || handoff;
    wire calibrated = SAME_CLOCK ? app_calibrated : calibrated_sync[1];
    // On one clock, high in the clock a line read's data returns.
    wire read_returning;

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
    // The display's reads go first whenever the engine leaves the mailbox
    // free: the scanner shows a row a fixed time after asking for it, and
    // under a steady run of fills, read aheads and stores a display read
    // that waited for an idle engine missed that time. A display read
    // ahead of a store drain can show the old contents of the stored line
    // for one frame.
    wire send_video = mailbox_available && video_state == V_WANTED && calibrated && !v_hold &&
                      (engine == E_IDLE || engine == E_REQUEST || engine == E_AHEAD);
    // Drain before a line read, a store to another line, or after a bounded
    // residence time. A full line can't gather any more bytes. Send it
    // immediately on the prefetching path to overlap the next lookup.
    wire send_store = mailbox_available && store_pending && !send_video &&
                      ((DATA_PREFETCH && (&store_bytes)) || (&store_age) || engine == E_REQUEST ||
                       (DATA_PREFETCH && engine == E_AHEAD && ahead_state == P_WANTED) ||
                       (store_wanted && !same_store_line));
    // A store to another line is taken in the clock that drains the
    // pending one.
    assign store_accept = calibrated && (!store_pending || same_store_line || (mailbox_available && !send_video));
    wire send_read = mailbox_available && !store_pending && engine == E_REQUEST && calibrated &&
                     !v_hold && !send_video;
    // A data fill owns the port through E_WRITE. The synchronous
    // mailbox can start the next read as the current line enters RAM.
    // With the L2 buffer enabled, queue it to check the neighbor in E_SETTLE.
    wire [LINE_BITS-1:0] data_next = {fill_line[LINE_BITS-1:3], next_subline};
    wire plan_ahead = DATA_PREFETCH && fill_write && fill_for_data &&
                      ahead_state != P_FLIGHT && can_prefetch;
    wire launch_ahead = SAME_CLOCK && !STREAM_BUFFER && plan_ahead && mailbox_available &&
                        !store_pending && calibrated && !v_hold;
    wire try_ahead = mailbox_available && !store_pending && ahead_state == P_WANTED &&
                     (engine == E_IDLE || engine == E_AHEAD || (DATA_PREFETCH && engine == E_SETTLE)) &&
                     calibrated && !v_hold && !send_video;
    assign stream_line = ahead_line;
    // Forward the L2 word even when older stores to different
    // addresses still occupy the write buffer or mailbox. A matching
    // store on this edge cancels the result below.
    wire behind_store = STREAM_BUFFER && FAST_FILL && ahead_state == P_WANTED &&
                        (engine == E_IDLE || engine == E_AHEAD || engine == E_SETTLE) &&
                        (!store_pending || store_line_addr != ahead_line) &&
                        (!cpu_busy || (mailbox_write && mailbox_line != ahead_line));
    wire read_local = STREAM_BUFFER && (try_ahead || behind_store) && stream_hit;
    wire send_ahead = try_ahead && !read_local;
    assign stream_taken = read_local;

    // ------------------------------------------------------------------
    // Control
    // ------------------------------------------------------------------
    // The data port asks for a fill after a load misses. A request held
    // behind the engine releases the port and looks again afterwards.
    wire b_load_miss = b_checking && !b_write && !load_done;
    // A load on A can miss during E_SETTLE. Start that fill directly
    // while the instruction port waits for the prior write to settle.
    wire b_start_fill = b_load_miss && (!fill_pending ||
                          (FAST_FILL && engine == E_SETTLE && fill_for_data));
    wire a_start_fill = a_miss && !fill_pending && !b_start_fill && !quick_install;

    if (ASSOCIATIVE) begin : replacement
        // Prefer invalid ways. Three bits per set then select the
        // less recent pair of ways and the older way in that pair.
        // A concurrent fill wins over any hit updating the tree.
        (* ram_style = "distributed" *) reg pair [0:(1<<SET_BITS)-1];
        (* ram_style = "distributed" *) reg first [0:(1<<SET_BITS)-1];
        (* ram_style = "distributed" *) reg second [0:(1<<SET_BITS)-1];
        reg [1:0] victim;
        wire [SET_BITS-1:0] selected_set = code_fill ? fill_index[SET_BITS-1:0] : fetch_set;
        wire [1:0] used = code_fill ? victim : hit_way;
        always @(posedge cpu_clk) begin
            if (code_fill || (i_req_q && a_hit)) begin
                pair[selected_set] <= !used[1];
                if (used[1])
                    second[selected_set] <= !used[0];
                else
                    first[selected_set] <= !used[0];
            end
            if (a_start_fill)
                victim <= !ways_valid[0] ? 2'd0 : !ways_valid[1] ? 2'd1 :
                          !ways_valid[2] ? 2'd2 : !ways_valid[3] ? 2'd3 :
                          {pair[fetch_set], pair[fetch_set] ? second[fetch_set] : first[fetch_set]};
        end
        assign fill_way = victim;
`ifdef VERILATOR
        always @(posedge cpu_clk)
            if (!cpu_reset && i_req_q && !a_filling && !$onehot0(hits))
                $fatal(1, "duplicate instruction line %h", i_addr_q);
`endif
    end else begin : direct_index
        assign fill_way = 0;
    end
    wire ahead_match = ahead_state != P_NONE && !ahead_cancelled && ahead_line == i_addr_q[LINE_BITS+3:4];
    wire data_ahead = DATA_PREFETCH && ahead_state != P_NONE && !ahead_cancelled && ahead_line == b_line;
    // When the mailbox is idle, enqueue a miss at the end of its
    // lookup. Keep the normal arbiter for buffered lines and for a
    // concurrent store, which must drain before a fetch can read it.
    wire first_slot = FAST_FILL && mailbox_available && !store_pending && !store_wanted &&
                      !send_video && !send_ahead && calibrated && !v_hold;
    wire launch_miss = first_slot && ((b_start_fill && !data_ahead) ||
                                      (a_start_fill && !ahead_match));
    wire [LINE_BITS-1:0] miss_line = b_start_fill ? b_line : i_addr_q[LINE_BITS+3:4];
    // The incoming line is written to ahead_data on this edge and
    // consumed by E_WRITE on the next. A fetch still waits for P_VALID
    // since a concurrent store can cancel its speculative read.
    wire ahead_returning = read_local || (DATA_PREFETCH && completed && mailbox_ahead && !ahead_cancelled);
    wire quick_rev = last_valid && last_data == b_line[7:0] + 1'b1;
    // An established copy stream can request the next L2 pair too,
    // provided its physical address stays on the same page.
    wire quick_more = quick_rev ? (|b_line[7:0]) : !(&b_line[7:0]);
    wire [7:0] quick_next = b_line[7:0] + (quick_rev ? 8'hff : 8'd1);
    wire probe_hit = SPLIT ? |probe_hits :
                     b_tag[TAG_BITS] && b_tag[TAG_BITS-1:0] == next_line[LINE_BITS-1:INDEX_BITS];

    always @(posedge cpu_clk) begin
        i_req_q <= i_req;
        last_write <= store_commit || fill_write || quick_install;
        last_index <= i_addr_q[INDEX_BITS+3:4];
        last_i <= a_line[{i_addr[3:2], 5'b0} +: 32];
        shadow_valid <= !cpu_reset && !from_a && !last_write;
        from_a <= borrow;
        i_addr_q <= i_addr;
        if (cpu_reset) begin
            i_req_q <= 0;
            b_pending <= 0;
            load_lookup <= 0;
            next_word <= 0;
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
            last_valid <= 0;
            last_data <= 0;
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
            load_lookup <= d_valid ? !d_write && !retry_load : b_relook && !b_write && !retry_again;
            next_word <= d_valid && !d_write && forward_next;
            if (b_first)
                store_hit_q <= store_hit;
            // A valid request arrives only when the previous one has
            // completed. Sample the bus into an available slot without
            // routing the late translation and exception decision to
            // every address and data register's clock enable.
            if (!b_pending || d_ready) begin
                b_write <= d_write;
                b_size <= d_size;
                b_window <= d_window;
                b_copy <= LINE_TRANSFERS != 0 && d_copy && d_size == 3;
                b_addr <= d_addr;
                b_wdata <= d_wdata;
            end
            if (d_valid) begin
                b_pending <= 1;
                // A read from the returning line can use the buffered
                // data again. Replay a load on A if it would read the
                // same index that port B is updating.
                b_state <= forward_next && !d_write ? B_FILL :
                           retry_load && !d_write ? B_RELOOK : B_CHECK;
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
                    B_RELOOK: if (!retry_again) b_state <= B_CHECK;
                    B_BLOCKED: if (!fill_pending) b_state <= B_RELOOK;
                    default: begin end
                endcase
            end

            // Fill engine
            case (engine)
                E_IDLE, E_SETTLE: begin
                    engine <= E_IDLE;
                    fill_from_ahead <= 0;
                    if (quick_install) begin
                        fill_from_ahead <= quick_scalar;
                        fill_line <= b_line;
                        fill_for_data <= 1;
                        engine <= E_SETTLE;
                    end else if (b_start_fill) begin
                        // A load miss and a store can't share this port.
                        // Consume a buffered line immediately. A fetch
                        // still waits in case a concurrent store cancels it.
                        if (data_ahead && (ahead_state == P_VALID || ahead_returning)) begin
                            fill_from_ahead <= 1;
                            engine <= FAST_FILL ? E_WRITE : E_CLAIM;
                        end else begin
                            engine <= data_ahead ? E_AHEAD : first_slot ? E_WAIT : E_REQUEST;
                        end
                        fill_line <= b_line;
                        fill_for_data <= 1;
                    end else if (a_start_fill) begin
                        engine <= ahead_match ? E_AHEAD : first_slot ? E_WAIT : E_REQUEST;
                        fill_line <= i_addr_q[LINE_BITS+3:4];
                        fill_for_data <= 0;
                    end
                end
                E_REQUEST: if (send_read) engine <= E_WAIT;
                E_WAIT: begin
                    // In one clock domain response follows read_returning
                    // by a cycle. The engine has already left E_WAIT then.
                    if (SAME_CLOCK ? read_returning : completed)
                        engine <= FAST_FILL && fill_for_data ? E_WRITE : E_CLAIM;
                    else
                        engine <= E_WAIT;
                end
                // The line was requested ahead. A store to it in the
                // meantime leaves an ordinary read.
                E_AHEAD: begin
                    if (ahead_state == P_NONE) begin
                        engine <= E_REQUEST;
                    end else if (ahead_state == P_VALID || (fill_for_data && ahead_returning)) begin
                        engine <= FAST_FILL && fill_for_data ? E_WRITE : E_CLAIM;
                        fill_from_ahead <= 1;
                    end
                end
                E_CLAIM: if (b_released) engine <= E_WRITE;
                E_WRITE: begin
                    if (fill_for_data) begin
                        engine <= E_SETTLE;
                        if (!SAME_CLOCK)
                            b_state <= B_RELOOK;
                    end else begin
                        engine <= PREFETCH ? E_PROBE : E_SETTLE;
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

            // The original miss already read the victim. Saving it
            // here lets a fast data fill skip E_CLAIM. A store to the
            // victim leaves the copy stale.
            if (store_done && b_line == victim_line)
                victim_valid <= 0;
            if (!SPLIT && (FAST_FILL ? b_start_fill || quick_done : engine == E_WRITE && fill_for_data) &&
                b_tag[TAG_BITS]) begin
                victim_valid <= 1;
                victim_line <= {b_tag[TAG_BITS-1:0], FAST_FILL ? b_line[INDEX_BITS-1:0] : fill_index};
                victim_data <= b_line_data;
            end

            // Read ahead
            if (engine == E_WRITE && fill_from_ahead)
                ahead_state <= P_NONE;
            if (engine == E_PROBED && !probe_hit && ahead_state != P_FLIGHT && fill_line != {LINE_BITS{1'b1}}) begin
                ahead_state <= P_WANTED;
                ahead_line <= next_line;
            end
            // An L2 hit can arrive while the core uses the current line.
            // The KV260 fills aligned pairs of L2 lines. Stay within
            // the pair so read ahead can't cross a page or RAM's end.
            if (DATA_PREFETCH && engine == E_WRITE && fill_for_data) begin
                last_data <= fill_line[7:0];
                last_valid <= 1;
            end
            if (quick_scalar && quick_install)
                ahead_state <= P_NONE;
            if (quick_done && !a_start_fill) begin
                last_data <= b_line[7:0];
                last_valid <= 1;
                ahead_state <= quick_more ? P_WANTED : P_NONE;
                ahead_line <= {b_line[LINE_BITS-1:8], quick_next};
            end
            if (plan_ahead) begin
                ahead_state <= P_WANTED;
                ahead_line <= data_next;
            end
            if (send_ahead || launch_ahead)
                ahead_state <= P_FLIGHT;
            if (read_local) begin
                ahead_data <= stream_data;
                ahead_state <= P_VALID;
            end
            if (completed && mailbox_ahead) begin
                ahead_data <= mailbox_rdata;
                ahead_state <= ahead_cancelled ? P_NONE : P_VALID;
                ahead_cancelled <= 0;
            end
            // A read ahead launched on the store edge also sees old DDR
            // data. Keep it in flight and discard its response, just like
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
            if (send_store || send_read || send_ahead || launch_ahead || send_video || launch_miss) begin
                mailbox_line <= send_store ? store_line_addr : send_read ? fill_line :
                                launch_miss ? miss_line : launch_ahead ? data_next :
                                send_ahead ? ahead_line : v_base + {{(LINE_BITS-1){1'b0}}, video_second};
                mailbox_write <= send_store;
                mailbox_ahead <= send_ahead || launch_ahead;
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
    // The source leaves each payload stable through the opposite domain's
    // two synchronizer stages and until the receiver consumes it.
    reg waiting_for_read, wanted;
    wire request_seen = SAME_CLOCK ? request : request_sync[1];
    assign read_returning = SAME_CLOCK && waiting_for_read && app_rd_valid;

    // The IP takes rank, bank, row, and x16 column fields. The 1 Gbit chip
    // has 13 row bits. Put each 16 MiB region in its own bank and keep A13 low.
    // The three low column bits align each BL8 burst.
    wire [22:0] ddr_line = 23'(mailbox_line);
    assign app_addr = {1'b0, ddr_line[22:20], 1'b0, ddr_line[19:0], 3'b0};
    assign app_line = mailbox_line;
    assign app_cmd = mailbox_write ? 3'b000 : 3'b001;
    // On one clock a request goes out in the cycle after its toggle.
    wire issue = SAME_CLOCK ? !waiting_for_read && request_seen != response && app_calibrated : wanted;
    wire accepted = issue && app_cmd_ready && (!mailbox_write || app_wr_ready);
    assign handoff = SAME_CLOCK && APP_READY_VALID && mailbox_write && accepted;
    assign app_cmd_en = APP_READY_VALID ? issue : accepted;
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
            else if (!waiting_for_read && request_seen != response && app_calibrated)
                wanted <= 1;
            if (accepted) begin
                if (mailbox_write)
                    response <= request_seen;
                else
                    waiting_for_read <= 1;
            end
            // On the synchronous port the mailbox belongs to
            // this read until it completes. Sample data throughout
            // the wait to keep the L2 tag match off 128 enables.
            if (waiting_for_read && (SAME_CLOCK || app_rd_valid))
                mailbox_rdata <= app_rdata;
            if (waiting_for_read && app_rd_valid) begin
                response <= request_seen;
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
    end else if (ADDR_BITS == 13 && WIDTH == 16) begin : narrow
        // One 8192 x 4 block RAM per nibble. With byte enables on
        // a 16-bit array the tools can stack two 4096-deep memories
        // and put an extra multiplexer after the read port.
        for (genvar n = 0; n < 4; n = n + 1) begin : slices
            (* keep_hierarchy = "yes" *) primer_ram4 bank (
                .clk(clk), .a_addr(a_addr), .a_dout(a_dout[4*n +: 4]),
                .b_we(b_we[n/2]), .b_addr(b_addr), .b_din(b_din[4*n +: 4]),
                .b_dout(b_dout[4*n +: 4])
            );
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

module primer_ram4 (
    input wire clk,
    input wire [12:0] a_addr, b_addr,
    input wire b_we,
    input wire [3:0] b_din,
    output reg [3:0] a_dout, b_dout
);
    (* ram_style = "block" *) reg [3:0] memory [0:8191];
    integer i;
    initial for (i = 0; i < 8192; i = i + 1) memory[i] = 0;
    always @(posedge clk) begin
        a_dout <= memory[a_addr];
        b_dout <= memory[b_addr];
        if (b_we)
            memory[b_addr] <= b_din;
    end
endmodule

// The KV260 instruction cache reads one word on A and accesses
// a full line on B. Select the word inside the block RAMs before
// choosing the predicted way and the halfword for the fetch queue.
module primer_instruction_ram #(
    parameter integer SET_BITS = 13
) (
    input  wire                clk,
    input  wire [SET_BITS+1:0] fetch,
    output wire [31:0]         instruction,
    input  wire                we,
    input  wire [SET_BITS-1:0] addr,
    input  wire [127:0]        din,
    output wire [127:0]        dout
);
`ifdef SYNTHESIS
    // Keep each column in one block. Four ways use 8192 x 4 bits
    // per column instead of 32768 x 1, with the same total capacity.
    localparam integer BITS = 1 << (13-SET_BITS);
    for (genvar n = 0; n < 32; n = n + BITS) begin : columns
        xpm_memory_tdpram #(
            .MEMORY_PRIMITIVE("block"), .MEMORY_SIZE(32768), .USE_MEM_INIT(0),
            .CLOCKING_MODE("common_clock"),
            .WRITE_DATA_WIDTH_A(BITS), .READ_LATENCY_A(1), .WRITE_MODE_A("read_first"),
            .WRITE_DATA_WIDTH_B(4*BITS), .READ_LATENCY_B(1), .WRITE_MODE_B("read_first")
        ) ram (
            .sleep(1'b0), .clka(clk), .clkb(clk), .rsta(1'b0), .rstb(1'b0),
            .ena(1'b1), .enb(1'b1), .regcea(1'b1), .regceb(1'b1),
            .wea(1'b0), .addra(fetch), .dina({BITS{1'b0}}), .douta(instruction[n +: BITS]),
            .web(we), .addrb(addr),
            .dinb({din[n+96 +: BITS], din[n+64 +: BITS],
                   din[n+32 +: BITS], din[n +: BITS]}),
            .doutb({dout[n+96 +: BITS], dout[n+64 +: BITS],
                    dout[n+32 +: BITS], dout[n +: BITS]}),
            .injectsbiterra(1'b0), .injectdbiterra(1'b0), .sbiterra(), .dbiterra(),
            .injectsbiterrb(1'b0), .injectdbiterrb(1'b0), .sbiterrb(), .dbiterrb()
        );
    end
`else
    reg [127:0] line [0:(1<<SET_BITS)-1];
    reg [31:0] word_q;
    reg [127:0] line_q;
    always @(posedge clk) begin
        word_q <= line[fetch[SET_BITS+1:2]][{fetch[1:0], 5'b0} +: 32];
        line_q <= line[addr];
        if (we)
            line[addr] <= din;
    end
    assign instruction = word_q;
    assign dout = line_q;
`endif
endmodule
