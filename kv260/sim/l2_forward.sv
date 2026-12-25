// Offer a read of the same word immediately after a store. Exercise
// write allocation, hits and the write-through command overlap with
// both AXI write channels accepting on the first clock.
module l2_forward;
    reg clk = 0, reset = 1;
    reg offer = 0, store = 1;
    reg [27:0] line;
    reg [15:0] strb;
    reg [127:0] data, expected;
    wire ready, valid, aw, w, ar;
    reg [27:0] stream_line;
    reg stream_taken = 0;
    wire stream_hit;
    wire [127:0] stream_data;
    wire [127:0] result;
    wire [7:0] arlen;
    reg [4:0] left = 0;
    reg bvalid = 0;
    localparam [127:0] INITIAL = 128'h00112233445566778899aabbccddeeff;

    kv260_l2 #(.LINE_BITS(28), .SET_BITS(13), .READ_AHEAD(1), .STREAM_BUFFER(1)) dut (
        .clk(clk), .reset(reset), .ram_base(64'd0),
        .wt_first(28'd64), .wt_end(28'd128),
        .mapped(1'b0), .map_write(1'b0), .map_index(14'd0), .map_frame(18'd0),
        .stream_line(stream_line), .stream_taken(stream_taken),
        .stream_hit(stream_hit), .stream_data(stream_data),
        .app_cmd_ready(ready), .app_cmd_en(offer),
        .app_wr_en(offer && store),
        .app_cmd(store ? 3'd0 : 3'd1), .app_line(line),
        .app_mask(~strb), .app_wdata(data),
        .app_rd_valid(valid), .app_rdata(result),
        .m_axi_awvalid(aw), .m_axi_awready(1'b1),
        .m_axi_wvalid(w), .m_axi_wready(1'b1),
        .m_axi_bvalid(bvalid), .m_axi_bresp(2'd0),
        .m_axi_arready(1'b1), .m_axi_arvalid(ar), .m_axi_arlen(arlen),
        .m_axi_rvalid(left != 0), .m_axi_rdata(INITIAL),
        .m_axi_rlast(left == 1), .m_axi_rresp(2'd0)
    );

    integer clocks = 0;
    always @(posedge clk) begin
        clocks <= clocks + 1;
        bvalid <= !reset && aw;
        if (aw !== w) $fatal(1, "unexpected write handshake");
        if (ar) begin
            if (left != 0 || arlen > 7) $fatal(1, "unexpected second read");
            left <= arlen + 1'b1;
        end else if (left != 0)
            left <= left - 1'b1;
    end

    task automatic tick;
        #5 clk = 1;
        #5 clk = 0;
    endtask

    task automatic command(input bit writing);
        offer = 1;
        store = writing;
        #1;
        while (ready !== 1) tick();
        tick();
        offer = 0;
    endtask

    task automatic check;
        command(0);
        while (valid !== 1) tick();
        if (result !== expected)
            $fatal(1, "read of %h got %h, expected %h", line, result, expected);
    endtask

    task automatic neighbor(input [27:0] at_line, input bit present, input [127:0] value);
        stream_line = at_line;
        #1;
        if (stream_hit !== present || (present && stream_data !== value))
            $fatal(1, "neighbor %h got %b %h, expected %b %h",
                   at_line, stream_hit, stream_data, present, value);
    endtask

    task automatic consume(input [27:0] at_line, input [127:0] value);
        neighbor(at_line, 1, value);
        stream_taken = 1;
        tick();
        stream_taken = 0;
        tick();
    endtask

    initial begin
        #200000 $fatal(1, "L2 timeout");
    end

    initial begin
        tick();
        reset = 0;
        for (int n = 0; n < 8; n++) begin
            line = 64 * (n / 4) + 8 * n + n % 4;
            expected = INITIAL;
            // A partial store miss allocates only in write-back RAM.
            if (n >= 4) check();
            for (int i = 0; i < 18; i++) begin
                strb = i < 16 ? 16'h1 << i : i == 16 ? 16'h5555 : 16'hffff;
                data = {16{8'hb0 + i[7:0]}};
                for (int j = 0; j < 16; j++)
                    if (strb[j]) expected[j*8 +: 8] = data[j*8 +: 8];
                command(1);
                check();
            end
        end
        // A full store each clock, including at line boundaries.
        // Exercise both write policies and both directions. Read
        // the newest word first to catch a pending RAM write.
        for (int base = 64; base <= 192; base += 128) begin
            integer start;
            expected = INITIAL;
            for (int j = 0; j < 16; j += 4) begin
                line = base + j;
                check();
            end
            for (int reverse = 0; reverse < 2; reverse++) begin
                while (!ready) tick();
                start = clocks;
                strb = 16'hffff;
                for (int j = 0; j < 16; j++) begin
                    line = base + (reverse ? 15 - j : j);
                    data = {4{32'habcd0000 + j}};
                    command(1);
                end
                if (clocks - start != 16)
                    $fatal(1, "Sixteen stores took %0d clocks", clocks - start);
                for (int j = 15; j >= 0; j--) begin
                    line = base + (reverse ? 15 - j : j);
                    expected = {4{32'habcd0000 + j}};
                    check();
                end
            end
        end
        // Capture every installed word of a two-line fill, including
        // the speculative half. Don't accept the same slot in another tag.
        line = 320;
        expected = INITIAL;
        check();
        while (!ready) tick();
        for (int n = 0; n < 8; n++) begin
            neighbor(320 + n, 1, INITIAL);
            neighbor(336 + n, 0, 0);
        end
        // Overwrite a byte in one word, then use the other word
        // to request the pair again. Check both bank directions.
        for (int n = 0; n < 2; n++) begin
            line = 320 + n * 3;
            data = 128'hfc0000000000000000000000000000ab;
            strb = 16'h8001;
            command(1);
            neighbor(line, 0, 0);
            line[0] = !line[0];
            check();
            tick();
            tick();
            line[0] = !line[0];
            neighbor(line, 1, {8'hfc, INITIAL[119:8], 8'hab});

            // A store accepted on the sibling capture edge must
            // invalidate that word even if its old tag matches.
            line[0] = !line[0];
            check();
            tick();
            line[0] = !line[0];
            data = INITIAL;
            strb = 16'hffff;
            command(1);
            neighbor(line, 0, 0);
            check();
        end
        // Give the two sets different replacement histories, then
        // overwrite all eight words with unique data. Each store
        // removes its old value from the stream buffer.
        line = 32768 + 772;
        expected = INITIAL;
        check();
        line = 768;
        check();
        strb = 16'hffff;
        // A hit at each offset should expose the other seven words.
        // Leave an unrelated whole-word write in the middle of the reads.
        for (int n = 0; n < 8; n++) begin
            for (int j = 0; j < 8; j++) begin
                line = 768 + j;
                data = {4{32'h12340000 + n * 32'd8 + j}};
                command(1);
                neighbor(line, 0, 0);
            end
            line = 768 + n;
            expected = {4{32'h12340000 + n * 32'd8 + n}};
            check();
            tick();
            line = 776;
            command(1);
            repeat (10) tick();
            for (int j = 0; j < 8; j++) begin
                if (j != n)
                    neighbor(768 + j, 1, {4{32'h12340000 + n * 32'd8 + j}});
            end
        end
        // A write accepted during this sequence must cancel any
        // remaining reads of the matching line, including one in flight.
        for (int j = 2; j < 8; j++) begin
            for (int delay = 0; delay <= j; delay++) begin
                line = 768;
                expected = {4{32'h12340038}};
                check();
                tick();
                repeat (delay) tick();
                line = 768 + j;
                data = {4{32'h67890000 + j * 32'd8 + delay}};
                command(1);
                repeat (10) tick();
                neighbor(line, 0, 0);
                expected = data;
                check();
                repeat (10) tick();
            end
        end
        // Keep peeking while two unrelated stores share a tag lookup.
        // The third store overlaps the read of word three. Its old
        // contents mustn't reappear in the buffer on the next clock.
        line = 768;
        expected = {4{32'h12340038}};
        check();
        tick();
        line = 776;
        data = INITIAL;
        command(1);
        line = 777;
        command(1);
        line = 771;
        data = {4{32'hfedcba98}};
        command(1);
        repeat (3) tick();
        neighbor(line, 0, 0);
        expected = data;
        check();
        // Two neighboring pairs in L2. Remove any stream entries left by
        // the fills and give the individual words recognizable values.
        line = 1032;
        expected = INITIAL;
        check();
        repeat (12) tick();
        line = 1024;
        check();
        repeat (12) tick();
        strb = 16'hffff;
        for (int n = 0; n < 16; n++) begin
            line = 1024 + n;
            data = {4{32'h65430000 + n}};
            command(1);
        end
        repeat (5) tick();
        line = 1024;
        expected = {4{32'h65430000}};
        check();
        repeat (12) tick();
        neighbor(1032, 0, 0);
        consume(1025, {4{32'h65430001}});
        consume(1026, {4{32'h65430002}});
        repeat (12) tick();
        for (int n = 8; n < 16; n++)
            neighbor(1024 + n, 1, {4{32'h65430000 + n}});

        // The reverse direction must pick up any intervening writes.
        for (int n = 0; n < 8; n++) begin
            line = 1024 + n;
            data = {4{32'h76540000 + n}};
            command(1);
        end
        repeat (5) tick();
        consume(1038, {4{32'h6543000e}});
        consume(1037, {4{32'h6543000d}});
        repeat (12) tick();
        for (int n = 0; n < 8; n++)
            neighbor(1024 + n, 1, {4{32'h76540000 + n}});

        // Sweep a conflicting store over the tag, data and capture
        // cycles. A forwarded value is legal only if the store is in it.
        for (int j = 0; j < 8; j++) begin
            for (int delay = 0; delay <= j + 2; delay++) begin
                consume(1025, {4{32'h76540001}});
                consume(1026, {4{32'h76540002}});
                repeat (delay) tick();
                line = 1032 + j;
                data = {4{32'h13570000 + j * 32'd16 + delay}};
                command(1);
                repeat (12) tick();
                stream_line = line;
                #1;
                if (stream_hit && stream_data !== data)
                    $fatal(1, "Stale stream read after store to %h at delay %d", line, delay);
            end
        end
        $display("L2 read-after-write and neighboring word tests passed");
        $finish;
    end
endmodule
