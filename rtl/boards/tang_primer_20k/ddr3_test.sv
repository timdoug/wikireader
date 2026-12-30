// Drive both cache ports with random requests over a few conflicting lines
// and compare every answer with a byte model of the memory.
module primer_ddr3_test #(parameter integer INDEX_BITS = 10, parameter SAME_CLOCK = 0,
                          parameter DATA_PREFETCH = 0, parameter STREAM_BUFFER = 0,
                          parameter EXTRA_READ_PORT = 0, parameter ASSOCIATIVE_FETCH = 0);
    localparam integer LINES = 32, REQUESTS = 200000;
    reg clk = 0, async_clk = 0, reset_n = 1;
    wire app_clk = SAME_CLOCK ? clk : async_clk;
    always #8 clk = !clk;
    always #5 async_clk = !async_clk;

    // At 16 KiB these addresses cover four tags over eight indexes.
    // At 32 KiB, line address bit 10 selects the upper half of the cache.
    // Both halves still see conflicting tags.
    function automatic [20:0] line_address(input [4:0] slot);
        reg [10:0] tag;
        reg [9:0] index;
        begin
            tag = slot[4:3] == 0 ? 11'h000 : slot[4:3] == 1 ? 11'h001 :
                  slot[4:3] == 2 ? 11'h400 : 11'h7ff;
            index = slot[2] ? {8'hff, slot[1:0]} : {8'h00, slot[1:0]};
            // Exercise eight different tags in each of four sets.
            // Bit 20 aliases in the data cache. It also folds into
            // bit 5 in the instruction way predictor.
            line_address = ASSOCIATIVE_FETCH ?
                           {slot[4], 7'b0, slot[3:2], 5'b0, slot[1], 4'b0, slot[0]} : {tag, index};
        end
    endfunction
    function automatic integer line_slot(input [20:0] address);
        integer tag, index;
        begin
            tag = address[20:10] == 11'h000 ? 0 : address[20:10] == 11'h001 ? 1 :
                  address[20:10] == 11'h400 ? 2 : address[20:10] == 11'h7ff ? 3 : -1;
            index = address[9:2] == 8'h00 ? address[1:0] :
                    address[9:2] == 8'hff ? 4 + address[1:0] : -1;
            if (ASSOCIATIVE_FETCH)
                line_slot = (|address[19:13] || |address[10:6] || |address[4:1]) ? -1 :
                            {27'b0, address[20], address[12:11], address[5], address[0]};
            else
                line_slot = tag < 0 || index < 0 ? -1 : tag * 8 + index;
        end
    endfunction

    reg [7:0] model [0:LINES*16-1];
    reg [127:0] ddr [0:LINES-1];
    integer i;

    reg i_req = 0, d_req = 0, d_write = 0, d_copy = 0;
    reg [24:0] i_addr = 0, d_addr = 0;
    reg [1:0] d_size = 0;
    reg [31:0] d_wdata = 0;
    wire i_ready, d_busy, d_store_busy, d_ready, d_store_ready;
    wire [15:0] i_rdata, i_upper;
    wire [31:0] d_rdata;
    reg d_pending = 0;
    wire d_valid = d_req && !(d_write ? d_store_busy : d_busy) && (!d_pending || d_ready);
    reg v_req = 0;
    reg [20:0] v_line = 0;
    wire [20:0] v_base;
    wire [1:0] v_valid;
    // The row buffer's eight words, lowest first.
    wire [255:0] v_data;
    genvar row_word;
    generate for (row_word = 0; row_word < 8; row_word = row_word + 1) begin : row_words
        assign v_data[32*row_word +: 32] = dut.v_store[row_word];
    end endgenerate

    reg calibrated = 0, rd_valid = 0;
    integer tick = 0, writes = 0, reads = 0, read_delay = 0;
    wire cmd_ready = tick % 4 != 1;
    wire wr_ready = tick % 5 != 2;
    wire cmd_en, wr_en;
    wire [2:0] cmd;
    wire [27:0] app_addr;
    wire [127:0] app_wdata;
    wire [15:0] app_mask;
    reg [127:0] app_rdata;
    wire [20:0] app_line = {app_addr[24], app_addr[22:3]};
    wire [20:0] raw_line;
    integer app_slot;
    wire accepted = cmd_en && cmd_ready && (!wr_en || wr_ready);
    reg stalled = 0;
    reg [31:0] held_cmd;
    reg [143:0] held_write;
    integer waits = 0, adjacent = 0;
    reg accepted_store = 0;
    always @(posedge app_clk) begin
        if (accepted_store && accepted)
            adjacent <= adjacent + 1;
        accepted_store <= accepted && wr_en;
        if (stalled && (!cmd_en || {cmd, app_addr, wr_en} !== held_cmd ||
                        (wr_en && {app_wdata, app_mask} !== held_write)))
            $fatal(1, "Request changed while waiting for the L2");
        if (cmd_en && !accepted) begin
            if (!STREAM_BUFFER)
                $fatal(1, "DDR3 strobe before ready");
            waits <= waits + 1;
        end
        stalled <= cmd_en && !accepted;
        held_cmd <= {cmd, app_addr, wr_en};
        held_write <= {app_wdata, app_mask};
    end

    // Simulate a hit on a varying subset of the lines. A write takes
    // effect on the accepted command edge, and the L2 excludes its
    // slot from stream hits on that edge.
    wire [20:0] stream_line;
    wire stream_taken;
    wire signed [31:0] stream_slot = line_slot(stream_line);
    wire stream_hit = STREAM_BUFFER && stream_slot >= 0 && tick % 5 != 2 &&
                      !(wr_en && app_line[3:0] == stream_line[3:0]);
    wire [127:0] stream_data = stream_hit ? ddr[stream_slot] : 128'bx;
    integer neighbors = 0, behind = 0, quick = 0, installs = 0;
    always @(posedge clk) begin
        if (stream_taken) begin
            neighbors <= neighbors + 1;
            if (dut.store_pending || (dut.cpu_busy && dut.mailbox_write))
                behind <= behind + 1;
        end
        if (dut.quick_done) quick <= quick + 1;
        if (dut.quick_install) installs <= installs + 1;
    end

    primer_ddr3_cache #(.INDEX_BITS(INDEX_BITS), .SAME_CLOCK(SAME_CLOCK), .DATA_PREFETCH(DATA_PREFETCH),
                        .STREAM_BUFFER(STREAM_BUFFER), .APP_READY_VALID(STREAM_BUFFER),
                        .EXTRA_READ_PORT(EXTRA_READ_PORT), .ASSOCIATIVE_FETCH(ASSOCIATIVE_FETCH)) dut (
        .reset_n(reset_n), .cpu_clk(clk),
        .i_req(i_req), .i_addr(i_addr), .i_ready(i_ready), .i_rdata(i_rdata), .i_upper(i_upper),
        .d_window(1'b0), .window_data(128'b0), .window_lanes(16'b0), .window_result(),
        .d_copy(d_copy), .d_store_ready(d_store_ready),
        .d_valid(d_valid), .d_write(d_write), .d_addr(d_addr), .d_size(d_size),
        .d_wdata(d_wdata), .d_busy(d_busy), .d_store_busy(d_store_busy), .d_ready(d_ready), .d_rdata(d_rdata),
        .v_req(v_req), .v_line(v_line), .v_base(v_base), .v_valid(v_valid), .v_index(3'b0), .v_word(),
        .stream_line(stream_line), .stream_hit(stream_hit), .stream_data(stream_data), .stream_taken(stream_taken),
        .app_clk(app_clk), .app_calibrated(calibrated),
        .app_cmd_ready(cmd_ready), .app_wr_ready(wr_ready), .app_cmd_en(cmd_en),
        .app_wr_en(wr_en), .app_cmd(cmd), .app_addr(app_addr), .app_line(raw_line), .app_wdata(app_wdata),
        .app_mask(app_mask), .app_rd_valid(rd_valid), .app_rdata(app_rdata)
    );

    always @(posedge app_clk) begin
        tick <= tick + 1;
        rd_valid <= read_delay == 1;
        if (read_delay != 0)
            read_delay <= read_delay - 1;
        if (accepted) begin
            app_slot = line_slot(app_line);
            // Reads ahead of the fetch port reach lines outside the model.
            if (!calibrated || !cmd_ready || raw_line !== app_line || (app_slot < 0 && cmd != 3'b001) ||
                app_addr[27:25] != 0 || app_addr[23] || app_addr[2:0] != 0)
                $fatal(1, "Incorrect DDR3 command address or timing at %h", app_addr);
            case (cmd)
                3'b000: begin
                    if (!wr_en || !wr_ready)
                        $fatal(1, "DDR3 write command without data handshake");
                    for (i = 0; i < 16; i = i + 1)
                        if (!app_mask[i])
                            ddr[app_slot][8*i +: 8] <= app_wdata[8*i +: 8];
                    writes <= writes + 1;
                end
                3'b001: begin
                    if (read_delay != 0 || wr_en)
                        $fatal(1, "DDR3 read overlapped a pending transfer");
                    app_rdata <= app_slot < 0 ? {9'h1a5, 2'd3, app_line, 9'h1a5, 2'd2, app_line, 9'h1a5, 2'd1, app_line, 9'h1a5, 2'd0, app_line} : ddr[app_slot];
                    read_delay <= 3 + tick % 5;
                    reads <= reads + 1;
                end
                default: $fatal(1, "Unexpected DDR3 command %x", cmd);
            endcase
        end
    end

    function automatic integer model_index(input [24:0] address);
        model_index = line_slot(address[24:4]) * 16 + address[3:0];
    endfunction

    // Fetch port. A halfword read on the edge that commits a store to its
    // word may show either value and is skipped.
    reg f_pending = 0;
    reg [24:0] f_addr, stored_addr = 0;
    reg stored_line = 0;
    reg [1:0] stored_last = 0;    // The last word of the store in the line.
    integer stored_cycle = -10, f_cycle = 0, cycle = 0, fetches = 0, loads = 0, stores = 0, done = 0;
    integer concurrent = 0, conflicts = 0;
    reg [15:0] f_expected, f_upper;

    // Data port
    reg p_write, p_copy, have_line = 0;
    reg [127:0] saved_line, source_head, source_tail;
    reg merged = 0;
    reg [15:0] repeated_offsets = 0, reverse_offsets = 0;
    reg [3:0] saved_offset;
    reg [15:0] copied_offsets = 0;
    integer copied = 0, packed_lines = 0;
    reg [24:0] p_addr;
    reg [1:0] p_size;
    reg [31:0] expected, mask, p_wdata;
    wire pack_merge = p_copy && saved_offset == 0;
    wire reverse_merge = p_copy && !pack_merge && p_addr[3:0] == saved_offset;

    function automatic [15:0] rgb565(input [31:0] rgb);
        rgb565 = ((rgb >> 8) & 16'hf800) | ((rgb >> 5) & 16'h07e0) | ((rgb >> 3) & 31);
    endfunction
    // Icarus advances the seed argument. Verilator would restart
    // the sequence on every call, so seed that simulator once
    // with +verilator+seed+N and let it advance its own state.
    integer seed = 1;
    function automatic [31:0] random_word();
`ifdef VERILATOR
        random_word = $urandom;
`else
        random_word = $urandom(seed);
`endif
    endfunction
    reg prefetch_test;

    task automatic next_data;
        reg [4:0] slot;
        reg [3:0] offset;
        begin
            d_req = random_word() % 4 != 0;
            d_write = random_word() % 3 == 0;
            d_size = random_word() % 4;
            d_copy = d_write && d_size == 3 && random_word() % 2 &&
                     (have_line || (d_pending && !p_write && p_size == 3));
            slot = random_word();
            offset = random_word();
            // A halfword or word can have any address inside a line.
            if (d_size == 1 && (offset == 15 || random_word() % 2)) offset[0] = 0;
            if (d_size == 2 && (offset > 12 || random_word() % 2)) offset[1:0] = 0;
            if (d_size == 3 && d_write) offset = 0;
            // Model a split source by requesting the last byte next.
            // Choose its physical line independently of the first.
            // After an aligned input, also exercise copy565.w on the
            // split cache. A second aligned read supplies pixels 4-7.
            if (d_pending && !p_write && p_size == 3 && !p_copy &&
                (|p_addr[3:0] || (EXTRA_READ_PORT && SAME_CLOCK && DATA_PREFETCH && random_word() % 2))) begin
                d_req = 1;
                d_write = 0;
                d_size = 3;
                d_copy = 1;
                offset = |p_addr[3:0] ? p_addr[3:0] - 1'b1 : 0;
            end
            // Continue in either direction and sometimes reverse
            // again. Alternate runs with stores of the result.
            if (EXTRA_READ_PORT && d_pending && !p_write && p_size == 3 && p_copy) begin
                d_req = 1;
                d_write = pack_merge || random_word() % 2 == 0;
                d_size = 3;
                d_copy = 1;
                offset = d_write ? 0 : (random_word() % 2 ?
                                         saved_offset : saved_offset - 1'b1);
            end
            // Request the adjacent line often enough to exercise
            // direct copy completions and their following stores.
            if (STREAM_BUFFER && d_pending && !p_write && p_size == 3 &&
                !p_copy && !(&p_addr[5:4]) && d_copy && !d_write)
                slot = line_slot(p_addr[24:4]) + 1;
            d_addr = {line_address(slot), offset};
            d_wdata = random_word();
        end
    endtask
    task automatic next_fetch;
        reg [4:0] slot;
        reg [3:0] offset;
        begin
            i_req = random_word() % 5 != 0;
            // Stay on a line for a while, the way sequential code does.
            if (random_word() % 4 == 0) begin
                slot = random_word();
                offset = random_word();
                i_addr = {line_address(slot), offset[3:1], 1'b0};
            end else begin
                i_addr[3:1] = i_addr[3:1] + 1'b1;
            end
        end
    endtask

    always @(posedge clk) if (reset_n && cycle > 4) begin
        cycle <= cycle + 1;
        if (f_pending && i_ready) begin
            f_expected = {model[model_index(f_addr) + 1], model[model_index(f_addr)]};
            f_upper = {model[model_index(f_addr | 25'd3)], model[model_index(f_addr | 25'd2)]};
            if (!(f_cycle == stored_cycle && stored_addr[24:4] == f_addr[24:4] &&
                  (stored_line || stored_addr[3:2] == f_addr[3:2] || stored_last == f_addr[3:2])) &&
                {i_upper, i_rdata} !== {f_upper, f_expected})
                $fatal(1, "Fetch at %h: got %h/%h, expected %h/%h (cycle %0d)",
                       f_addr, i_upper, i_rdata, f_upper, f_expected, cycle);
            fetches <= fetches + 1;
        end
        f_pending <= i_req;
        f_addr <= i_addr;
        f_cycle <= cycle;

        if (d_store_ready !== (d_ready && p_write))
            $fatal(1, "Store completion mismatch at %h", p_addr);
        if (d_ready) begin
            if (!d_pending)
                $fatal(1, "Data response without a request");
            if (!p_write) begin
                // Split reads only consume the saved bytes. A returned
                // word at the line end could straddle the model array.
                if (p_size != 3 || (!p_copy && p_addr[3:0] == 0)) begin
                    expected = {model[model_index(p_addr) + (p_size >= 2 ? 3 : 0)],
                                model[model_index(p_addr) + (p_size >= 2 ? 2 : 0)],
                                model[model_index(p_addr) + (p_size != 0 ? 1 : 0)],
                                model[model_index(p_addr)]};
                    mask = p_size == 0 ? 32'hff : p_size == 1 ? 32'hffff : 32'hffffffff;
                    if ((d_rdata & mask) !== (expected & mask))
                        $fatal(1, "Loaded %h at %h size %0d, expected %h (cycle %0d)",
                               d_rdata, p_addr, p_size, expected, cycle);
                end
                if (p_size == 3) begin
                    merged <= p_copy;
                    // Model the two complete source lines separately.
                    for (i = 0; i < 16; i = i + 1) begin
                        if (reverse_merge)
                            source_tail[8*i +: 8] <= source_head[8*i +: 8];
                        else
                            source_tail[8*i +: 8] <= model[model_index({p_addr[24:4], 4'b0}) + i];
                        if (!p_copy || reverse_merge)
                            source_head[8*i +: 8] <= model[model_index({p_addr[24:4], 4'b0}) + i];
                        else
                            source_head[8*i +: 8] <= source_tail[8*i +: 8];
                    end
                    if (!p_copy) begin
                        saved_offset <= p_addr[3:0];
                        for (i = 0; i < 16; i = i + 1)
                            if (i + p_addr[3:0] < 16)
                                saved_line[8*i +: 8] <= model[model_index(p_addr) + i];
                    end else if (pack_merge) begin
                        packed_lines <= packed_lines + 1;
                        for (i = 0; i < 4; i = i + 1) begin
                            saved_line[16*i +: 16] <= rgb565(source_head[32*i +: 32]);
                            saved_line[64+16*i +: 16] <= rgb565({model[model_index(p_addr) + 4*i + 3],
                                                               model[model_index(p_addr) + 4*i + 2],
                                                               model[model_index(p_addr) + 4*i + 1],
                                                               model[model_index(p_addr) + 4*i]});
                        end
                    end else if (reverse_merge) begin
                        reverse_offsets[saved_offset] <= 1;
                        for (i = 0; i < 16; i = i + 1)
                            if (i + saved_offset < 16)
                                saved_line[8*i +: 8] <= model[model_index(p_addr) + i];
                            else
                                saved_line[8*i +: 8] <= source_head[8*(i + saved_offset - 16) +: 8];
                    end else begin
                        if (merged)
                            repeated_offsets[saved_offset] <= 1;
                        for (i = 0; i < 16; i = i + 1)
                            if (i + saved_offset >= 16)
                                saved_line[8*i +: 8] <= model[model_index(p_addr) + i - 15];
                            else
                                saved_line[8*i +: 8] <= source_tail[8*(i + saved_offset) +: 8];
                    end
                    have_line <= p_copy || p_addr[3:0] == 0;
                end
                loads <= loads + 1;
            end else begin
                for (i = 0; i < (p_size == 3 ? 16 : 1 << p_size); i = i + 1)
                    model[model_index(p_addr) + i] <= p_copy ? saved_line[8*i +: 8] : p_wdata[8*(i%4) +: 8];
                if (p_copy) begin
                    copied <= copied + 1;
                    copied_offsets[saved_offset] <= 1;
                end
                stored_line <= p_size == 3;
                stored_addr <= p_addr;
                stored_last <= 2'((p_addr[3:0] + (4'd1 << p_size) - 4'd1) >> 2);
                stored_cycle <= cycle;
                stores <= stores + 1;
            end
            d_pending <= 0;
            done <= done + 1;
        end
        if (d_valid) begin
            if (!d_write && dut.b_store_check && !dut.b_copy) begin
                if (dut.collision)
                    conflicts <= conflicts + 1;
                else
                    concurrent <= concurrent + 1;
            end
            d_pending <= 1;
            p_write <= d_write;
            p_copy <= d_copy;
            p_addr <= d_addr;
            p_size <= d_size;
            p_wdata <= d_wdata;
        end
    end else begin
        cycle <= cycle + 1;
    end

    // Display rows. Most requests name lines outside the model, which the
    // memory answers with a pattern of the line number, so the two lines
    // can be checked whatever the stores do. The rest land on the lines the
    // other ports use.
    integer rows = 0, row_wait = 0, row_clocks = 0, row_worst = 0;
    reg row_checked = 1, row_outside = 0;
    function automatic [127:0] pattern(input [20:0] line);
        pattern = {9'h1a5, 2'd3, line, 9'h1a5, 2'd2, line, 9'h1a5, 2'd1, line, 9'h1a5, 2'd0, line};
    endfunction
    always @(posedge clk) if (reset_n && calibrated && !prefetch_test) begin
        v_req <= 0;
        if (row_wait != 0)
            row_wait <= row_wait - 1;
        if (!row_checked)
            row_clocks <= row_clocks + 1;
        if (v_req) begin
            row_checked <= 0;
            row_clocks <= 0;
        end else if (!row_checked && v_valid == 2'b11) begin
            if (row_clocks > row_worst)
                row_worst <= row_clocks;
            if (row_outside && (v_data[127:0] !== pattern(v_base) ||
                                v_data[255:128] !== pattern(v_base + 21'd1)))
                $fatal(1, "Display row at line %h holds %h", v_base, v_data);
            row_checked <= 1;
            rows <= rows + 1;
        end
        // Some requests arrive before the last row is in.
        if (row_wait == 0 && !v_req) begin
            if (random_word() % 4 != 0) begin
                row_outside <= 1;
                v_line <= {11'h155, 2'b0, 8'(random_word())};
            end else begin
                row_outside <= 0;
                v_line <= line_address(5'(random_word()));
            end
            v_req <= 1;
            row_wait <= 20 + random_word() % 400;
        end
    end


    reg d_pending_accept = 0;
    always @(posedge clk) d_pending_accept <= d_valid;
    // Present the next requests after the edge that sampled the last ones.
    always @(negedge clk) if (!prefetch_test) begin
        if (reset_n && done < REQUESTS) begin
            if (!d_req || d_pending_accept)
                next_data();
            next_fetch();
        end else begin
            d_req = 0;
            i_req = 0;
        end
    end

    // Fetch line zero and time a store to line one so it enters the write
    // buffer just as the next-line read leaves for DDR. After both finish,
    // a fetch miss on line one must return the new word.
    task automatic check_prefetch_store;
        begin
            wait (!d_store_busy);
            @(negedge clk);
            i_req = 1;
            wait (dut.engine == dut.E_PROBED);
            @(negedge clk);
            i_req = 0;
            d_req = 1;
            d_write = 1;
            d_addr = 25'd16;
            d_size = 2;
            d_wdata = ~ddr[1][31:0];
            @(negedge clk);
            d_req = 0;
            if (!(dut.send_ahead && dut.store_done && dut.ahead_line == dut.b_line))
                $fatal(1, "Store missed the read-ahead launch");
            @(negedge clk);
            wait (!dut.cpu_busy && !dut.store_pending);
            @(negedge clk);
            i_addr = d_addr;
            i_req = 1;
            do @(posedge clk); while (!(f_pending && i_ready));
            @(negedge clk);
            $display("Fetch after simultaneous store and read ahead matched");
            $finish;
        end
    endtask

    // The byte model above checks the answers. Also require a hit
    // on the first lookup when the line should still be resident.
    task automatic split_fetch(input [24:0] address, input hit);
        @(negedge clk);
        i_req = 1;
        i_addr = address;
        @(posedge clk);
        @(posedge clk);
        if (hit && !i_ready)
            $fatal(1, "Code at %h was displaced", address);
        while (!i_ready) @(posedge clk);
        @(negedge clk);
        i_req = 0;
        wait (dut.engine == dut.E_IDLE);
    endtask

    task automatic retry_fetch(input [24:0] address);
        @(negedge clk);
        i_req = 1;
        i_addr = address;
        @(posedge clk);
        @(posedge clk);
        if (i_ready)
            $fatal(1, "Expected a way prediction miss at %h", address);
        repeat (2) begin
            if (dut.a_start_fill)
                $fatal(1, "Wrong way caused a refill at %h", address);
            @(posedge clk);
        end
        if (!i_ready)
            $fatal(1, "Failed to retrain the instruction way at %h", address);
        @(negedge clk);
        i_req = 0;
    endtask

    task automatic split_access(input [24:0] address, input writing, input hit);
        @(negedge clk);
        d_req = 1;
        d_write = writing;
        d_addr = address;
        d_size = writing ? 0 : 2;
        d_wdata = ~model[model_index(address)];
        do @(posedge clk); while (!d_valid);
        @(negedge clk);
        d_req = 0;
        @(posedge clk);
        if (hit && !d_ready)
            $fatal(1, "Data at %h was displaced", address);
        while (!d_ready) @(posedge clk);
        repeat (3) @(posedge clk);
    endtask

    task automatic check_split;
        reg [24:0] code, data;
        code = {line_address(0), 4'b0};
        data = {line_address(16), 4'b0};
        wait (!d_store_busy);
        // Keep unrelated code and data with the same index.
        // Update just the code, just the data, then both arrays.
        split_fetch(code, 0);
        split_access(data, 0, 0);
        split_fetch(code, 1);
        split_access(code + 2, 1, 0);
        split_fetch(code, 1);
        split_access(data, 0, 1);
        split_access(data + 1, 1, 0);
        split_access(data, 0, 1);
        split_fetch(code, 1);
        split_access(code, 0, 0);
        split_access(code + 3, 1, 0);
        split_fetch(code, 1);
        split_access(code, 0, 1);
        // Keep the data port busy while replacing individual bytes
        // of resident code. A read/modify/write must retain every
        // earlier byte, including writes to the same instruction.
        @(negedge clk);
        d_req = 1;
        d_write = 1;
        d_size = 0;
        for (integer n = 0; n < 16; n = n + 1) begin
            d_addr = code + n[3:0];
            d_wdata = 32'h70 + n;
            do @(posedge clk); while (!d_valid);
            @(negedge clk);
        end
        d_req = 0;
        do @(posedge clk); while (!d_ready);
        repeat (3) @(posedge clk);
        for (integer n = 0; n < 16; n = n + 2)
            split_fetch(code + n[3:0], 1);
        for (integer n = 0; n < 16; n = n + 4)
            split_access(code + n[3:0], 0, 1);
        if (ASSOCIATIVE_FETCH) begin
            // Data occupies way 1. Slot 2 uses way 0 of another
            // set but shares its predictor entry with data.
            split_fetch(data, 0);
            split_fetch({line_address(2), 4'b0}, 0);
            retry_fetch(data);
            retry_fetch({line_address(2), 4'b0});
            retry_fetch(data);
            // Fill all four ways and write to each through the data
            // port. Check the modified and untouched bytes on hits.
            split_fetch({line_address(4), 4'b0}, 0);
            split_fetch({line_address(8), 4'b0}, 0);
            split_access(code + 3, 1, 0);
            split_access(data + 1, 1, 0);
            split_access({line_address(4), 4'd6}, 1, 0);
            split_access({line_address(8), 4'd15}, 1, 0);
            for (integer n = 0; n < 16; n = n + 2) begin
                split_fetch(code + n[3:0], 1);
                split_fetch(data + n[3:0], 1);
                split_fetch({line_address(4), n[3:0]}, 1);
                split_fetch({line_address(8), n[3:0]}, 1);
            end
            // Force a replacement and check both the new line and
            // the way we used last.
            split_fetch({line_address(24), 4'b0}, 0);
            split_fetch({line_address(8), 4'd14}, 1);
            split_access({line_address(24), 4'd2}, 1, 0);
            split_fetch({line_address(24), 4'd2}, 1);
        end
        $display("Independent code and data tags and stores to either or both matched");
        $finish;
    endtask

    task automatic data_word(input [24:0] address, input writing, input prefetched);
        begin
            @(negedge clk);
            d_req = 1;
            d_write = writing;
            d_addr = address;
            d_size = 2;
            d_wdata = ~ddr[2][31:0];
            do @(posedge clk); while (!d_valid);
            @(negedge clk);
            d_req = 0;
            // The first cold load has the mailbox to itself. Its tag
            // lookup should enqueue the request on this next edge.
            if (!writing && reads == 0) begin
                @(posedge clk);
                if (!dut.launch_miss || dut.miss_line !== address[24:4])
                    $fatal(1, "Cold load at %h waited an extra cycle", address);
            end
            do @(posedge clk); while (!d_ready);
            if (!writing && dut.fill_from_ahead != prefetched)
                $fatal(1, "Unexpected data prefetch status at %h", address);
            if (writing && dut.ahead_state != dut.P_FLIGHT)
                $fatal(1, "Store missed the in-flight read ahead");
        end
    endtask

    // Present the second load before the first completes. The byte model
    // checks both answers. A resident line at another index can
    // use the fetch port. A request for a different tag at the same
    // index must read the RAM again after the fill.
    task automatic fill_pair(input [24:0] first, input [24:0] second, input immediate_reply);
        begin
            @(negedge clk);
            d_req = 1;
            d_addr = first;
            d_size = 2;
            d_write = 0;
            do @(posedge clk); while (!d_valid);
            @(negedge clk);
            d_addr = second;
            d_size = 0;
            do @(posedge clk); while (!d_ready);
            if (!dut.fill_write || !d_valid || d_store_busy)
                $fatal(1, "Expected load acceptance during fill at %h", first);
            @(negedge clk);
            d_req = 0;
            @(posedge clk);
            if (d_ready !== immediate_reply)
                $fatal(1, "Unexpected forwarding for %h after %h", second, first);
            while (!d_ready) @(posedge clk);
        end
    endtask

    // Write a hot line, the newly filled line itself, or a different
    // tag at its index. Check the two addresses against the byte model.
    task automatic fill_store(input [4:0] src, input [4:0] dst, input hit);
        begin
            @(negedge clk);
            d_req = 1;
            d_addr = {line_address(src), 4'd0};
            d_size = 3;
            d_write = 0;
            d_copy = 0;
            do @(posedge clk); while (!d_valid);
            @(negedge clk);
            d_addr = {line_address(dst), 4'd0};
            d_write = 1;
            d_copy = src != dst;
            if (!d_copy) begin
                d_size = 2;
                d_wdata = ~ddr[src][31:0];
            end
            do @(posedge clk); while (!d_ready);
            if (!dut.fill_write || !d_valid)
                $fatal(1, "Missed store on data fill from %d to %d", src, dst);
            @(negedge clk);
            d_req = 0;
            d_write = 0;
            d_copy = 0;
            @(posedge clk);
            if (!d_store_ready || dut.store_commit !== hit)
                $fatal(1, "Wrong post-fill store from %d to %d", src, dst);
            for (integer n = 0; n < 2; n++) begin
                @(negedge clk);
                d_req = 1;
                d_size = 2;
                d_addr = {line_address(n == 0 ? src : dst), 4'd0};
                do @(posedge clk); while (!d_valid);
                @(negedge clk);
                d_req = 0;
                do @(posedge clk); while (!d_ready);
            end
            @(negedge clk);
            wait (!dut.cpu_busy && !dut.store_pending);
        end
    endtask

    // The descending stream above leaves lines 8 to 11 resident. Issue
    // a load on the copy's write edge. The fetch can keep using line
    // 11, but a change of index has to retry. A read of the destination
    // also has to retry since both RAM ports addressed the same row.
    task automatic copy_then_load(input bit same_index, input bit change_fetch);
        begin
            @(negedge clk);
            i_req = 1;
            i_addr = {line_address(11), 4'd0};
            d_req = 1;
            d_size = 3;
            d_copy = 0;
            d_write = 0;
            d_addr = {line_address(8), 4'd0};
            @(posedge clk);
            if (!d_valid) $fatal(1, "Stalled starting copy");
            @(negedge clk);
            d_write = 1;
            d_copy = 1;
            d_addr = {line_address(9), 4'd0};
            @(posedge clk);
            if (!d_ready || !d_valid || !i_ready)
                $fatal(1, "Expected hot copy source and fetch");
            @(negedge clk);
            d_copy = 0;
            d_write = 0;
            d_size = 2;
            d_addr = {line_address(same_index ? 9 : 10), 4'd4};
            i_addr = {line_address(change_fetch ? 8 : 11), 4'd8};
            @(posedge clk);
            if (!dut.store_commit || !d_valid || !i_ready)
                $fatal(1, "Lost the load slot on a copy write");
            @(negedge clk);
            d_req = 0;
            @(posedge clk);
            if (d_ready !== !same_index || i_ready !== !change_fetch)
                $fatal(1, "Wrong replay after copy at %h (load %b fetch %b)", d_addr, d_ready, i_ready);
            @(posedge clk);
            if (d_ready !== same_index || !i_ready)
                $fatal(1, "Missed replay after copy at %h", d_addr);
            @(negedge clk);
            i_req = 0;
            wait (!dut.cpu_busy && !dut.store_pending);
        end
    endtask

    task automatic check_data_prefetch;
        begin
            wait (!d_busy);
            data_word(0, 0, 0);
            // The demand fill releases the mailbox on its write edge.
            // Start a load when the next subline comes back from DDR.
            // Its lookup should see the pending prefetch completion.
            @(negedge clk);
            if (dut.ahead_state != dut.P_FLIGHT || !dut.mailbox_ahead ||
                dut.mailbox_line != 1)
                $fatal(1, "Data fill missed the read-ahead launch");
            while (!rd_valid) @(negedge clk);
            d_req = 1;
            d_addr = 16;
            @(posedge clk);
            if (!d_valid) $fatal(1, "Load stalled as prefetch returned");
            @(negedge clk);
            d_req = 0;
            @(posedge clk);
            if (!dut.b_start_fill || !dut.completed || !dut.mailbox_ahead)
                $fatal(1, "Load miss and prefetch completion didn't coincide");
            @(posedge clk);
            if (!d_ready || !dut.fill_from_ahead)
                $fatal(1, "Returning data prefetch missed the fill");
            // Cancel the read of the next word with a store to it.
            // The byte model checks the fresh value on the next load.
            data_word(32, 1, 0);
            data_word(32, 0, 0);
            data_word(48, 0, 1);
            repeat (30) @(posedge clk);
            if (reads != 6 || dut.ahead_state != dut.P_VALID || dut.ahead_line != 4)
                $fatal(1, "Data read ahead stopped between paired L2 lines");
            // Slots 4 through 7 are the last four lines of a page.
            data_word({line_address(4), 4'd0}, 0, 0);
            data_word({line_address(5), 4'd0}, 0, 1);
            data_word({line_address(6), 4'd0}, 0, 1);
            data_word({line_address(7), 4'd0}, 0, 1);
            repeat (30) @(posedge clk);
            if (reads != 10 || dut.ahead_state != dut.P_NONE)
                $fatal(1, "Data read ahead crossed a 128-byte boundary (%0d reads)", reads);
            fill_pair({line_address(16), 4'd0}, {line_address(16), 4'd7}, 1);
            wait (dut.ahead_state == dut.P_VALID);
            fill_pair({line_address(17), 4'd4}, {line_address(17), 4'd14}, 1);
            fill_pair({line_address(19), 4'd0}, 25'd51, 0);
            // Train a descending stream with two misses. Both remaining
            // sublines should be ready, then stop at the lower boundary.
            data_word({line_address(11), 4'd12}, 0, 0);
            data_word({line_address(10), 4'd8}, 0, 0);
            wait (dut.ahead_state == dut.P_VALID);
            data_word({line_address(9), 4'd4}, 0, 1);
            data_word({line_address(8), 4'd0}, 0, 1);
            repeat (30) @(posedge clk);
            if (dut.ahead_state != dut.P_NONE)
                $fatal(1, "Reverse read ahead crossed a 128-byte boundary");
            copy_then_load(0, 0);
            copy_then_load(1, 1);
            fill_pair({line_address(26), 4'd0}, {line_address(11), 4'd5}, 1);
            $display("Hot load after refill used the other RAM port");
            fill_store(24, 9, 1);
            fill_store(25, 25, 1);
            fill_store(20, 4, 0);
            $display("Stores during data fill matched on hits, misses and index collisions");
            $display("Concurrent copy, load and fetch and index collisions matched");
            $display("Descending read ahead and lower boundary matched");
            $display("Back-to-back loads during demand and prefetched fills matched");
            $display("Data read ahead, store cancellation and 128-byte boundary matched");
            $finish;
        end
    endtask

    initial begin
        prefetch_test = $test$plusargs("prefetch_store") || $test$plusargs("data_prefetch") ||
                        $test$plusargs("split_tags");
        for (i = 0; i < LINES; i = i + 1) begin
            ddr[i] = {random_word(), random_word(), random_word(), random_word()};
        end
        for (i = 0; i < LINES * 16; i = i + 1)
            model[i] = ddr[i / 16][8 * (i % 16) +: 8];
        #1 reset_n = 0;
        #110 reset_n = 1;
        #400 calibrated = 1;
        if ($test$plusargs("split_tags"))
            check_split();
        else if ($test$plusargs("data_prefetch"))
            check_data_prefetch();
        else if (prefetch_test)
            check_prefetch_store();
        wait (done >= REQUESTS);
        // The last stores leave the combining buffer by age.
        repeat (200) @(posedge clk);
        for (i = 0; i < LINES * 16; i = i + 1)
            if (model[i] !== ddr[i / 16][8 * (i % 16) +: 8])
                $fatal(1, "DDR3 byte %0d holds %h, expected %h", i, ddr[i / 16][8 * (i % 16) +: 8], model[i]);
        if (STREAM_BUFFER) begin
            $display("L2 neighbors %0d, behind stores %0d, direct copies %0d, installs %0d",
                     neighbors, behind, quick, installs);
            $display("Back-to-back commands after stores %0d", adjacent);
            if (!neighbors || !behind || !quick || !installs || !waits || !adjacent)
                $fatal(1, "Missed a stream buffer path");
        end
        if (EXTRA_READ_PORT) begin
            $display("Loads behind ordinary stores: %0d independent, %0d collisions", concurrent, conflicts);
            if (!concurrent || !conflicts)
                $fatal(1, "Missed an overlapping load path");
            if (SAME_CLOCK && DATA_PREFETCH) begin
                $display("RGB565 line conversions %0d", packed_lines);
                if (!packed_lines)
                    $fatal(1, "Missing RGB565 line conversions");
            end
            if (reverse_offsets !== 16'hfffe)
                $fatal(1, "Missing repeated head offsets in %h", reverse_offsets);
            if (repeated_offsets !== 16'hfffe)
                $fatal(1, "Missing repeated tail offsets in %h", repeated_offsets);
        end
        if (copied < REQUESTS / 100)
            $fatal(1, "Only %0d saved lines were copied", copied);
        if (!(&copied_offsets))
            $fatal(1, "Missing saved line offsets in %h", copied_offsets);
        if (rows < 100)
            $fatal(1, "Only %0d display rows were read", rows);
        // The HDMI scanner shows a row 1024 clocks after it asks for it.
        if (row_worst >= 1024)
            $fatal(1, "A display row arrived %0d clocks after its request", row_worst);
        if (writes >= stores || reads == 0 || fetches < REQUESTS / 4)
            $fatal(1, "Unexpected traffic: %0d fetches, %0d loads, %0d stores, %0d reads, %0d writes",
                   fetches, loads, stores, reads, writes);
        $display("C33 DDR3 cache matched %0d fetches, %0d loads, %0d stores and %0d display rows through %0d line reads and %0d line writes",
                 fetches, loads, stores, rows, reads, writes);
        $display("The slowest display row arrived %0d clocks after its request", row_worst);
        $finish;
    end

    initial begin
        #400000000;
        $fatal(1, "Timed out waiting for the DDR3 cache (%0d requests done)", done);
    end
endmodule
