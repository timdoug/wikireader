// Exercise the alignment and restoring steps independently of the CPU.
module c33_divrem_test;
    reg clk = 0, reset = 1, start = 0;
    reg [31:0] num, den;
    wire [31:0] quotient, remainder;
    wire [5:0] leading;
    wire done;
    c33_divrem dut (.*);
    always #5 clk = !clk;

    integer count = 0;
    task automatic check(input [31:0] n, input [31:0] d);
        reg [31:0] q, r;
        integer cycles, zeros;
        begin
            q = d == 0 ? 0 : n / d;
            r = d == 0 ? n : n % d;
            start = 1;
            num = n;
            den = d;
            @(negedge clk);
            zeros = 32;
            for (integer i = 0; i < 32; i = i + 1)
                if (n[i])
                    zeros = 31 - i;
            if (leading !== zeros[5:0])
                $fatal(1, "clz.w %h returned %d, expected %d", n, leading, zeros);
            start = 0;
            num = 'x;
            den = 'x;
            cycles = 0;
            while (!done && cycles <= 33) begin
                @(negedge clk);
                cycles = cycles + 1;
            end
            if (cycles > 33 || done !== 1 || quotient !== q || remainder !== r)
                $fatal(1, "%x / %x got %x rem %x, expected %x rem %x, %0d clocks",
                       n, d, quotient, remainder, q, r, cycles);
            count = count + 1;
        end
    endtask

    integer i, j;
    initial begin
        @(negedge clk);
        reset = 0;
        // A new start can supersede the first while execute is stalled.
        start = 1;
        num = '1;
        den = 1;
        @(negedge clk);
        check(11, 4);
        repeat (5) @(negedge clk);
        if (done !== 1 || quotient !== 2 || remainder !== 3)
            $fatal(1, "divider outputs changed after completion");

        for (i = 0; i < 256; i = i + 1)
            for (j = 0; j < 256; j = j + 1)
                check(i, j);

        for (i = 0; i < 32; i = i + 1) begin
            check('1, (32'd1 << i) - 1);
            check('1, 32'd1 << i);
            check('1, (32'd1 << i) + 1);
            for (j = 0; j < 32; j = j + 1) begin
                check(32'd1 << i, 32'd1 << j);
                check((32'd1 << i) - 1, (32'd1 << j) + 1);
            end
        end

        for (i = 0; i < 32768; i = i + 1)
            check($urandom, $urandom >> (i % 32));

        $display("C33 unsigned division matched %0d quotient/remainder pairs", count);
        $finish;
    end
endmodule
