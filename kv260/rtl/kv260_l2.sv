// Second-level cache between the WikiReader cache's DDR3 application port
// and an AXI4 master on a Zynq UltraScale+ S_AXI_HP port into the PS DDR.
//
// Four ways of 64-byte lines, write-back with tree pseudo-LRU replacement.
// 4096 sets give the WikiReader 1 MiB, 8192 give Linux 2 MiB. Data lives in
// UltraRAM as 128-bit words, the size of the first-level cache's lines,
// and the tags in block RAM, one word a set. Requests are taken one at a
// time, which matches the first-level cache's single mailbox. The tags and
// all four ways are read together, so a read hit is answered in the clock
// after its request. The Linux cache can accept a full 16-byte store
// every clock, including across line boundaries. On a miss, a full 16-byte
// store goes straight to DDR in a single beat. Reads and partial stores
// allocate a line. A fill writes a dirty victim back as a four-beat
// burst, then reads four beats once every write has its response, because
// AXI orders reads and writes independently. A miss on the first line
// of an aligned 128-byte pair fetches both lines in one burst. This also
// works on the second line when reads appear to be descending. The
// extra line can replace only an invalid or clean way, and an existing
// copy takes precedence. The display's row reads and the SD DMA's writes reach
// memory through the first-level cache's port, so they see this cache's
// contents.
//
// Stores to lines wt_first up to, not including, wt_end are written
// through: each goes to memory as one AXI beat with its byte strobes, a
// cached copy of the line is updated without being marked dirty, and a
// miss doesn't allocate a line. Memory then holds every store to the range, so
// a reader of the PS DDR, such as the display controller scanning out a
// framebuffer, sees the guest's stores without the cache. A store to the
// range waits only for the address and data handshakes. Later DDR reads
// wait for every write response, as for a write-back.
//
// Guest RAM is contiguous at ram_base or, on the Linux machine, backed
// by a table of 256 KiB DMA blocks. The cache keeps its contents across a guest
// reset, which leaves the guest's memory as it was, and clears its tags on
// this clock domain's reset.
module kv260_l2 #(
    parameter integer ADDR_BITS = 49,
    // The cached range: 2^LINE_BITS lines of 16 bytes, 32 MiB by default.
    parameter integer LINE_BITS = 21,
    parameter integer SET_BITS = 12,
    // The Linux machine pipelines stores at every size.
    parameter bit PIPE_STORES = 0,
    // Accept the next command in the clock of a lookup that hits. The
    // quad cluster sends one command a clock through this. The stream
    // output is left out.
    parameter bit CHAIN = 0,
    parameter bit READ_AHEAD = 0,
    parameter bit STREAM_BUFFER = 0
) (
    input  wire                 clk, reset,
    input  wire [63:0]          ram_base,
    input  wire                 mapped, map_write,
    input  wire [13:0]          map_index,
    input  wire [17:0]          map_frame,
    input  wire [LINE_BITS-1:0] wt_first, wt_end,

    // Application port from primer_ddr3_cache. Both enables may
    // precede ready. The request stays stable until accepted.
    output wire                 app_cmd_ready, app_wr_ready,
    input  wire                 app_cmd_en, app_wr_en,
    input  wire [2:0]           app_cmd,
    input  wire [LINE_BITS-1:0] app_line,
    input  wire [127:0]         app_wdata,
    input  wire [15:0]          app_mask,
    output wire                 app_rd_valid,
    output wire [127:0]         app_rdata,
    input  wire                 stream_taken,
    input  wire [LINE_BITS-1:0] stream_line,
    output wire                 stream_hit,
    output wire [127:0]         stream_data,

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
    output reg  [ADDR_BITS-1:0] m_axi_araddr,
    output wire [7:0]           m_axi_arlen,
    output wire [2:0]           m_axi_arsize,
    output wire [1:0]           m_axi_arburst,
    output wire [3:0]           m_axi_arcache,
    output wire [2:0]           m_axi_arprot,
    output reg                  m_axi_arvalid,
    input  wire                 m_axi_arready,
    input  wire [127:0]         m_axi_rdata,
    input  wire [1:0]           m_axi_rresp,
    input  wire                 m_axi_rlast,
    input  wire                 m_axi_rvalid,
    output wire                 m_axi_rready,

    output reg  [31:0]          errors,
    output reg  [31:0]          misses, writebacks, reads, writes
);
    // Isolate both PS ready paths from the store pipeline and the
    // shared L1 port. Count AW as soon as it enters the buffer. A
    // following refill still waits for the actual B response.
    localparam PIPE_WRITE = SET_BITS > 12 || PIPE_STORES;
    reg [ADDR_BITS-1:0] awaddr;
    wire [7:0] awlen;
    wire [127:0] wdata;
    wire [15:0] wstrb;
    reg awvalid, wvalid;
    wire awready, wready, wlast;
    kv260_write_buffer #(.WIDTH(ADDR_BITS + 8), .ENABLE(PIPE_WRITE)) buffer_aw (
        .clk(clk), .reset(reset),
        .valid(awvalid), .ready(awready), .payload({awaddr, awlen}),
        .out_valid(m_axi_awvalid), .out_ready(m_axi_awready),
        .out_payload({m_axi_awaddr, m_axi_awlen})
    );
    kv260_write_buffer #(.WIDTH(145), .ENABLE(PIPE_WRITE)) buffer_w (
        .clk(clk), .reset(reset),
        .valid(wvalid), .ready(wready), .payload({wdata, wstrb, wlast}),
        .out_valid(m_axi_wvalid), .out_ready(m_axi_wready),
        .out_payload({m_axi_wdata, m_axi_wstrb, m_axi_wlast})
    );

    reg wt_send;
    reg [127:0] wt_data;
    assign awlen = wt_send ? 8'd0 : 8'd3;
    assign m_axi_awsize = 3'd4;
    assign m_axi_arsize = 3'd4;
    assign m_axi_awburst = 2'b01;
    assign m_axi_arburst = 2'b01;
    assign m_axi_awcache = 4'b0011;
    assign m_axi_arcache = 4'b0011;
    assign m_axi_awprot = 3'b010;
    assign m_axi_arprot = 3'b010;
    assign m_axi_bready = 1'b1;
    assign m_axi_rready = 1'b1;

`ifdef VERILATOR
    // Lookups that missed for a store, and misses with the line in the
    // read-ahead memory.
    reg [31:0] store_misses /* verilator public_flat_rd */ = 0;
    reg [31:0] replays /* verilator public_flat_rd */ = 0;
    // Clocks a fill waits for the replies to writes, and for a line read
    // ahead that is still on the way.
    reg [31:0] wait_writes /* verilator public_flat_rd */ = 0;
    reg [31:0] wait_ahead /* verilator public_flat_rd */ = 0;
`endif
    localparam [3:0] S_CLEAR = 0, S_IDLE = 1, S_LOOKUP = 2, S_WT_SEND = 3, S_WB_READ = 4,
                     S_WB_SEND = 5, S_FILL_ADDR = 6, S_FILL_DATA = 7, S_FILL_DONE = 8;
    reg [3:0] state;

    // Four 16-byte words per set in each way.
    localparam integer WAY_INDEX = SET_BITS + 2;
    localparam integer TAG_BITS = LINE_BITS - WAY_INDEX;
    localparam integer WAY_BITS = TAG_BITS + 2;
    localparam integer TAG_WORD = 3 + 4 * WAY_BITS;
    reg req_write;
    reg [LINE_BITS-1:0] req_line;
    reg [127:0] req_wdata;
    reg [15:0] req_strb;
    // Overlapping requests are both full stores. A partial
    // write-through keeps its request mask until W completes.
    assign wstrb = wt_send ? req_strb : 16'hffff;
    wire [SET_BITS-1:0] req_set = req_line[WAY_INDEX-1:2];
    wire [TAG_BITS-1:0] req_tag = req_line[LINE_BITS-1:WAY_INDEX];
    wire [1:0] req_word = req_line[1:0];
    reg req_wt;
    // Consecutive descending offsets predict a backward stream. Even
    // on a false prediction the two lines share a tag and a 4 KiB page.
    // AXI always sends the even set first, including on a reverse miss.
    reg backward;
    reg [7:0] preceding;
    wire pair_fill = !req_write && (!req_set[0] || backward) && ram_base[11:0] == 0;
    reg skip_half;
    // An existing line can be dirty and newer than DDR. A neighbor
    // missing in L2 can still feed the stream buffer even if installing
    // it in the ways would require writing a dirty victim back.
    reg skip_resident;

    // Alternate two 256-byte stream buffers within the current 4 KiB
    // page. Send the first read behind a demand pair and the next as
    // we replay the first half of its predecessor. AXI responses share
    // an ID, so the foreground always arrives before the speculation.
    reg [7:0] following, previous;
    reg ascending, repeated, trained;
    reg ahead_busy, ahead_bank, replay;
    reg [1:0] ahead_live [0:1];
    reg [LINE_BITS-1:5] ahead_tag [0:1];
    reg [3:0] ahead_beat;
    (* ram_style = "distributed" *) reg [127:0] ahead_data [0:31];
    wire [3:0] next_block = req_line[7:4] + (backward ? 4'hf : 4'd1);
    wire same_page = backward ? (|req_line[7:4]) : !(&req_line[7:4]);
    wire first_half = req_line[3] == backward;
    // A stream can also miss on an odd line by itself. Its even
    // neighbor may have hit, or skipped this dirty set on a pair fill.
    wire streamable = READ_AHEAD && !req_write && ram_base[11:0] == 0;
    wire predict = streamable && same_page && (replay == first_half) &&
                   (replay || (trained && (ascending || backward)));
    wire use_ahead = streamable && ahead_live[req_line[4]][req_line[3]] &&
                     req_line[LINE_BITS-1:5] == ahead_tag[req_line[4]];
    assign m_axi_arlen = ahead_busy ? 8'd15 : pair_fill ? 8'd7 : 8'd3;

    // ------------------------------------------------------------------
    // Tags: a word a set, {lru[2:0], way 3 .. way 0}, each way
    // {valid, dirty, tag}.
    // ------------------------------------------------------------------
    reg [SET_BITS-1:0] clear_set;
    reg [SET_BITS-1:0] tag_addr;
    reg tag_we;
    reg [TAG_WORD-1:0] tag_din;
    reg [TAG_WORD-1:0] other_tags;
    wire [SET_BITS-1:0] next_tag_addr;
    wire [SET_BITS-1:0] partner = {app_line[WAY_INDEX-1:3], !app_line[2]};
    (* ram_style = "block" *) reg [TAG_WORD-1:0] tag_mem [0:(1<<SET_BITS)-1];
    // With CHAIN the tags of the next command are read in the clock of a
    // lookup, while the tag word of that lookup is written. The read of
    // a command for the same set collides with that write, so the next
    // lookup takes the written word and the way matches from registers.
    wire probe_next;
    wire [SET_BITS-1:0] tag_raddr = probe_next ? app_line[WAY_INDEX-1:2] : tag_addr;
    reg tag_stale = 0, probed = 0;
    reg [3:0] next_match;
    reg [TAG_WORD-1:0] tag_raw, tag_q, tag_written;
    always @(posedge clk) begin
        if (tag_we)
            tag_mem[tag_addr] <= tag_din;
        tag_raw <= tag_mem[tag_raddr];
        // Read the tags of the other set of this aligned pair in parallel.
        other_tags <= tag_mem[next_tag_addr];
    end
    always @*
        tag_q = tag_stale ? tag_written : tag_raw;

    wire [WAY_BITS-1:0] ways [0:3];
    wire [3:0] match_way;
    genvar wi;
    generate for (wi = 0; wi < 4; wi = wi + 1) begin : way_fields
        assign ways[wi] = tag_q[WAY_BITS*wi +: WAY_BITS];
        wire [WAY_BITS-1:0] raw = tag_raw[WAY_BITS*wi +: WAY_BITS];
        assign match_way[wi] = tag_stale ? next_match[wi] :
                               raw[WAY_BITS-1] && raw[TAG_BITS-1:0] == req_tag;
        always @(posedge clk)
            next_match[wi] <= ways[wi][WAY_BITS-1] &&
                              ways[wi][TAG_BITS-1:0] == app_line[LINE_BITS-1:WAY_INDEX];
    end endgenerate

    // Tree pseudo-LRU: bit 0 points away from the pair used last, bits 1
    // and 2 away from the way used last within pairs 0-1 and 2-3.
    function automatic [2:0] touch(input [2:0] lru, input [1:0] way);
        touch = way[1] ? {way == 2'd2, lru[1], 1'b0} : {lru[2], way == 2'd0, 1'b1};
    endfunction

    reg [1:0] hit_way, victim;
    wire hit = |match_way;
    always @* begin
        victim = tag_q[TAG_WORD-3] ? (tag_q[TAG_WORD-1] ? 2'd3 : 2'd2) :
                 (tag_q[TAG_WORD-2] ? 2'd1 : 2'd0);
        // A resident tag occurs in just one way.
        hit_way = {match_way[3] || match_way[2], match_way[3] || match_way[1]};
        for (int w = 3; w >= 0; w--)
            if (!ways[w][WAY_BITS-1])
                victim = w[1:0];
    end

    // ------------------------------------------------------------------
    // Data: a memory a way, {set, word} addressing 128-bit words.
    // ------------------------------------------------------------------
    reg [1:0] fill_way;
    reg [TAG_WORD-1:0] tag_saved;
    wire victim_dirty = ways[victim][WAY_BITS-1 -: 2] == 2'b11;
    wire skip_prefetch = hit || victim_dirty;
    wire read_stream = STREAM_BUFFER && streamable && trained && (ascending || backward);
    reg bypass_fill;
    reg [TAG_BITS-1:0] victim_tag;
    reg [2:0] beat;
    reg [127:0] writeback [0:3];
    reg [WAY_INDEX-1:0] d_addr;
    reg [3:0] d_we;
    reg [15:0] d_strb;
    reg [127:0] d_din;
    wire [127:0] d_q [0:3];
    // Register the write port on the larger cache. The tag comparison
    // then ends at a flip-flop instead of driving a cascade of UltraRAMs.
    // Back-to-back fill beats use distinct words. Only a fresh command
    // on the clock after a store could read the address being updated.
    reg [WAY_INDEX-1:0] wr_addr;
    reg [3:0] wr_en;
    reg [15:0] wr_strb;
    reg [127:0] wr_data;
    always @(posedge clk) begin
        wr_addr <= d_addr;
        wr_en <= reset ? 0 : d_we;
        wr_strb <= d_strb;
        wr_data <= d_din;
    end
    wire writing_word = PIPE_WRITE && |wr_en && wr_addr == app_line[WAY_INDEX-1:0];
    wire [WAY_INDEX-1:0] peek_addr;
    wire peek;
    wire [WAY_INDEX-1:0] ram_read = peek ? peek_addr : probe_next ? app_line[WAY_INDEX-1:0] : d_addr;
    generate for (wi = 0; wi < 4; wi = wi + 1) begin : way_data
        kv260_l2_data #(.ADDR_BITS(WAY_INDEX)) data (
            .clk(clk), .addr(ram_read), .waddr(PIPE_WRITE ? wr_addr : d_addr),
            .we(PIPE_WRITE ? wr_en[wi] : d_we[wi]), .strb(PIPE_WRITE ? wr_strb : d_strb),
            .din(PIPE_WRITE ? wr_data : d_din), .dout(d_q[wi])
        );
    end endgenerate
    // Return a read miss on the requested beat. Keep the command port
    // busy until the whole burst and its replacement tags have landed.
    wire fill_valid = replay || m_axi_rvalid;
    // req_line follows the current set even on a reverse fill. An odd
    // singleton starts at beat zero but reads the upper four words.
    wire fill_last = replay ? req_line[2] && beat[1:0] == 3 : m_axi_rlast;
    wire [127:0] fill_data = replay ? ahead_data[{req_line[4:2],beat[1:0]}] : m_axi_rdata;
    wire fill_return = state == S_FILL_DATA && (beat[2] == backward) && fill_valid && beat[1:0] == req_word;
    wire next_set = state == S_FILL_DATA && fill_valid && beat == 3 && !fill_last;
    assign app_rd_valid = !req_write && ((state == S_LOOKUP && hit) || fill_return);
    // Each matching tag qualifies its own way. Avoid encoding the
    // hit and then decoding it again at all 128 output bits.
    wire [127:0] hit_data = (d_q[0] & {128{match_way[0]}}) |
                            (d_q[1] & {128{match_way[1]}}) |
                            (d_q[2] & {128{match_way[2]}}) |
                            (d_q[3] & {128{match_way[3]}});
    assign app_rdata = state == S_FILL_DATA ? fill_data : hit_data;
`ifdef VERILATOR
    always @(posedge clk)
        if (!reset && state == S_LOOKUP && hit && (!$onehot(match_way) || hit_data != d_q[hit_way]))
            $fatal(1, "inconsistent L2 hit at %h", req_line);
`endif

    // Return adjacent words without another lookup. Each demand
    // hit has a spare data RAM read during the tag check. A fill
    // supplies every word it installs, including the clean half
    // of a speculative pair. Stores invalidate at acceptance.
    if (STREAM_BUFFER && !CHAIN) begin : neighbors
        reg sibling;
        reg [1:0] sib_way;
        reg [LINE_BITS-1:0] sib_line;
        // After a hit use free UltraRAM reads for the rest of this
        // line, followed by its neighbor when both lines hit.
        wire [3:0] other_hits;
        for (genvar z = 0; z < 4; z = z + 1) begin : peek_tags
            assign other_hits[z] = other_tags[(z+1)*WAY_BITS-1] &&
                                  other_tags[z*WAY_BITS +: TAG_BITS] == req_tag;
        end
        reg [1:0] first_way, other_way;
        reg [LINE_BITS-1:0] base;
        reg [2:0] phase;
        reg available, paired;
        wire [LINE_BITS-1:0] following_word = {base[LINE_BITS-1:3], base[2:0] ^ phase};
        // After two sequential hits, use otherwise idle tag and data
        // reads for the next 128-byte group. This can only hit in L2.
        // Never displace a way or generate an AXI request on a miss.
        reg [7:0] prior_offset;
        reg [LINE_BITS-1:0] cursor;
        reg looking, descending, check_peek;
        wire [7:0] offset = stream_line[7:0];
        wire ascending_hit = offset[2:0] == 2 && prior_offset == offset - 8'd1 && !(&offset[7:3]);
        wire descending_hit = offset[2:0] == 5 && prior_offset == offset + 8'd1 && |offset[7:3];
        wire free_tags = !app_cmd_en || app_wr_en;
        assign next_tag_addr = free_tags ? cursor[WAY_INDEX-1:2] : partner;
        wire launch = !available && looking && free_tags;
        wire [LINE_BITS-1:0] peek_line = available ? following_word : cursor;
        assign peek_addr = peek_line[WAY_INDEX-1:0];
        assign peek = (available || launch) && ((state == S_IDLE && !app_cmd_en) ||
                                    (state == S_WT_SEND && !app_cmd_en) ||
                                    (state == S_LOOKUP && req_write));
        wire conflict = (tag_we && tag_addr == cursor[WAY_INDEX-1:2]) ||
                        (PIPE_WRITE && |wr_en && wr_addr == cursor[WAY_INDEX-1:0]) ||
                        (state == S_LOOKUP && req_write && req_line == cursor) ||
                        (app_cmd_en && app_wr_en && app_line == cursor);
        wire [3:0] peek_match;
        for (genvar y = 0; y < 4; y = y + 1) begin : stream_tags
            assign peek_match[y] = other_tags[(y+1)*WAY_BITS-1] &&
                                   other_tags[y*WAY_BITS +: TAG_BITS] == sib_line[LINE_BITS-1:WAY_INDEX];
        end
        wire [1:0] peek_way = {peek_match[3] || peek_match[2], peek_match[3] || peek_match[1]};
        reg [15:0] valid;
        (* ram_style = "distributed" *) reg [127:0] words [0:15];
        (* ram_style = "distributed" *) reg [LINE_BITS-1:4] tags [0:15];
        wire save_fill = state == S_FILL_DATA && fill_valid && !skip_resident && !req_write;
        wire save = save_fill || (sibling && (!check_peek || |peek_match));
        wire [LINE_BITS-1:0] line = sibling ? sib_line : {req_line[LINE_BITS-1:2], beat[1:0]};
        wire [127:0] incoming = sibling ? d_q[check_peek ? peek_way : sib_way] : fill_data;
        wire [3:0] slot = stream_line[3:0];
        assign stream_hit = valid[slot] && tags[slot] == stream_line[LINE_BITS-1:4] &&
                            !(app_wr_en && app_line[3:0] == slot);
        assign stream_data = words[slot];
        always @(posedge clk) begin
            if (reset || map_write) begin
                sibling <= 0;
                looking <= 0;
                prior_offset <= 0;
                check_peek <= 0;
                available <= 0;
                valid <= 0;
            end else begin
                sibling <= peek && !(launch && conflict);
                check_peek <= peek && launch;
                if (peek && launch) begin
                    sib_line <= cursor;
                    cursor[2:0] <= cursor[2:0] + (descending ? 3'd7 : 3'd1);
                    if (cursor[2:0] == (descending ? 3'd0 : 3'd7))
                        looking <= 0;
                end
                if (stream_taken) begin
                    prior_offset <= offset;
                    if (ascending_hit || descending_hit) begin
                        cursor <= {stream_line[LINE_BITS-1:8],
                                   offset[7:3] + (descending_hit ? 5'd31 : 5'd1),
                                   {3{descending_hit}}};
                        descending <= descending_hit;
                        looking <= 1;
                    end
                end
                if (app_cmd_en && app_cmd_ready && (!app_wr_en || |app_mask))
                    looking <= 0;
                if (state == S_LOOKUP && hit && !req_write) begin
                    sibling <= 1;
                    sib_way <= hit_way;
                    sib_line <= {req_line[LINE_BITS-1:1], !req_line[0]};
                    first_way <= hit_way;
                    other_way <= {other_hits[3] || other_hits[2], other_hits[3] || other_hits[1]};
                    base <= req_line;
                    available <= 1;
                    paired <= |other_hits;
                    phase <= 2;
                end else if (peek && available) begin
                    sib_line <= following_word;
                    sib_way <= phase[2] ? other_way : first_way;
                    phase <= phase + 3'd1;
                    if (phase == (paired ? 3'd7 : 3'd3))
                        available <= 0;
                end
                // Only a full store elsewhere can neither replace these
                // ways nor update their data. Cancel on all other requests.
                if (app_cmd_en && app_cmd_ready &&
                    (!app_wr_en || |app_mask || app_line[LINE_BITS-1:3] == base[LINE_BITS-1:3])) begin
                    available <= 0;
                    // A new store can arrive while a peek starts.
                    // Cancel that capture before it saves stale data.
                    if (peek)
                        sibling <= 0;
                end
                if (save) begin
                    tags[line[3:0]] <= line[LINE_BITS-1:4];
                    words[line[3:0]] <= incoming;
                    valid[line[3:0]] <= 1;
                end
                // Unrelated stores often share the low address bits
                // of the source in a copy. Invalidate a matching tag,
                // including a word that would be saved on this edge.
                if (app_wr_en && app_cmd_ready &&
                    (tags[app_line[3:0]][11:4] == app_line[11:4] ||
                     (save && line[11:0] == app_line[11:0])))
                    valid[app_line[3:0]] <= 0;
            end
        end
    end else begin : without_neighbors
        assign next_tag_addr = partner;
        assign peek = 0;
        assign peek_addr = 0;
        assign stream_hit = 0;
        assign stream_data = 0;
    end

    // Four consecutive 16-byte stores can share one tag lookup.
    // The first store already touched the replacement state and set
    // the dirty bit, or established that a full store misses. Reuse
    // that decision only within the line, before any other command.
    reg reusable, saved_mapped;
    reg [3:0] store_ways;
    wire app_wt = app_line >= wt_first && app_line < wt_end;
    wire wt_done = (!awvalid || awready) && (!wvalid || wready);
    wire send_free = !wt_send || wt_done;
    // An unaligned write-through region could split the dirty-bit
    // policy within a line. Keep that case on the original path.
    wire whole_lines = !(|wt_first[1:0]) && !(|wt_end[1:0]);
    wire same_store_line = app_line[LINE_BITS-1:2] == req_line[LINE_BITS-1:2];
    // In a run of full stores the first lookup writes the tag.
    // Later stores use its saved ways, freeing the tag port to
    // start a lookup of the next line while this word is written.
    reg use_ways;
    wire [3:0] write_ways = use_ways ? store_ways : match_way;
    wire lookup_hit = use_ways ? |store_ways : hit;
    wire new_store = app_cmd == 0 && !(|app_mask);
    wire pipeline = PIPE_WRITE && STREAM_BUFFER && state == S_LOOKUP &&
                    req_write && &req_strb && new_store && !map_write &&
                    whole_lines && (use_ways || same_store_line);
    wire repeat_store = PIPE_WRITE && STREAM_BUFFER && reusable &&
                        !map_write && mapped == saved_mapped && (mapped || ram_base == 0) &&
                        new_store && app_wt == req_wt && same_store_line;
    wire direct_store = req_wt || !(|store_ways);
    always @(posedge clk) begin
        if (reset)
            use_ways <= 0;
        else if (send_free)
            use_ways <= state == S_LOOKUP && app_cmd_en && app_cmd_ready && pipeline && same_store_line;
        if (reset || map_write)
            reusable <= 0;
        else if (state == S_LOOKUP) begin
            if (send_free && !use_ways) begin
                reusable <= req_write && &req_strb && (mapped || ram_base == 0);
                saved_mapped <= mapped;
                store_ways <= match_way;
            end
        end else if (app_cmd_en && app_cmd_ready)
            reusable <= repeat_store;
    end

    // The address and data RAMs are free while AXI drains one store.
    // Read the offered command even under backpressure. Only the
    // handshake below makes its tags and data visible to S_LOOKUP.
    wire can_probe = state == S_IDLE || state == S_WT_SEND || (use_ways && send_free);
    assign probe_next = CHAIN && state == S_LOOKUP && send_free;
    // A lookup that hits ends in this clock, and the next command takes
    // the lookup stage. A read behind a store of the same word waits for
    // the registered write.
    wire chain = CHAIN && state == S_LOOKUP && send_free && lookup_hit && !req_wt && !map_write &&
                 !(req_write && app_cmd != 0 && app_line[WAY_INDEX-1:0] == req_line[WAY_INDEX-1:0]);
    always @(posedge clk) begin
        probed <= probe_next;
        tag_stale <= !reset && chain && app_cmd_en && app_cmd_ready && tag_we &&
                     app_line[WAY_INDEX-1:2] == req_set;
        tag_written <= tag_din;
    end
    always @* begin
        tag_addr = state == S_CLEAR ? clear_set : can_probe ? app_line[WAY_INDEX-1:2] : req_set;
        tag_we = 0;
        tag_din = 0;
        d_addr = can_probe ? app_line[WAY_INDEX-1:0] : {req_set, req_word};
        d_we = 0;
        d_strb = req_strb;
        d_din = req_wdata;
        case (state)
            S_IDLE, S_WT_SEND: begin
                d_din = app_wdata;
                d_strb = 16'hffff;
                if (app_cmd_en && app_cmd_ready && repeat_store)
                    d_we = store_ways;
            end
            S_CLEAR: tag_we = 1;
            S_LOOKUP: begin
                d_addr = {req_set, req_word};
                if (STREAM_BUFFER && !req_write)
                    d_addr[0] = !req_line[0];
                // Write the probed set back unchanged on a miss. This
                // keeps the tag comparison off every RAM write enable.
                // The one-hot match sets or clears each tree bit directly.
                tag_we = send_free && !use_ways;
                tag_din = tag_q;
                tag_din[TAG_WORD-1] = match_way[2] || (!match_way[3] && tag_q[TAG_WORD-1]);
                tag_din[TAG_WORD-2] = match_way[0] || (!match_way[1] && tag_q[TAG_WORD-2]);
                tag_din[TAG_WORD-3] = |match_way[1:0] || (!(|match_way[3:2]) && tag_q[TAG_WORD-3]);
                // Drive each UltraRAM's enable from its own tag match.
                // Avoid a priority encoder followed by a decoder.
                if (req_write) begin
                    d_we = send_free ? write_ways : 0;
                    for (int w = 0; w < 4; w++)
                        if (!req_wt && match_way[w])
                            tag_din[WAY_BITS*w + TAG_BITS] = 1'b1;
                end
            end
            S_WB_READ: d_addr = {req_set, beat[1:0]};
            // ARVALID is registered, so the even tag is available by
            // the address handshake even when ARREADY stays high.
            S_FILL_ADDR: if (backward) tag_addr[0] = 0;
            S_FILL_DATA: begin
                d_addr = {req_set, beat[1:0]};
                // Read the neighboring tags while the first three beats
                // arrive. Keep this address until beat three is accepted:
                // backpressure must not change the second victim.
                if (pair_fill && !next_set)
                    tag_addr[0] = 1;
                d_we[fill_way] = fill_valid && !skip_half;
                d_strb = 16'hffff;
                d_din = fill_data;
            end
            // Merge a partial store after the final fill beat reaches RAM.
            S_FILL_DONE: if (req_write) d_we[fill_way] = 1;
            default: begin end
        endcase
        // Commit each half separately. Drain a speculative half without
        // writes if it would replace a resident copy or a dirty victim.
        if ((next_set || state == S_FILL_DONE) && !skip_half) begin
            tag_we = 1;
            tag_din = tag_saved;
            tag_din[TAG_WORD-1 -: 3] = touch(tag_saved[TAG_WORD-1 -: 3], fill_way);
            tag_din[WAY_BITS*fill_way +: WAY_BITS] = {1'b1, req_write, req_tag};
        end
    end

`ifdef VERILATOR
    always @(posedge clk)
        if (!reset && state == S_LOOKUP && tag_we &&
            (tag_addr != req_set || (!hit && tag_din != tag_q) ||
             (hit && tag_din[TAG_WORD-1 -: 3] != touch(tag_q[TAG_WORD-1 -: 3], hit_way))))
            $fatal(1, "L2 tag update mismatch at set %h", req_set);
`endif

    // ------------------------------------------------------------------
    // Control
    // ------------------------------------------------------------------
    // Count accepted addresses awaiting a response. Reserve the final
    // slot for an AW handshake on the same edge as the next command.
    // A late B channel must never wrap the count and let a refill pass
    // writes that haven't reached memory.
    reg [6:0] writes_out;
`ifdef VERILATOR
    always @(posedge clk)
        if (state == S_FILL_ADDR && !replay && !m_axi_arvalid) begin
            wait_ahead <= wait_ahead + 32'(ahead_busy && !(!first_half && use_ahead && ahead_bank != req_line[4]));
            wait_writes <= wait_writes + 32'(!ahead_busy && (writes_out != 0 || m_axi_bvalid));
        end
`endif
    wire space = !writes_out[6] && !(awvalid && &writes_out[5:0]);
    // A pipelined store can follow both an AW handshake and a
    // lookup that will need another AW. Reserve both slots.
    wire pipe_room = !(&writes_out[5:1]);
    assign app_cmd_ready = space && !writing_word &&
                           (state == S_IDLE || (state == S_WT_SEND && wt_done) ||
                            (pipeline && pipe_room && send_free) || chain);
    assign app_wr_ready = app_cmd_ready;
    reg [1:0] send_beat;
    assign wdata = wt_send ? wt_data : writeback[send_beat];
    assign wlast = wt_send || send_beat == 2'd3;
    wire [SET_BITS-1:0] first_set = {req_set[SET_BITS-1:1], req_set[0] && !backward};
    // A way may span multiple 256 KiB blocks. Include its upper set
    // bits in the victim block number when looking up the DMA frame.
    wire [LINE_BITS-1:0] victim_line = {victim_tag, req_set, 2'b0};
    // Read the map alongside the tags for a direct store. While gathering
    // a dirty victim, look up its block instead. S_WB_SEND gives us time
    // to switch back to the requested block before its refill.
    wire [17:0] frame;
    generate if (LINE_BITS == 28) begin : guest_map
        (* ram_style = "block" *) reg [17:0] blocks [0:16383];
        reg [17:0] q;
        wire [13:0] index = can_probe || probe_next ? app_line[27:14] :
                            state == S_WB_READ ? victim_line[27:14] : req_line[27:14];
        always @(posedge clk) begin
            if (map_write)
                blocks[map_index] <= map_frame;
            q <= blocks[index];
        end
        assign frame = q;
    end else begin : linear
        assign frame = 0;
    end endgenerate

    function automatic [63:0] ddr_address(input [LINE_BITS+3:0] offset);
        ddr_address = mapped ? {28'b0, frame, offset[17:0]} :
                               ram_base + {{(60-LINE_BITS){1'b0}}, offset};
    endfunction
    wire [63:0] fill_address = ddr_address({req_tag, first_set, 6'b0});
    wire [63:0] victim_address = ddr_address({victim_line, 4'b0});
    wire [63:0] word_address = ddr_address({req_line, 4'b0});

    // The memory uses separate banks for a replay and its successor.
    wire receive_ahead = ahead_busy && m_axi_rvalid && (state != S_FILL_DATA || replay);
    always @(posedge clk)
        if (receive_ahead)
            ahead_data[{ahead_bank, ahead_beat}] <= m_axi_rdata;

    always @(posedge clk) begin
        if (reset) begin
            state <= S_CLEAR;
            preceding <= 0;
            backward <= 0;
            following <= 0;
            ascending <= 0;
            previous <= 0;
            repeated <= 0;
            trained <= 0;
            ahead_live[0] <= 0;
            ahead_live[1] <= 0;
            ahead_busy <= 0;
            replay <= 0;
            skip_half <= 0;
            skip_resident <= 0;
            clear_set <= 0;
            awvalid <= 0;
            wvalid <= 0;
            m_axi_arvalid <= 0;
            wt_send <= 0;
            writes_out <= 0;
            errors <= 0;
            misses <= 0;
            writebacks <= 0;
            reads <= 0;
            writes <= 0;
        end else begin
            // AW and W can finish in either order, even while the
            // next full store occupies the lookup stage.
            if (wt_send) begin
                if (awready)
                    awvalid <= 0;
                if (wready)
                    wvalid <= 0;
                if (wt_done)
                    wt_send <= 0;
            end
            writes_out <= writes_out + (awvalid && awready) - m_axi_bvalid;
            if ((m_axi_bvalid && m_axi_bresp[1]) || (m_axi_rvalid && m_axi_rresp[1]))
                errors <= errors + 1'b1;

            if (STREAM_BUFFER && stream_taken) begin
                previous <= stream_line[9:2];
                repeated <= stream_line[9:2] == previous;
                preceding <= stream_line[9:2] - 1'b1;
                following <= stream_line[9:2] + 1'b1;
            end
            if (ahead_busy && m_axi_arready)
                m_axi_arvalid <= 0;
            if (receive_ahead) begin
                ahead_beat <= ahead_beat + 1'b1;
                if (m_axi_rlast)
                    ahead_busy <= 0;
            end
            // A write can hit an existing line, bypass the cache, or arrive
            // before the speculative read returns. DDR can also lag an
            // older dirty line until its eviction. Discard in all cases.
            if (state == S_LOOKUP && req_write &&
                req_line[LINE_BITS-1:5] == ahead_tag[req_line[4]])
                ahead_live[req_line[4]][req_line[3]] <= 0;
            if (state == S_WB_READ &&
                victim_line[LINE_BITS-1:5] == ahead_tag[req_line[4]])
                ahead_live[req_line[4]][req_line[3]] <= 0;
            if (receive_ahead && m_axi_rresp[1])
                ahead_live[ahead_bank] <= 0;
            if (map_write) begin
                ahead_live[0] <= 0;
                ahead_live[1] <= 0;
            end
            case (state)
                S_CLEAR: begin
                    clear_set <= clear_set + 1'b1;
                    if (&clear_set)
                        state <= S_IDLE;
                end
                S_IDLE, S_WT_SEND: begin
                    if (state == S_WT_SEND && wt_done)
                        state <= S_IDLE;
                    if (app_cmd_en && app_cmd_ready) begin
                        skip_half <= 0;
                        skip_resident <= 0;
                        req_write <= app_cmd == 3'b000;
                        backward <= app_cmd != 3'b000 && ram_base[11:0] == 0 && app_line[2] &&
                                    app_line[9:2] == preceding;
                        trained <= repeated;
                        ascending <= app_line[9:2] == following;
                        if (app_cmd != 3'b000) begin
                            previous <= app_line[9:2];
                            repeated <= app_line[9:2] == previous;
                            preceding <= app_line[9:2] - 1'b1;
                            following <= app_line[9:2] + 1'b1;
                        end
                        if (app_cmd == 3'b000)
                            writes <= writes + 1'b1;
                        else
                            reads <= reads + 1'b1;
                        req_line <= app_line;
                        req_wdata <= app_wdata;
                        req_strb <= ~app_mask;
                        req_wt <= app_cmd == 3'b000 && app_wt;
                        if (repeat_store) begin
                            // A line stays in one DMA frame. Its low
                            // word index is the only address change.
                            wt_data <= app_wdata;
                            awaddr[5:4] <= app_line[1:0];
                            awvalid <= direct_store;
                            wvalid <= direct_store;
                            wt_send <= direct_store;
                            state <= direct_store ? S_WT_SEND : S_IDLE;
                        end else
                            state <= S_LOOKUP;
                    end
                end
                S_LOOKUP: begin
                    // A previous store can be waiting on either AXI
                    // channel. Hold the request and its tag until both
                    // have finished. Only full stores can overlap.
                    if (send_free) begin
                        // Set the possible direct-store address in parallel
                        // with tag comparison. AWVALID stays low on a hit
                        // unless the framebuffer forces a write through.
                        if (req_write) begin
                            wt_data <= req_wdata;
                            awaddr <= word_address[ADDR_BITS-1:0];
                        end
                        // A full 16-byte store miss can use a single beat
                        // directly. Never bypass a dirty or resident line.
                        if (req_wt || (req_write && &req_strb && !lookup_hit)) begin
                            awvalid <= 1;
                            wvalid <= 1;
                            wt_send <= 1;
                            state <= S_WT_SEND;
                        end else if (lookup_hit) begin
                            state <= S_IDLE;
                        end else begin
                            misses <= misses + 1'b1;
`ifdef VERILATOR
                            store_misses <= store_misses + 32'(req_write);
                            replays <= replays + 32'(use_ahead);
`endif
                            fill_way <= victim;
                            tag_saved <= tag_q;
                            victim_tag <= ways[victim][TAG_BITS-1:0];
                            beat <= 0;
                            bypass_fill <= read_stream && victim_dirty;
                            skip_half <= read_stream && victim_dirty;
                            state <= victim_dirty && !read_stream ? S_WB_READ : S_FILL_ADDR;
                        end
                        if (app_cmd_en && app_cmd_ready) begin
                            req_line <= app_line;
                            req_wdata <= app_wdata;
                            req_wt <= app_wt;
                            writes <= writes + 1'b1;
                            state <= S_LOOKUP;
                            if (CHAIN) begin
                                skip_half <= 0;
                                skip_resident <= 0;
                                req_write <= app_cmd == 3'b000;
                                req_strb <= ~app_mask;
                                req_wt <= app_cmd == 3'b000 && app_wt;
                                backward <= app_cmd != 3'b000 && ram_base[11:0] == 0 && app_line[2] &&
                                            app_line[9:2] == preceding;
                                trained <= repeated;
                                ascending <= app_line[9:2] == following;
                                if (app_cmd != 3'b000) begin
                                    previous <= app_line[9:2];
                                    repeated <= app_line[9:2] == previous;
                                    preceding <= app_line[9:2] - 1'b1;
                                    following <= app_line[9:2] + 1'b1;
                                    writes <= writes;
                                    reads <= reads + 1'b1;
                                end
                            end
                        end
                    end
                end
                // The victim's words come out of the data memory a clock
                // after their addresses.
                S_WB_READ: begin
                    beat <= beat + 1'b1;
                    if (beat != 0)
                        writeback[beat[1:0] - 2'd1] <= d_q[fill_way];
                    if (beat == 4) begin
                        writebacks <= writebacks + 1'b1;
                        awaddr <= victim_address[ADDR_BITS-1:0];
                        awvalid <= 1;
                        wvalid <= 1;
                        send_beat <= 0;
                        state <= S_WB_SEND;
                    end
                end
                S_WB_SEND: begin
                    if (awvalid && awready)
                        awvalid <= 0;
                    if (wvalid && wready) begin
                        send_beat <= send_beat + 1'b1;
                        if (wlast)
                            wvalid <= 0;
                    end
                    if (!(awvalid && !awready) &&
                        !(wvalid && !(wready && wlast)))
                        state <= S_FILL_ADDR;
                end
                S_FILL_ADDR: begin
                    if (replay || (!ahead_busy && m_axi_arvalid && m_axi_arready)) begin
                        if (!ahead_busy)
                            m_axi_arvalid <= predict;
                        if (predict) begin
                            m_axi_araddr[11:6] <= {next_block, 2'b00};
                            ahead_tag[next_block[0]] <= {req_line[LINE_BITS-1:8], next_block[3:1]};
                            ahead_beat <= 0;
                            ahead_busy <= 1;
                            ahead_bank <= next_block[0];
                            ahead_live[next_block[0]] <= {2{!map_write}};
                        end
                        beat <= 0;
                        if (backward) begin
                            skip_half <= skip_prefetch;
                            skip_resident <= hit;
                            req_line[2] <= 0;
                            tag_saved <= tag_q;
                            fill_way <= victim;
                        end
                        state <= S_FILL_DATA;
                    end else if (!first_half && use_ahead &&
                                 (!ahead_busy || ahead_bank != req_line[4])) begin
                        // This half doesn't start another read. Serve it
                        // while the other bank fills or unrelated stores
                        // drain. A conflicting store cleared its live bit.
                        replay <= 1;
                    end else if (!ahead_busy && !m_axi_arvalid && !probed &&
                                 writes_out == 0 && !m_axi_bvalid) begin
                        m_axi_araddr <= fill_address[ADDR_BITS-1:0];
                        replay <= use_ahead;
                        m_axi_arvalid <= !use_ahead;
                    end
                end
                S_FILL_DATA: if (fill_valid) begin
                    beat <= beat + 1'b1;
                    if (next_set) begin
                        // For a reverse pair this is the demand half. We
                        // already wrote back its victim before the burst.
                        skip_half <= backward ? bypass_fill : skip_prefetch;
                        skip_resident <= !backward && hit;
                        req_line[2] <= 1;
                        tag_saved <= tag_q;
                        fill_way <= victim;
                    end
                    if (fill_last) begin
                        replay <= 0;
                        state <= S_FILL_DONE;
                    end
                end
                S_FILL_DONE: state <= S_IDLE;
                default: state <= S_CLEAR;
            endcase
        end
    end
endmodule

// One read and one byte-masked write per cycle. The controller doesn't
// consume the read result of a same-address write.
module kv260_l2_data #(
    parameter integer ADDR_BITS = 14
) (
    input  wire         clk,
    input  wire [ADDR_BITS-1:0] addr, waddr,
    input  wire         we,
    input  wire [15:0]  strb,
    input  wire [127:0] din,
    output reg  [127:0] dout
);
    (* ram_style = "ultra", cascade_height = 2 *)
    reg [127:0] mem [0:(1<<ADDR_BITS)-1];
    always @(posedge clk) begin
        for (int i = 0; i < 16; i++)
            if (we && strb[i])
                mem[waddr][8*i +: 8] <= din[8*i +: 8];
        dout <= mem[addr];
    end
endmodule

// A beat passes through while ready. Capture it on the first cycle
// of backpressure and stop the producer until that beat is accepted.
module kv260_write_buffer #(
    parameter integer WIDTH = 1,
    parameter bit ENABLE = 1
) (
    input  wire             clk, reset,
    input  wire             valid,
    output wire             ready,
    input  wire [WIDTH-1:0] payload,
    output wire             out_valid,
    input  wire             out_ready,
    output wire [WIDTH-1:0] out_payload
);
    if (ENABLE) begin : buffered
        reg held;
        reg [WIDTH-1:0] saved;
        assign ready = !held;
        assign out_valid = held || valid;
        assign out_payload = held ? saved : payload;
        always @(posedge clk) begin
            held <= !reset && out_valid && !out_ready;
            if (!held)
                saved <= payload;
        end
    end else begin : direct
        assign ready = out_ready;
        assign out_valid = valid;
        assign out_payload = payload;
    end
endmodule
