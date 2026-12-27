// Exercise both pixel outputs at their board clock ratios. Change modes in
// blanking, stall the memory port between bursts, and verify every output
// pixel including the first and last byte of each row.
`timescale 1ps/1ps
module native_video_test #(parameter PRIMER = 0);
    localparam integer W = 1024;
    localparam integer H = 768;
    localparam integer RAM_BITS = PRIMER ? 27 : 25;
    // End the Primer frame exactly at the top of 128 MiB.
    localparam [RAM_BITS-8:0] BASE = PRIMER ? 20'hffd00 : 20'h08234;
    reg clk = 0, pclk = 0, reset = 1, enable = 0;
    always #(PRIMER ? 7716 : 11640) clk = !clk;
    always #(PRIMER ? 7716 : 7760) pclk = !pclk;

    wire req, wide;
    wire [RAM_BITS-5:0] line;
    wire [2:0] idx;
    wire [10:0] x, y;
    wire [7:0] level;
    reg [1:0] valid = 0;
    reg [RAM_BITS-5:0] at;
    integer delay_count = 0, requests = 0;

    function automatic [31:0] pattern(input integer n);
        pattern = (n * 32'h9e3779b1) ^ (n >> 3) ^ 32'hc34179ad;
    endfunction
    wire [31:0] word_in = pattern(((at - {BASE,3'b0}) << 2) + idx);
    always @(posedge clk) begin
        if (req) begin
            if (line !== ({BASE,3'b0} + 2 * requests))
                $fatal(1, "Request %0d at line %h", requests, line);
            at <= line;
            requests <= requests + 1;
            delay_count <= 40 + (requests % 83);
            valid <= 0;
        end else if (delay_count > 0) begin
            delay_count <= delay_count - 1;
            if (delay_count == 19)
                valid <= 1;
            if (delay_count == 1)
                valid <= 3;
        end
    end

    generate if (PRIMER) begin : hdmi
        wire [9:0] blue;
        primer_dvi #(.RAM_BITS(RAM_BITS)) dut (
            .clk(clk), .reset(reset), .pixel_clk(pclk),
            .native_base({enable, BASE}), .native_req(req), .native_line(line),
            .native_index(idx), .native_valid(valid), .native_word(word_in),
            .guest_black(1'b0), .pointer_shown(1'b1), .pointer_x(9'd10), .pointer_y(9'd5),
            .pointer_toggle(!reset), .tmds_blue(blue)
        );
        assign wide = dut.wide;
        assign x = dut.h;
        assign y = dut.v;
        // Decode the TMDS word, including the optional inversion.
        function automatic [7:0] decode(input [9:0] code);
            reg [7:0] d;
            integer i;
            begin
                d = code[9] ? ~code[7:0] : code[7:0];
                decode[0] = d[0];
                for (i = 1; i < 8; i = i + 1)
                    decode[i] = d[i] ^ d[i-1] ^ !code[8];
            end
        endfunction
        assign level = decode(blue);
    end else begin : vga
        wire [5:0] green;
        onechipbook12_vga dut (
            .clk(clk), .reset(reset), .pclk(pclk),
            .native_base({enable, BASE}), .native_req(req), .native_line(line),
            .native_index(idx), .native_valid(valid), .native_word(word_in),
            .scan_black(1'b0), .pointer_shown(1'b1), .pointer_x(8'd10), .pointer_y(8'd5),
            .vga_g(green)
        );
        assign wide = dut.wide;
        assign x = dut.h;
        assign y = {1'b0, dut.v};
        assign level = {green, green[5:4]};
    end endgenerate

    // One edge reads the row RAM, the next registers RGB or TMDS.
    reg [10:0] x_q, y_q, px, py;
    reg active = 0, check = 0;
    integer checked = 0;
    reg [31:0] expected;
    always @(posedge pclk) begin
        x_q <= x;
        y_q <= y;
        active <= wide && x < W && y < H;
        px <= x_q;
        py <= y_q;
        check <= active;
        #1;
        if (check) begin
            expected = pattern(py * 32 + (px >> 5));
            if (level !== (expected[{px[4:3], ~px[2:0]}] ? 8'h00 : 8'hff))
                $fatal(1, "Pixel %0d,%0d got %h, expected word %h", px, py, level, expected);
            checked = checked + 1;
        end
    end
    initial begin
        #200000 reset = 0;
        wait (y == H);
        enable = 1;
        wait (wide);
        wait (y == H);
        enable = 0;
        wait (!wide);
        if (checked != W * H || requests != 4 * H)
            $fatal(1, "Checked %0d pixels and %0d requests", checked, requests);
        $display("Native %0dx%0d passed, %0d pixels, %0d reads", W, H, checked, requests);
        $finish;
    end
    initial #60000000000 $fatal(1, "Mode switch timed out");
endmodule
