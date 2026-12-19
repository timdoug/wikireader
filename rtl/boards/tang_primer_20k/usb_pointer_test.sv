// Simulation test of primer_usb_pointer. Mouse reports arrive on a separate
// clock, and the CTP reports on touch_rx are decoded and compared with the
// expected touches: a click held for one mouse report, a drag, a click
// while a CTP report is sent, clamping at the edges, the right and middle
// buttons, and a detach with the left button held.
`timescale 1ns/1ps
module primer_usb_pointer_test;
    // 100 clocks a CTP bit, so a 60-bit report takes 6000 clocks and a
    // millisecond between mouse reports is 960 clocks.
    localparam integer CLOCK_HZ = 960000;
    localparam integer MS = 960;
    reg clk = 0, uclk = 0, reset = 1;
    always #5 clk = !clk;
    always #4.3 uclk = !uclk;

    reg report_toggle = 0, attached = 0;
    reg [2:0] mouse_buttons = 0;
    reg [7:0] dx = 0, dy = 0;
    wire touch_rx, shown, pointer_toggle;
    wire [2:0] buttons;
    wire [8:0] half_x, half_y;
    primer_usb_pointer #(.CLOCK_HZ(CLOCK_HZ)) dut (
        .clk(clk), .reset(reset), .report_toggle(report_toggle), .attached(attached),
        .mouse_buttons(mouse_buttons), .dx(dx), .dy(dy), .touch_rx(touch_rx), .buttons(buttons),
        .half_x(half_x), .half_y(half_y), .shown(shown), .pointer_toggle(pointer_toggle)
    );

    integer errors = 0;
    task automatic check(input bit ok, input string what);
        if (!ok) begin
            errors = errors + 1;
            $display("FAIL %0t: %s", $time, what);
        end
    endtask

    // CTP report decoder: 9600 baud, 0xaa then x, y and the touch state.
    reg [7:0] bytes [0:5];
    integer touches = 0;
    reg [8:0] touch_log [0:63];  // {down, x} with y in touch_y
    reg [7:0] touch_y [0:63];
    initial begin : decode
        integer i, b;
        reg [7:0] value;
        forever begin
            for (i = 0; i < 6; i = i + 1) begin
                @(negedge touch_rx);
                repeat (150) @(posedge clk);
                for (b = 0; b < 8; b = b + 1) begin
                    value[b] = touch_rx;
                    repeat (100) @(posedge clk);
                end
                check(touch_rx, "stop bit");
                bytes[i] = value;
            end
            check(bytes[0] == 8'haa, "report header");
            check(bytes[1][7:2] == 0 && bytes[2][0] == 0 && bytes[3][7:2] == 0 && bytes[4][0] == 0 &&
                  bytes[5][7:1] == 0, "report padding");
            touch_log[touches] = {bytes[5][0], bytes[1][1:0], bytes[2][6:1]};
            touch_y[touches] = {bytes[3][1:0], bytes[4][6:1]};
            touches = touches + 1;
        end
    end

    task automatic mouse(input [2:0] b, input integer x, input integer y, input integer gap);
        @(posedge uclk);
        mouse_buttons <= b;
        dx <= 8'(x);
        dy <= 8'(y);
        report_toggle <= !report_toggle;
        repeat (gap) @(posedge clk);
    endtask

    task automatic expect_touch(input integer n, input bit down, input [7:0] x, input [7:0] y);
        if (n >= touches)
            check(0, $sformatf("touch %0d missing", n));
        else
            check(touch_log[n] == {down, x} && touch_y[n] == y,
                  $sformatf("touch %0d: %0d at %0d,%0d, expected %0d at %0d,%0d", n,
                            touch_log[n][8], touch_log[n][7:0], touch_y[n], down, x, y));
    endtask

    reg toggle_seen;
    initial begin
        repeat (10) @(posedge clk);
        reset = 0;
        repeat (10) @(posedge clk);
        check(!shown && buttons == 0 && touch_rx, "idle before attach");
        attached = 1;
        repeat (10) @(posedge clk);

        // A move shows the pointer and changes pointer_toggle.
        toggle_seen = pointer_toggle;
        mouse(3'b000, 10, -4, MS);
        check(shown && half_x == 250 && half_y == 204, "first move");
        check(pointer_toggle != toggle_seen, "pointer_toggle after a move");

        // A click held for one report: down and up at 125,102.
        mouse(3'b001, 0, 0, MS);
        mouse(3'b000, 0, 0, 14000);
        expect_touch(0, 1, 125, 102);
        expect_touch(1, 0, 125, 102);
        check(touches == 2, "click is two reports");

        // A drag: down, two moves a report apart, then up.
        mouse(3'b001, 0, 0, 7000);
        mouse(3'b001, 20, 0, 7000);
        mouse(3'b001, 0, 30, 7000);
        // The release goes out, and a click while it is sent follows it.
        mouse(3'b000, 0, 0, MS);
        mouse(3'b001, 0, 0, MS);
        mouse(3'b000, 0, 0, 20000);
        expect_touch(2, 1, 125, 102);
        expect_touch(3, 1, 135, 102);
        expect_touch(4, 1, 135, 117);
        expect_touch(5, 0, 135, 117);
        expect_touch(6, 1, 135, 117);
        expect_touch(7, 0, 135, 117);
        check(touches == 8, "drag and click are six reports");

        // Clamping at both edges.
        repeat (5) mouse(3'b000, -128, -128, MS);
        check(half_x == 0 && half_y == 0, "clamp at the top left");
        repeat (5) mouse(3'b000, 127, 127, MS);
        check(half_x == 479 && half_y == 415, "clamp at the bottom right");

        // Right is history (bit 2), middle is search (bit 1).
        mouse(3'b010, 0, 0, MS);
        check(buttons == 3'b100, "right button");
        mouse(3'b100, 0, 0, MS);
        check(buttons == 3'b010, "middle button");
        mouse(3'b000, 0, 0, MS);
        check(buttons == 0, "buttons released");
        check(touches == 8, "buttons do not touch");

        // A detach with the left button held ends the touch and hides
        // the pointer.
        mouse(3'b101, 0, 0, MS);
        check(buttons == 3'b010, "middle with left");
        repeat (8000) @(posedge clk);
        attached = 0;
        repeat (8000) @(posedge clk);
        expect_touch(8, 1, 239, 207);
        expect_touch(9, 0, 239, 207);
        check(!shown && buttons == 0, "detached");
        check(touches == 10, "detach is one release");

        // Reports while detached are ignored.
        mouse(3'b001, 5, 5, 8000);
        check(touches == 10 && !shown && half_x == 479, "reports while detached");

        if (errors == 0)
            $display("USB pointer test passed: %0d touches", touches);
        else
            $display("USB pointer test FAILED: %0d errors", errors);
        $finish;
    end
endmodule
