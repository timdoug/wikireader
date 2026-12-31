// Both CPUs retry while the miss is outstanding. The lookup on the
// fill edge mustn't cause the same line to be requested a second time.
module smp_fetch;
    reg clk = 0, reset = 1;
    always #5 clk = !clk;
    reg [1:0][31:0] addr;
    reg [1:0] req = 3, ext = 3, served;
    wire [1:0] ready;
    wire [1:0][15:0] data, upper;
    wire d_req, d_write;
    wire [31:0] d_addr;
    wire i_req;
    wire [31:0] i_addr;
    reg i_ready;
    reg [31:0] local_word;
    reg reply = 0;
    reg [127:0] result;
    integer reads = 0;
    kv260_smp #(.N(2), .IB(4), .DB(4)) dut (
        .clk(clk), .reset(reset), .enabled(2'b11),
        .ci_req(req), .ci_ext(ext), .ci_addr(addr),
        .ci_ready(ready), .ci_data(data), .ci_upper(upper),
        .cd_req(2'b0), .cd_write(2'b0), .cd_copy(2'b0), .cd_double(2'b0), .cd_upper(64'b0),
        .cd_vector(2'b0), .cd_line_out(256'b0), .cd_lanes(32'b0), .cd_line_offset(8'b0), .cd_line_in(), .cd_ext(2'b0),
        .store_soon('0), .store_hint(2'b0), .cd_addr(64'b0), .cd_wdata(64'b0), .cd_size(4'b0),
        .cd_busy(), .cd_ready(), .cd_data(),
        .i_req(i_req), .i_addr(i_addr), .i_ready(i_ready),
        .i_data(local_word[15:0]), .i_upper(local_word[31:16]),
        .d_req(d_req), .d_write(d_write), .d_copy(), .d_addr(d_addr),
        .d_wdata(), .d_size(), .copy_data(), .copy_lanes(), .d_busy(1'b0), .d_ready(reply), .d_io_ready(1'b0),
        .d_data(32'b0), .result(result), .dma_store(1'b0), .check(1'b0), .io_slot(1'b0), .check_line(28'b0),
        .lanes(16'b0), .update_data(128'b0), .head_data(), .head_lanes(), .settling(), .drained(), .snoop(), .snoop_line()
    );

    reg [1:0] check_ext = 0;
    reg [1:0][31:0] previous;
    always @(posedge clk) begin
        i_ready <= i_req;
        local_word <= |i_addr[31:28] ? ~i_addr : i_addr;
        previous <= addr;
        check_ext <= reset ? 0 : req & ext;
        for (integer p = 0; p < 2; p = p+1)
            if (check_ext[p] && ready[p] && {upper[p], data[p]} !== previous[p])
                $fatal(1, "CPU%0d consumed a local reply for external code", p);
        reply <= d_req;
        if (d_req) begin
            if (d_write || reply)
                $fatal(1, "unexpected bus access at %x", d_addr);
            result <= {4{d_addr}};
            reads <= reads + 1;
        end
    end

    initial begin
        addr[0] = 32'h1000_00cc;
        addr[1] = 32'h1020_006c;
        repeat (3) @(negedge clk);
        reset = 0;
        for (integer line = 0; line < 2; line = line+1) begin
            repeat (20) @(negedge clk);
            // Each cold line is followed by a read of the line after it.
            // The second pair of lines was read ahead, and the fetches
            // from that pair queue one more line each.
            if (ready !== 2'b11 || reads != 4 + 2*line)
                $fatal(1, "two lines took %0d cumulative reads, ready=%b", reads, ready);
            if ({upper[0], data[0]} !== addr[0] || {upper[1], data[1]} !== addr[1])
                $fatal(1, "fetch reply went to the wrong CPU");
            addr[0] = addr[0] + 4;
            addr[1] = addr[1] + 4;
        end
        // Fetch local code with both CPUs on the same retry phase.
        // A fixed priority port would indefinitely starve one of them.
        ext = 0;
        addr[0] = 32'h0000_4000;
        addr[1] = 32'h00c0_0010;
        for (integer phase = 0; phase < 2; phase = phase+1) begin
            served = 0;
            repeat (8) begin
                @(negedge clk);
                if (ready & ~req)
                    $fatal(1, "unexpected local fetch response");
                if ((ready[0] && {upper[0], data[0]} !== addr[0]) ||
                    (ready[1] && {upper[1], data[1]} !== addr[1]))
                    $fatal(1, "local fetch response misrouted");
                served = served | ready;
                req = ~req;
            end
            if (served !== 2'b11 || reads != 6)
                $fatal(1, "local fetch starvation, served=%b", served);
            req = ~req;
        end
        $display("SMP concurrent instruction fills and local retries passed");
        $finish;
    end
endmodule
