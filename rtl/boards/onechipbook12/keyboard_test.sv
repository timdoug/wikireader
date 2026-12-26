// PS/2 keyboard to WikiReader input: scan codes in, and buttons, CTP
// reports and scan code bytes for the guest out. The guest bytes pass
// through the keyboard port (wikireader_ps2_port.sv), read here with the
// accesses of a guest. Clocks are scaled down: a 1 MHz fabric clock, a 50 us
// PS/2 clock and 9600-baud reports.
`timescale 1ns/1ps
module onechipbook12_keyboard_test;
    localparam integer CLOCK_HZ = 1000000;
    reg clk = 0, reset = 1, ps2_clk = 1, ps2_data = 1;
    wire [2:0] buttons;
    wire touch_rx, pointer_shown, key_valid;
    wire [7:0] pointer_x, pointer_y, key_byte;
    always #500 clk = !clk;

    onechipbook12_keyboard #(.CLOCK_HZ(CLOCK_HZ)) dut (
        .clk(clk), .reset(reset), .ps2_clk(ps2_clk), .ps2_data(ps2_data),
        .buttons(buttons), .touch_rx(touch_rx),
        .pointer_x(pointer_x), .pointer_y(pointer_y), .pointer_shown(pointer_shown),
        .key_valid(key_valid), .key_byte(key_byte)
    );

    reg access = 0, write = 0, word = 0;
    reg [7:0] wdata = 0;
    wire [31:0] rdata;
    wire request, interrupt;
    wikireader_ps2_port port (
        .clk(clk), .reset(reset), .access(access), .write(write), .word(word), .wdata(wdata),
        .rdata(rdata), .rx_valid(key_valid), .rx_byte(key_byte), .request(request),
        .interrupt(interrupt)
    );
    // The starts of a request, each a clock of interrupt.
    integer interrupts = 0;
    always @(posedge clk) if (interrupt) interrupts <= interrupts + 1;

    // One guest access: the strobe lasts a clock and a read is sampled in it.
    task automatic port_access(input is_write, input which, input [7:0] value, output [31:0] got);
        begin
            @(negedge clk);
            access = 1;
            write = is_write;
            word = which;
            wdata = value;
            @(posedge clk);
            got = rdata;
            @(negedge clk);
            access = 0;
        end
    endtask
    task automatic expect_bytes(input integer count, input [31:0] bytes, input [8*24-1:0] what);
        reg [31:0] got;
        integer i;
        begin
            // The answer to a command enters the queue a byte a clock.
            repeat (6) @(negedge clk);
            for (i = 0; i < count; i = i + 1) begin
                port_access(0, 0, 0, got);
                if (got[31:16] != count - i || !got[15] || got[7:0] != bytes[8*i +: 8]) begin
                    $display("FAIL: %0s byte %0d reads %08x, expected %02x of %0d waiting",
                             what, i, got, bytes[8*i +: 8], count - i);
                    $fatal(1);
                end
            end
            port_access(0, 0, 0, got);
            if (got[31:15] != 0 || request) begin
                $display("FAIL: %0s leaves %08x in the port", what, got);
                $fatal(1);
            end
        end
    endtask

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

        // A key goes to the guest, with the prefixes of an extended key
        // and of a release. The request follows the enable and the queue.
        begin : guest_keys
            reg [31:0] got;
            press(8'h4d);
            if (request) begin $display("FAIL: request without the enable"); $fatal(1); end
            port_access(1, 1, 8'h01, got);
            port_access(0, 1, 0, got);
            if (!request || got != 32'h00000101) begin
                $display("FAIL: control word reads %08x, request %0d", got, request);
                $fatal(1);
            end
            if (interrupts != 1) begin
                $display("FAIL: %0d interrupts for the enable with a byte waiting", interrupts);
                $fatal(1);
            end
            expect_bytes(1, 32'h0000004d, "P press");
            release_key(8'h4d);
            // The second byte of the release arrives during the request
            // that the first one started.
            if (interrupts != 2) begin
                $display("FAIL: %0d interrupts after two requests", interrupts);
                $fatal(1);
            end
            expect_bytes(2, 32'h00004df0, "P release");
            send_byte(8'he0); press(8'h74);
            expect_bytes(2, 32'h000074e0, "right press");
            send_byte(8'he0); release_key(8'h74);
            expect_bytes(3, 32'h0074f0e0, "right release");
            if (reports != 0 || pointer_shown) begin
                $display("FAIL: guest keys moved the pointer or touched");
                $fatal(1);
            end

            // Commands are answered by the port.
            port_access(1, 0, 8'hf2, got);
            expect_bytes(3, 32'h0083abfa, "read ID");
            port_access(1, 0, 8'hff, got);
            expect_bytes(2, 32'h0000aafa, "reset");
            port_access(1, 0, 8'hf4, got);
            expect_bytes(1, 32'h000000fa, "enable");

            // The fifth byte of a full queue is lost.
            press(8'h1c); press(8'h1c); press(8'h1c); press(8'h1c); press(8'h1c);
            expect_bytes(4, 32'h1c1c1c1c, "full queue");
        end

        // F4 shows the pointer. Arrows move it, four dots and then eight
        // at a repeat; Enter touches there and drags.
        press(8'h0c);
        press(8'h0c);
        release_key(8'h0c);
        if (!pointer_shown) begin $display("FAIL: F4 leaves the pointer hidden"); $fatal(1); end
        send_byte(8'he0); press(8'h74);
        send_byte(8'he0); release_key(8'h74);
        send_byte(8'he0); press(8'h72);
        if (pointer_x != 124 || pointer_y != 108) begin
            $display("FAIL: pointer at %0d,%0d", pointer_x, pointer_y);
            $fatal(1);
        end
        send_byte(8'he0); press(8'h72);
        if (pointer_y != 116) begin $display("FAIL: repeat leaves y at %0d", pointer_y); $fatal(1); end
        send_byte(8'he0); release_key(8'h72);
        press(8'h5a);
        press(8'h5a);
        expect_report(1, 1, 124, 116);
        send_byte(8'he0); press(8'h6b);
        expect_report(2, 1, 120, 116);
        send_byte(8'he0); release_key(8'h6b);
        release_key(8'h5a);
        expect_report(3, 0, 120, 116);

        // A key pressed for the guest stays with the guest once the
        // pointer shows, and a key that hid the pointer stays here.
        press(8'h0c);
        release_key(8'h0c);
        send_byte(8'he0); press(8'h75);
        press(8'h0c);
        release_key(8'h0c);
        send_byte(8'he0); press(8'h75);
        send_byte(8'he0); release_key(8'h75);
        if (pointer_y != 116) begin $display("FAIL: a guest key moved the pointer"); $fatal(1); end
        begin : paired
            reg [31:0] got;
            expect_bytes(4, 32'h75e075e0, "up presses");
            // The release arrived while the queue was full.
            press(8'h76);
            press(8'h76);
            release_key(8'h76);
            if (pointer_shown) begin $display("FAIL: Esc leaves the pointer shown"); $fatal(1); end
            port_access(0, 0, 0, got);
            if (got[31:15] != 0) begin $display("FAIL: Esc reached the guest: %08x", got); $fatal(1); end
            press(8'h76);
            release_key(8'h76);
            expect_bytes(3, 32'h0076f076, "Esc for the guest");
        end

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
        begin : dropped
            reg [31:0] got;
            port_access(0, 0, 0, got);
            if (reports != 3 || got[31:15] != 0) begin
                $display("FAIL: bad parity frame produced a report or a byte");
                $fatal(1);
            end
        end

        $display("PASS: keyboard buttons, guest scan codes, port answers, pointer and drag");
        $finish;
    end
endmodule
