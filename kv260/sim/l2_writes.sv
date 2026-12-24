// Back-to-back write-through and full-line store misses. The two AXI
// channels can finish in either order, with the next request already
// waiting. Hold back write responses until the queue fills, then
// release one slot at a time and drain the rest on a read miss.
module l2_writes;
    reg clk = 0, reset = 1;
    wire ready, wr_ready, awvalid, wvalid, wlast, arvalid, rd_valid;
    wire [48:0] awaddr, araddr;
    wire [7:0] awlen, arlen;
    wire [127:0] wdata;
    wire [15:0] wstrb;
    reg awready = 0, wready = 0, bvalid = 0;
    reg offer = 0, write_cmd = 1;
    reg [20:0] line;
    reg [127:0] data;
    reg [15:0] mask;
    localparam [63:0] BASE = 64'h200000000;
    localparam integer LIMIT = 64, COUNT = 384;

    kv260_l2 dut (
        .clk(clk), .reset(reset), .ram_base(BASE), .wt_first(21'd0), .wt_end(21'd32),
        .mapped(1'b0), .map_write(1'b0), .map_index(14'd0), .map_frame(18'd0),
        .stream_line(21'b0), .stream_taken(1'b0), .stream_hit(), .stream_data(),
        .app_cmd_ready(ready), .app_wr_ready(wr_ready),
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

    task automatic request(input integer n);
        line = n;
        data = {n, ~n, n, ~n};
        mask = n < 32 ? 16'h511a ^ n : 0;
        write_cmd = n < COUNT;
    endtask

    initial begin
        tick();
        reset = 0;
        repeat (4096) tick();
        if (ready !== 1) $fatal(1, "L2 didn't finish clearing");
        offer = 1;
        request(0);
        tick();
        for (int n = 0; n < COUNT; n++) begin
            reg [127:0] expected;
            reg [15:0] strb;
            bit aw, w;
            expected = data;
            strb = ~mask;
            request(n+1);
            if (ready || wr_ready) $fatal(1, "duplicate request");
            tick();
            aw = 1;
            w = 1;
            for (int i = 0; aw || w; i++) begin
                awready = i >= n % 5;
                wready = i >= (n / 5) % 5;
                #1;
                if (awvalid !== aw || (aw && (awaddr !== BASE + n*16 || awlen !== 0)))
                    $fatal(1, "incorrect address on write %d", n);
                if (wvalid !== w || (w && (wdata !== expected || wstrb !== strb || wlast !== 1)))
                    $fatal(1, "incorrect data on write %d", n);
                aw = aw && !awready;
                w = w && !wready;
                if (ready !== (!(aw || w) && n + 1 < LIMIT) || wr_ready !== ready)
                    $fatal(1, "incorrect command handshake on write %d", n);
                tick();
            end
            if (n + 1 >= LIMIT) begin
                repeat (3) begin
                    if (ready || wr_ready || awvalid || wvalid)
                        $fatal(1, "outstanding write limit exceeded at %d", n);
                    tick();
                end
                bvalid = 1;
                tick();
                bvalid = 0;
                if (!ready || !wr_ready)
                    $fatal(1, "write response didn't release a slot at %d", n);
                tick();
            end
        end
        offer = 0;
        repeat (5) tick();
        bvalid = 1;
        repeat (LIMIT - 1) tick();
        bvalid = 0;
        #5 clk = 1;
        #5 clk = 0;
        if (arvalid !== 1 || araddr !== BASE + COUNT*16 || arlen !== 7)
            $fatal(1, "missing read after write drain");
        $display("L2 AXI write handshakes passed");
        $finish;
    end
endmodule
