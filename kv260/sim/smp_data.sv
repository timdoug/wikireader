// Warm all four private caches on a shared line. Alternate the writer
// under backpressure, then change two bytes through the ARM window.
// The second and third readbacks must hit without consulting memory.
module smp_data;
    localparam [31:0] BASE = 32'h10000030;
    reg clk = 0, reset = 1;
    always #5 clk = !clk;

    reg [1:0] req = 0, writing = 0;
    wire [1:0] source, ready, busy, fetched;
    wire [1:0][31:0] addr = {BASE + 32'd4, BASE};
    reg [1:0][31:0] payload = {32'hface7654, 32'h1234abcd};
    wire [1:0][31:0] data;
    wire [1:0][15:0] lo, hi;
    wire d_req, write;
    wire [31:0] d_addr, wdata;
    reg stall = 0, pending = 0, dma = 0;
    reg [1:0] owner;
    reg [15:0] lanes;
    reg [127:0] update_data;
    reg [127:0] line = 128'h3333222211110000_abcd1234_55667788;
    wire store = d_req && !stall && write;
    integer reads = 0;

    kv260_smp #(.N(2), .IB(4), .DB(4)) dut (
        .clk(clk), .reset(reset), .enabled(2'b11),
        .ci_req(2'b11), .ci_ext(2'b11), .ci_addr(addr),
        .ci_ready(fetched), .ci_data(lo), .ci_upper(hi),
        .cd_req(req), .cd_ext(2'b11), .cd_write(writing), .cd_copy(2'b00),
        .store_hint(req & writing), .cd_addr(addr), .cd_wdata(payload), .cd_size(4'b1010),
        .cd_busy(busy), .cd_ready(ready), .cd_data(data),
        .i_req(), .i_addr(), .i_ready(1'b0), .i_data(16'b0), .i_upper(16'b0),
        .d_req(d_req), .d_write(write), .d_copy(), .source(source), .d_addr(d_addr),
        .d_wdata(wdata), .d_size(), .copy_data(), .d_busy(stall), .d_ready(pending && !stall),
        .d_data(32'b0), .result(line), .check(store || dma), .check_line(BASE[31:4]),
        .lanes(lanes), .update_data(update_data)
    );

    always @(posedge clk) begin
        if (!stall) begin
            pending <= d_req;
            owner <= source;
            if (d_req && !write)
                reads <= reads + 1;
        end
        if (store) begin
            lanes <= 16'hf << d_addr[3:0];
            update_data <= {4{wdata}};
            line[d_addr[2]*32+:32] <= wdata;
        end
        if (dma) begin
            lanes <= 16'h0042;
            update_data <= {16{8'h5a}};
            line[15:8] <= 8'h5a;
            line[55:48] <= 8'h5a;
        end
    end

    task automatic readback;
        reg [1:0] seen;
        begin
            req = 3;
            seen = 0;
            do begin
                @(negedge clk);
                req = 0;
                if ((ready & seen) ||
                    (ready[0] && data[0] !== line[31:0]) ||
                    (ready[1] && data[1] !== line[63:32]))
                    $fatal(1, "unexpected load response %b, data %x, line %x", ready, data, line);
                seen = seen | ready;
            end while (seen != 3);
            if (fetched !== 2'b11 || {hi[1], lo[1], hi[0], lo[0]} !== line[63:0])
                $fatal(1, "stale instruction after store, line %x", line);
            if (reads != 4)
                $fatal(1, "expected only the four cold misses, got %d", reads);
            @(negedge clk);
        end
    endtask

    initial #3000 $fatal(1, "SMP store test timed out");
    initial begin
        reg [1:0] last;
        repeat (3) @(negedge clk);
        reset = 0;
        repeat (16) @(negedge clk);
        readback();
        writing = 3;
        req = 3;
        last = 0;
        // Allow one clock to acquire the port.
        while (!d_req) @(negedge clk);
        for (integer i = 0; i < 32; i = i+1) begin
            stall = i == 5 || i == 6 || i == 18;
            #1;
            if (ready !== (pending && !stall ? owner : 2'b00))
                $fatal(1, "store reply routed to %b instead of %b", ready, owner);
            if (stall && busy !== 3)
                $fatal(1, "granted a store during a stall");
            if (!stall) begin
                if (!store || source !== ~busy || source == last ||
                    wdata !== payload[source[1]] || d_addr !== addr[source[1]])
                    $fatal(1, "wrong or missing store grant %b at cycle %d", source, i);
                last = source;
            end
            @(negedge clk);
            if (!stall)
                payload[last[1]] = payload[last[1]] + 32'h01010101;
        end
        req = 0;
        writing = 0;
        if (ready !== last)
            $fatal(1, "missing final store reply");
        repeat (2) @(negedge clk);
        readback();
        dma = 1;
        @(negedge clk);
        dma = 0;
        repeat (2) @(negedge clk);
        readback();
        $display("SMP pipelined stores, stalled grants and DMA updates passed");
        $finish;
    end
endmodule
