// The watchdog through the register sequences of Grifo and Linux.
module wikireader_watchdog_test;
    reg clk = 0, reset = 1, tick = 1, write = 0;
    reg [3:0] offset = 0;
    reg [1:0] size = 1;
    reg [31:0] wdata = 0;
    wire [31:0] rdata;
    wire expired;
    integer errors = 0, clocks, n;
    wikireader_watchdog dut (.clk, .reset, .tick, .write, .offset, .size, .wdata, .rdata, .expired);
    always #5 clk = !clk;

    task automatic put(input [3:0] o, input [1:0] s, input [31:0] v);
        @(negedge clk) offset = o; size = s; wdata = v; write = 1;
        @(negedge clk) write = 0;
    endtask
    task automatic check(input [3:0] o, input [31:0] v, input [8*24-1:0] what);
        offset = o; #1;
        if (rdata !== v) begin $display("FAIL %0s: %h, expected %h", what, rdata, v); errors = errors + 1; end
    endtask
    // The clocks until the reset, or 0 after the limit.
    task automatic wait_reset(input integer limit);
        clocks = 0;
        for (n = 1; n <= limit && clocks == 0; n = n + 1) begin
            @(negedge clk);
            if (expired) clocks = n;
        end
    endtask
    task automatic expect_reset(input integer limit, input integer low, input integer high, input [8*24-1:0] what);
        wait_reset(limit);
        if (clocks < low || clocks > high) begin
            $display("FAIL %0s: reset after %0d clocks, expected %0d to %0d", what, clocks, low, high);
            errors = errors + 1;
        end
    endtask

    initial begin
        repeat (3) @(negedge clk);
        reset = 0;
        // Protected registers ignore writes.
        put(2, 1, 32'h13); put(4, 2, 32'h20);
        check(2, 0, "locked enable"); check(4, 0, "locked compare");
        expect_reset(200, 0, 0, "locked");
        // Grifo: System_reboot with a word comparison value.
        put(0, 1, 32'h96); put(2, 1, 0); put(4, 2, 32'h3fff0123);
        check(4, 32'h3fff0123, "word compare"); check(6, 32'h3fff, "high half");
        put(4, 2, 100); put(4'hc, 1, 1); put(2, 1, 32'h11); put(0, 1, 0);
        check(0, 0, "locked again");
        expect_reset(200, 99, 102, "grifo reboot");
        expect_reset(200, 101, 101, "period");
        // Each clear starts the period again, under write protection.
        for (integer i = 0; i < 20; i = i + 1) begin
            expect_reset(50, 0, 0, "cleared");
            put(4'hc, 1, 1);
        end
        // The closed clock gate stops the counter.
        tick = 0;
        expect_reset(300, 0, 0, "no clock");
        tick = 1;
        expect_reset(200, 90, 102, "clock back");
        // Linux: halfword comparison values.
        put(0, 1, 32'h96); put(2, 1, 0); put(4, 1, 32'h2345); put(6, 1, 32'h1);
        check(4, 32'h12345, "halfword compare");
        put(4'hc, 1, 1); check(8, 0, "cleared count");
        put(2, 1, 32'h11); put(0, 1, 0);
        expect_reset(80000, 'h12343, 'h12347, "linux start");
        // Stopped, and running without the reset output.
        put(0, 1, 32'h96); put(4, 2, 50); put(2, 1, 32'h01); put(4'hc, 1, 1);
        expect_reset(200, 0, 0, "stopped");
        put(2, 1, 32'h12);
        expect_reset(200, 0, 0, "reset off");
        // A reset clears the registers.
        put(2, 1, 32'h11); reset = 1; @(negedge clk) reset = 0;
        check(2, 0, "enable after reset"); check(0, 0, "lock after reset");
        expect_reset(200, 0, 0, "after reset");
        if (errors == 0) $display("PASS watchdog"); else $fatal(1, "%0d errors", errors);
        $finish;
    end
endmodule
