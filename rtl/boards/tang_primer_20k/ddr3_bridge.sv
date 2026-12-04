// One in-flight DDR3 burst and one CPU-side write-combining buffer.
module primer_ddr3_bridge #(
    parameter integer CACHE_LINES = 0
) (
    input  wire         reset_n,
    input  wire         cpu_clk,
    input  wire         cpu_valid, cpu_fetch, cpu_peek, cpu_write,
    input  wire [24:0]  cpu_addr, cpu_peek_addr,
    input  wire [1:0]   cpu_size,
    input  wire [31:0]  cpu_wdata,
    output wire         cpu_ready, cpu_peek_ready,
    output wire [31:0]  cpu_rdata,
    output wire [15:0]  cpu_peek_data,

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
    localparam CACHE_ENABLED = CACHE_LINES > 0;
    reg cpu_busy, request, response;
    (* async_reg = "true" *) reg [1:0] request_sync, response_sync;
    (* async_reg = "true" *) reg [1:0] cpu_reset_pipe, app_reset_pipe;
    (* async_reg = "true" *) reg [1:0] calibrated_sync;
    reg [20:0] mailbox_tag;
    reg mailbox_fetch, mailbox_write, mailbox_prefetch;
    reg [15:0] mailbox_bytes;
    reg [127:0] mailbox_wdata;
    reg [127:0] mailbox_rdata;
    wire cpu_reset = cpu_reset_pipe[1], app_reset = app_reset_pipe[1];

    // Keep two DDR3 bursts in the CPU clock domain and index by address bit 4
    // so adjacent lines can coexist. Each burst holds eight instruction words.
    reg [1:0] fetch_valid;
    reg [19:0] fetch_tag [0:1];
    reg [127:0] fetch_line [0:1];
    // Hold speculative reads outside the demand cache until they are used.
    reg prefetch_valid;
    reg [20:0] prefetch_tag, last_fetch_tag;
    reg [127:0] prefetch_line;
    reg last_fetch_valid, sequential_fetch;
    reg data_valid;
    reg [20:0] data_tag;
    reg [127:0] data_line;
    reg [20:0] store_tag;
    reg [15:0] store_bytes;
    reg [127:0] store_line;
    reg [3:0] store_age;
    wire [20:0] cpu_tag = cpu_addr[24:4];
    wire [24:0] instruction_addr = cpu_peek ? cpu_peek_addr : cpu_addr;
    wire fetch_slot = instruction_addr[4];
    wire [6:0] fetch_bit = {instruction_addr[3:1], 4'b0};
    wire cache_check, cache_hit;
    wire [20:0] cached_tag;
    wire cached_fetch, cached_prefetch;
    wire [127:0] cached_data;
    wire read_busy = (cpu_busy && !mailbox_write && !mailbox_prefetch) ||
                     (cache_check && !cached_prefetch);
    wire prefetch_conflict = (cpu_busy && mailbox_prefetch && cpu_tag == mailbox_tag) ||
                             (cache_check && cached_prefetch && cpu_tag == cached_tag);
    wire demand_fetch = cpu_valid && cpu_fetch;
    wire line_hit = fetch_valid[fetch_slot] && fetch_tag[fetch_slot] == instruction_addr[24:5];
    // Request validity controls acknowledgements. Select returned data from
    // the address and access type so cancelling a fetch cannot steer the bus.
    wire fetch_data_hit = cpu_fetch && !read_busy && line_hit;
    wire prefetch_data_hit = cpu_fetch && !read_busy && prefetch_valid && prefetch_tag == cpu_tag;
    wire load_data_hit = !cpu_fetch && !cpu_write && !read_busy && data_valid && data_tag == cpu_tag;
    wire fetch_hit = cpu_valid && fetch_data_hit;
    wire prefetch_hit = cpu_valid && prefetch_data_hit;
    wire data_hit = cpu_valid && load_data_hit;
    wire completed = cpu_busy && response_sync[1] == request;
    wire app_read_complete = completed && !mailbox_write;
    wire cache_read_complete = cache_check && cache_hit;
    wire read_complete = app_read_complete || cache_read_complete;
    wire [20:0] result_tag = cache_read_complete ? cached_tag : mailbox_tag;
    wire [127:0] result_data = cache_read_complete ? cached_data : mailbox_rdata;
    wire result_fetch = cache_read_complete ? cached_fetch : mailbox_fetch;
    wire result_prefetch = cache_read_complete ? cached_prefetch : mailbox_prefetch;
    wire use_prefetch_response = demand_fetch && cpu_tag == result_tag;
    wire read_ready = read_complete && (!result_prefetch || use_prefetch_response);
    wire mailbox_available = !cache_check && (!cpu_busy || (completed && mailbox_write));
    wire store_pending = |store_bytes;
    wire same_store_line = store_tag == cpu_tag;
    wire store_request = cpu_valid && cpu_write;
    wire read_miss = cpu_valid && !cpu_write && !fetch_hit && !prefetch_hit && !data_hit;
    // Drain before a read miss, a store to another line, or after a bounded
    // residence time. Hits in other lines may proceed during a posted write.
    wire send_store = mailbox_available && store_pending &&
                      ((&store_age) || read_miss || (store_request && !same_store_line));
    wire request_read = mailbox_available && !store_pending && read_miss;
    wire [20:0] peek_tag = cpu_peek_addr[24:4];
    wire [20:0] next_tag = {peek_tag[20:4], peek_tag[3:0] + 4'd1};
    wire next_slot = next_tag[0];
    wire next_cached = fetch_valid[next_slot] && fetch_tag[next_slot] == next_tag[20:1];
    // After a sequential demand fill, start the next burst while executing
    // the first few instructions in this line. Skip the 256-byte boundary
    // to keep the speculative address increment short.
    wire request_prefetch = mailbox_available && !store_pending && calibrated_sync[1] &&
                         !cpu_valid && cpu_peek && line_hit && sequential_fetch &&
                         peek_tag == last_fetch_tag && !(&peek_tag[3:0]) &&
                         cpu_peek_addr[3:1] <= 3'd2 && !next_cached &&
                         !(prefetch_valid && prefetch_tag == next_tag);
    wire accept_store = store_request && calibrated_sync[1] && !read_busy && !prefetch_conflict &&
                        (!store_pending || same_store_line || mailbox_available);
    wire [20:0] read_tag = request_prefetch ? next_tag : cpu_tag;
    wire start_lookup = request_read || request_prefetch;
    wire send_read = CACHE_ENABLED ? cache_check && !cache_hit : start_lookup;
    wire fill_fetch = read_complete && result_fetch && (!result_prefetch || use_prefetch_response);
    wire [20:0] fill_tag = prefetch_hit ? prefetch_tag : result_tag;
    wire [127:0] fill_line = prefetch_hit ? prefetch_line : result_data;
    wire [15:0] byte_enable = (cpu_size == 0 ? 16'h0001 : cpu_size == 1 ? 16'h0003 : 16'h000f)
                              << cpu_addr[3:0];
    wire [31:0] store_word = cpu_wdata << {cpu_addr[1:0], 3'b0};
    wire [6:0] word_bit = {cpu_addr[3:2], 5'b0};
    wire [31:0] read_word = load_data_hit ? data_line[word_bit +: 32] : result_data[word_bit +: 32];
    wire [31:0] read_lanes = read_word >> {cpu_addr[1:0], 3'b0};
    wire [31:0] read_mask = cpu_size == 0 ? 32'hff : cpu_size == 1 ? 32'hffff : 32'hffffffff;

    always @(posedge cpu_clk or negedge reset_n)
        if (!reset_n) cpu_reset_pipe <= 2'b11;
        else cpu_reset_pipe <= {cpu_reset_pipe[0], 1'b0};

    always @(posedge app_clk or negedge reset_n)
        if (!reset_n) app_reset_pipe <= 2'b11;
        else app_reset_pipe <= {app_reset_pipe[0], 1'b0};

    generate if (CACHE_ENABLED) begin : shared_cache
        // This blocking cache backs both hot line buffers. A DDR3 response
        // fills a whole line and an accepted store invalidates its index.
        localparam integer INDEX_BITS = $clog2(CACHE_LINES);
        (* ram_style = "block", syn_ramstyle = "block_ram" *) reg [127:0] lines [0:CACHE_LINES-1];
        reg [20:INDEX_BITS] tags [0:CACHE_LINES-1];
        reg [CACHE_LINES-1:0] valid;
        reg checking, lookup_valid, lookup_fetch, lookup_prefetch;
        reg [20:0] lookup_tag;
        reg [20:INDEX_BITS] stored_tag;
        reg [127:0] lookup_data;
        wire [INDEX_BITS-1:0] read_index = read_tag[INDEX_BITS-1:0];
        wire [INDEX_BITS-1:0] fill_index = mailbox_tag[INDEX_BITS-1:0];
        wire [INDEX_BITS-1:0] store_index = cpu_tag[INDEX_BITS-1:0];

        assign cache_check = checking;
        assign cache_hit = lookup_valid && lookup_tag[20:INDEX_BITS] == stored_tag;
        assign cached_tag = lookup_tag;
        assign cached_fetch = lookup_fetch;
        assign cached_prefetch = lookup_prefetch;
        assign cached_data = lookup_data;

        always @(posedge cpu_clk) begin
            if (start_lookup) begin
                lookup_data <= lines[read_index];
                stored_tag <= tags[read_index];
                lookup_tag <= read_tag;
                lookup_valid <= valid[read_index];
                lookup_fetch <= cpu_fetch || request_prefetch;
                lookup_prefetch <= request_prefetch;
            end
            if (app_read_complete) begin
                lines[fill_index] <= mailbox_rdata;
                tags[fill_index] <= mailbox_tag[20:INDEX_BITS];
            end
            if (cpu_reset) begin
                checking <= 1'b0;
                valid <= 0;
            end else begin
                checking <= start_lookup;
                if (app_read_complete)
                    valid[fill_index] <= 1'b1;
                if (accept_store)
                    valid[store_index] <= 1'b0;
            end
        end
    end else begin : no_shared_cache
        assign cache_check = 1'b0;
        assign cache_hit = 1'b0;
        assign cached_tag = 0;
        assign cached_fetch = 1'b0;
        assign cached_prefetch = 1'b0;
        assign cached_data = 0;
    end endgenerate

    // The source leaves each payload stable through the opposite domain's
    // two synchronizer stages and until the receiver consumes it.
    assign cpu_ready = !cpu_reset && (read_ready || fetch_hit || prefetch_hit || data_hit || accept_store);
    // A store can invalidate the very instruction that would retire next.
    assign cpu_peek_ready = !cpu_reset && cpu_peek && line_hit &&
                            !(read_busy && (cache_check ? cached_fetch : mailbox_fetch)) &&
                            !(store_request && cpu_tag == cpu_peek_addr[24:4]);
    assign cpu_peek_data = fetch_line[fetch_slot][fetch_bit +: 16];
    assign cpu_rdata = fetch_data_hit ? {16'b0, cpu_peek_data} :
                       prefetch_data_hit ? {16'b0, prefetch_line[fetch_bit +: 16]} :
                       read_lanes & read_mask;

    always @(posedge cpu_clk) begin
        if (cpu_reset) begin
            request <= 0;
            response_sync <= 0;
            calibrated_sync <= 0;
            cpu_busy <= 0;
            fetch_valid <= 0;
            prefetch_valid <= 0;
            last_fetch_valid <= 0;
            sequential_fetch <= 0;
            data_valid <= 0;
            store_bytes <= 0;
            store_age <= 0;
        end else begin
            response_sync <= {response_sync[0], response};
            calibrated_sync <= {calibrated_sync[0], app_calibrated};
            if (completed)
                cpu_busy <= 0;
            if (demand_fetch && cpu_ready && (!last_fetch_valid || last_fetch_tag != cpu_tag)) begin
                sequential_fetch <= last_fetch_valid && cpu_tag == last_fetch_tag + 21'd1 &&
                                    cpu_addr[3:0] == 0;
                last_fetch_valid <= 1;
                last_fetch_tag <= cpu_tag;
            end
            if (fill_fetch || prefetch_hit) begin
                fetch_valid[fill_tag[0]] <= 1;
                fetch_tag[fill_tag[0]] <= fill_tag[20:1];
                fetch_line[fill_tag[0]] <= fill_line;
            end
            if (prefetch_hit || request_prefetch)
                prefetch_valid <= 0;
            if (read_complete && result_prefetch && !use_prefetch_response) begin
                prefetch_valid <= 1;
                prefetch_tag <= result_tag;
                prefetch_line <= result_data;
            end
            if (read_complete && !result_fetch) begin
                data_valid <= 1;
                data_tag <= result_tag;
                data_line <= result_data;
            end
            if (send_store || send_read) begin
                mailbox_tag <= send_store ? store_tag : CACHE_ENABLED ? cached_tag : read_tag;
                mailbox_fetch <= !send_store && (CACHE_ENABLED ? cached_fetch : cpu_fetch || request_prefetch);
                mailbox_write <= send_store;
                mailbox_prefetch <= !send_store && (CACHE_ENABLED ? cached_prefetch : request_prefetch);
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
            if (accept_store) begin
                if (!store_pending || send_store) begin
                    store_tag <= cpu_tag;
                    store_age <= 0;
                    store_bytes <= byte_enable;
                end else begin
                    store_bytes <= store_bytes | byte_enable;
                end
                // Invalidate on acceptance, including self-modifying code.
                if (fetch_tag[cpu_addr[4]] == cpu_tag[20:1])
                    fetch_valid[cpu_addr[4]] <= 0;
                if (data_tag == cpu_tag)
                    data_valid <= 0;
                if (prefetch_tag == cpu_tag)
                    prefetch_valid <= 0;
            end
        end
    end

    genvar lane;
    generate for (lane = 0; lane < 16; lane = lane + 1) begin : combine_bytes
        always @(posedge cpu_clk)
            if (!cpu_reset && accept_store && byte_enable[lane])
                store_line[lane*8 +: 8] <= store_word[(lane%4)*8 +: 8];
    end endgenerate

    reg waiting_for_read;

    // The IP takes rank, bank, row, and x16 column fields. The 1 Gbit chip
    // has 13 row bits. Put each 16 MiB half in its own bank and keep A13 low.
    // The three low column bits align each BL8 burst.
    assign app_addr = {3'b0, mailbox_tag[20], 1'b0, mailbox_tag[19:0], 3'b0};
    assign app_cmd = mailbox_write ? 3'b000 : 3'b001;
    assign app_cmd_en = !waiting_for_read && request_sync[1] != response &&
                        app_calibrated && app_cmd_ready && (!mailbox_write || app_wr_ready) && !app_reset;
    assign app_wr_en = app_cmd_en && mailbox_write;
    assign app_wdata = mailbox_wdata;
    assign app_mask = ~mailbox_bytes;

    always @(posedge app_clk) begin
        if (app_reset) begin
            request_sync <= 0;
            response <= 0;
            waiting_for_read <= 0;
        end else begin
            request_sync <= {request_sync[0], request};
            if (app_cmd_en) begin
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
