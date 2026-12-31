// Back-to-back write-through and full-line store misses. The two AXI
// channels can finish in either order, with the next request already
// waiting. Hold back write responses until the queue fills, then
// release one slot at a time and drain the rest on a read miss.
module l2_writes #(parameter MAPPED = 0);
    localparam L = 28;
    localparam [L-1:0] FIRST = MAPPED ? 16384 - 96 : 0;
    reg clk = 0, reset = 1;
    wire ready, wr_ready, settled, awvalid, wvalid, wlast, arvalid, rd_valid;
    wire [48:0] awaddr, araddr;
    wire [7:0] awlen, arlen;
    wire [127:0] wdata;
    wire [15:0] wstrb;
    reg awready = 0, wready = 0, bvalid = 0;
    reg offer = 0, write_cmd = 1;
    reg [L-1:0] line;
    reg [127:0] data;
    reg [15:0] mask;
    localparam [63:0] BASE = 64'h200000000;
    localparam integer LIMIT = 64, COUNT = 384;

    // Cross a 256 KiB boundary with the two DMA frames in reverse order.
    reg second = 0;
    function automatic [63:0] address(input integer n);
        address = BASE + (((FIRST + n)*16) ^ (MAPPED ? 64'h40000 : 64'h0));
    endfunction

    kv260_l2 dut (
        .clk(clk), .reset(reset), .ram_base(BASE), .wt_first(FIRST), .wt_end(FIRST + L'(32)),
        .mapped(MAPPED != 0), .map_write(MAPPED && reset), .map_index({13'b0, second}),
        .map_frame(BASE[35:18] + {17'b0, !second}),
        .app_cmd_ready(ready), .app_wr_ready(wr_ready), .app_settled(settled),
        .app_cmd_en(offer && ready), .app_wr_en(offer && ready && write_cmd),
        .app_cmd(write_cmd ? 3'd0 : 3'd1), .app_line(line), .app_mask(mask),
        .app_wdata(data), .app_rd_valid(rd_valid),
        .m_axi_awvalid(awvalid), .m_axi_awready(awready),
        .m_axi_awaddr(awaddr), .m_axi_awlen(awlen),
        .m_axi_wvalid(wvalid), .m_axi_wready(wready),
        .m_axi_wlast(wlast), .m_axi_wdata(wdata), .m_axi_wstrb(wstrb),
        .m_axi_bvalid(bvalid), .m_axi_bresp(2'b00),
        .m_axi_arready(1'b0), .m_axi_arvalid(arvalid),
        .m_axi_araddr(araddr), .m_axi_arlen(arlen),
        .m_axi_rvalid(1'b0), .m_axi_rdata(128'd0),
        .m_axi_rlast(1'b0), .m_axi_rresp(2'd0)
    );

    task automatic tick;
        #5 clk = 1;
        #5 clk = 0;
        if (arvalid || rd_valid)
            $fatal(1, "read passed pending writes");
    endtask

    function automatic [15:0] byte_mask(input integer n);
        byte_mask = n < (MAPPED ? 16 : 32) ? 16'h511a ^ n[15:0] : 0;
    endfunction

    task automatic request(input integer n);
        line = FIRST + n;
        data = {n, ~n, n, ~n};
        mask = byte_mask(n);
        write_cmd = n < COUNT;
    endtask

    initial begin
        tick();
        second = 1;
        tick();
        reset = 0;
        repeat (1 << dut.SET_BITS) tick();
        if (ready !== 1) $fatal(1, "L2 didn't finish clearing");
        // A store can overlap both a tag lookup and an AXI
        // transaction. Check the three handshakes independently.
        begin
            integer sent, addresses, payloads, responses, full, cycles;
            bit held_aw, held_w;
            sent = 0;
            addresses = 0;
            payloads = 0;
            responses = 0;
            full = 0;
            cycles = 0;
            held_aw = 0;
            held_w = 0;
            while (sent <= COUNT) begin
                request(sent);
                offer = 1;
                // Stall W alone, drain it, then stall AW alone. Each
                // channel on the pipelined port can get one buffered
                // beat and one current beat ahead of the other.
                awready = cycles < 32 || (cycles >= 48 && cycles % 5 >= 2);
                wready = cycles >= 16 && (cycles < 48 || cycles % 7 < 4);
                // Let the stream cross a frame boundary, then hold
                // responses for three clocks at each full queue.
                full = addresses - responses == LIMIT && payloads == addresses ? full + 1 : 0;
                bvalid = responses < addresses && responses < payloads &&
                         (responses < 160 || full == 4);
                #1;
                if ((held_aw && !awvalid) || (held_w && !wvalid))
                    $fatal(1, "withdrawn AXI request at cycle %d", cycles);
                if (MAPPED && ((cycles == 16 && addresses - payloads != 2) ||
                               (cycles == 48 && payloads - addresses != 2)))
                    $fatal(1, "write buffering failed at cycle %d", cycles);
                if (awvalid && (addresses >= sent || awaddr !== address(addresses) || awlen !== 0))
                    $fatal(1, "incorrect address on write %d", addresses);
                if (wvalid && (payloads >= sent || wdata !== {payloads, ~payloads, payloads, ~payloads} ||
                               wstrb !== ~byte_mask(payloads) || wlast !== 1))
                    $fatal(1, "incorrect data on write %d", payloads);
                if (wr_ready !== ready || (ready && sent - responses >= LIMIT))
                    $fatal(1, "incorrect command handshake on write %d", sent);
                held_aw = awvalid && !awready;
                held_w = wvalid && !wready;
                // Each channel can hold one beat under backpressure.
                // Every store here bypasses the cache, so count the
                // visible beat along with those already accepted.
                if (settled !== (addresses + awvalid == sent && payloads + wvalid == sent))
                    $fatal(1, "incorrect store completion at cycle %d", cycles);
                if (awvalid && awready) addresses++;
                if (wvalid && wready) payloads++;
                if (bvalid) responses++;
                if (ready) sent++;
                tick();
                cycles++;
                if (cycles > 20 * COUNT)
                    $fatal(1, "stuck after %d commands, %d addresses, %d payloads", sent, addresses, payloads);
            end
            if (addresses != COUNT || payloads != COUNT || COUNT - responses != LIMIT - 1)
                $fatal(1, "read issued before final write, or missing outstanding writes");
        end
        offer = 0;
        repeat (5) tick();
        bvalid = 1;
        repeat (LIMIT - 1) tick();
        bvalid = 0;
        #5 clk = 1;
        #5 clk = 0;
        if (arvalid !== 1 || araddr !== address(COUNT) || arlen !== 7)
            $fatal(1, "missing read after write drain");
        $display("L2 AXI write handshakes passed (mapped=%0d)", MAPPED);
        $finish;
    end
endmodule
