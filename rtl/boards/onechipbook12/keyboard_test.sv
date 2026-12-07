// PS/2 keyboard to WikiReader input: scan codes in, buttons and CTP reports
// out. Clocks are scaled down: a 1 MHz fabric clock, a 50 us PS/2 clock
// and 9600-baud reports.
`timescale 1ns/1ps
module onechipbook12_keyboard_test;
    localparam integer CLOCK_HZ = 1000000;
    reg clk = 0, reset = 1, ps2_clk = 1, ps2_data = 1;
    wire [2:0] buttons;
    wire touch_rx, pointer_shown;
    wire [7:0] pointer_x, pointer_y;
    always #500 clk = !clk;

    onechipbook12_keyboard #(.CLOCK_HZ(CLOCK_HZ)) dut (
        .clk(clk), .reset(reset), .ps2_clk(ps2_clk), .ps2_data(ps2_data),
        .buttons(buttons), .touch_rx(touch_rx),
        .pointer_x(pointer_x), .pointer_y(pointer_y), .pointer_shown(pointer_shown)
    );

    task automatic send_byte(input [7:0] value);
        reg [10:0] bits;
        integer i;
        begin
            bits = {1'b1, ~^value, value, 1'b0};
            for (i = 0; i < 11; i = i + 1) begin
                ps2_data = bits[i];
                #25000 ps2_clk = 0;
                #25000 ps2_clk = 1;
            end
            #200000;
        end
    endtask
    task automatic press(input [7:0] code);
        send_byte(code);
    endtask
    task automatic release_key(input [7:0] code);
        begin
            send_byte(8'hf0);
            send_byte(code);
        end
    endtask

    // CTP report receiver: six bytes, 0xaa first.
    localparam real BIT_NS = 1.0e9 / 9600;
    reg [7:0] report [0:5];
    integer reports = 0;
    reg [7:0] got_down, got_x, got_y;
    always begin : receive
        integer b, i;
        reg [7:0] value;
        for (b = 0; b < 6; b = b + 1) begin
            @(negedge touch_rx);
            #(BIT_NS * 1.5);
            for (i = 0; i < 8; i = i + 1) begin
                value[i] = touch_rx;
                #(BIT_NS);
            end
            if (!touch_rx) begin
                $display("FAIL: CTP stop bit");
                $fatal(1);
            end
            report[b] = value;
        end
        if (report[0] != 8'haa) begin
            $display("FAIL: CTP report starts with %02x", report[0]);
            $fatal(1);
        end
        got_x = {report[1][1:0], report[2][6:1]};
        got_y = {report[3][1:0], report[4][6:1]};
        got_down = report[5];
        reports = reports + 1;
    end

    task automatic expect_report(input integer count, input [7:0] down, input [7:0] x, input [7:0] y);
        begin
            wait (reports >= count);
            if (reports != count || got_down != down || got_x != x || got_y != y) begin
                $display("FAIL: report %0d is down=%0d at %0d,%0d, expected down=%0d at %0d,%0d",
                         reports, got_down, got_x, got_y, down, x, y);
                $fatal(1);
            end
        end
    endtask

    initial begin
        #10000 reset = 0;
        #10000;

        // F1 holds the search button (bit 1).
        press(8'h05);
        if (buttons != 3'b010) begin $display("FAIL: F1 gives buttons %b", buttons); $fatal(1); end
        release_key(8'h05);
        if (buttons != 0) begin $display("FAIL: F1 release leaves %b", buttons); $fatal(1); end

        // P: the top row's last key. A typematic repeat adds nothing.
        press(8'h4d);
        press(8'h4d);
        expect_report(1, 1, 228, 139);
        release_key(8'h4d);
        expect_report(2, 0, 228, 139);

        // Space, then A pressed before Space's release.
        press(8'h29);
        press(8'h1c);
        release_key(8'h29);
        release_key(8'h1c);
        expect_report(3, 1, 120, 195);
        expect_report(4, 0, 120, 195);
        expect_report(5, 1, 12, 168);
        expect_report(6, 0, 12, 168);

        // Arrows move the pointer; Enter touches there and drags.
        send_byte(8'he0); press(8'h74);
        send_byte(8'he0); press(8'h72);
        if (!pointer_shown || pointer_x != 124 || pointer_y != 108) begin
            $display("FAIL: pointer at %0d,%0d shown=%0d", pointer_x, pointer_y, pointer_shown);
            $fatal(1);
        end
        press(8'h5a);
        expect_report(7, 1, 124, 108);
        send_byte(8'he0); press(8'h6b);
        expect_report(8, 1, 120, 108);
        release_key(8'h5a);
        expect_report(9, 0, 120, 108);

        // A frame with bad parity is dropped.
        ps2_data = 0;
        begin : bad_frame
            reg [10:0] bits;
            integer i;
            bits = {1'b1, ^8'h4d, 8'h4d, 1'b0};
            for (i = 0; i < 11; i = i + 1) begin
                ps2_data = bits[i];
                #25000 ps2_clk = 0;
                #25000 ps2_clk = 1;
            end
        end
        #20000000;
        if (reports != 9) begin $display("FAIL: bad parity frame produced a report"); $fatal(1); end

        $display("PASS: keyboard buttons, taps, pointer and drag");
        $finish;
    end
endmodule
