// Both CPUs retry while the miss is outstanding. The lookup on the
// fill edge mustn't cause the same line to be requested a second time.
module smp_fetch;
    reg clk = 0, reset = 1;
    always #5 clk = !clk;
    reg [1:0][31:0] addr;
    wire [1:0] ready;
    wire [1:0][15:0] data, upper;
    wire d_req, d_write;
    wire [31:0] d_addr;
    reg reply = 0;
    reg [127:0] result;
    integer reads = 0;
    kv260_smp #(.N(2), .IB(4), .DB(4)) dut (
        .clk(clk), .reset(reset), .enabled(2'b11),
        .ci_req(2'b11), .ci_ext(2'b11), .ci_addr(addr),
        .ci_ready(ready), .ci_data(data), .ci_upper(upper),
        .cd_req(2'b0), .cd_write(2'b0), .cd_copy(2'b0), .cd_ext(2'b0),
        .store_hint(2'b0), .cd_addr(64'b0), .cd_wdata(64'b0), .cd_size(4'b0),
        .cd_busy(), .cd_ready(), .cd_data(),
        .i_req(), .i_addr(), .i_ready(1'b0), .i_data(16'b0), .i_upper(16'b0),
        .d_req(d_req), .d_write(d_write), .d_copy(), .source(), .d_addr(d_addr),
        .d_wdata(), .d_size(), .copy_data(), .d_busy(1'b0), .d_ready(reply),
        .d_data(32'b0), .result(result), .check(1'b0), .check_line(28'b0),
        .lanes(16'b0), .update_data(128'b0)
    );

    always @(posedge clk) begin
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
            if (ready !== 2'b11 || reads != 2*(line+1))
                $fatal(1, "two cold lines took %0d cumulative reads, ready=%b", reads, ready);
            if ({upper[0], data[0]} !== addr[0] || {upper[1], data[1]} !== addr[1])
                $fatal(1, "fetch reply went to the wrong CPU");
            addr[0] = addr[0] + 4;
            addr[1] = addr[1] + 4;
        end
        $display("SMP concurrent instruction fills passed");
        $finish;
    end
endmodule
