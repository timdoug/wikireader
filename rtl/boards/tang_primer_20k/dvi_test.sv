// Simulation test of primer_dvi with a model of the fabric scan timing.
// The TMDS words are decoded back to dots and compared with the guest image
// for two frames, with the line and sync timing and the running disparity.
// The pointer arrow sits across the bottom right corner of the guest image.
`timescale 1ps/1ps
module primer_dvi_test;
    reg pixel_clk = 0, reset = 1;
    wire clk = pixel_clk;
    always #7716 pixel_clk = !pixel_clk;
    wire fetch, load, row_start;
    wire [7:0] fetch_x, x, y;
    wire black;
    wire [9:0] qb, qg, qr;
    localparam integer POINTER_X = 473, POINTER_Y = 405;
    // Outline and fill pixels in the arrow.
    localparam integer ARROW_DOTS = 97;
    primer_dvi dut (.clk(clk), .reset(reset), .pixel_clk(pixel_clk), .fetch(fetch), .load(load),
        .native_base(19'b0), .native_req(), .native_line(), .native_index(),
        .native_valid(2'b00), .native_word(32'b0),
        .row_start(row_start), .fetch_x(fetch_x), .guest_x(x), .guest_y(y), .guest_black(black),
        .pointer_x(9'(POINTER_X)), .pointer_y(9'(POINTER_Y)), .pointer_shown(1'b1), .pointer_toggle(!reset),
        .tmds_blue(qb), .tmds_green(qg), .tmds_red(qr));

    function [31:0] pattern(input [7:0] gy, input [2:0] group);
        pattern = (gy * 32'h9E3779B1) ^ (group * 32'h85EBCA77) ^ ({24'b0, gy} + group) << 7;
    endfunction
    function guest_black(input integer gx, input integer gy);
        reg [31:0] w; reg [7:0] xx;
        begin
            w = pattern(gy[7:0], gx[7:5]);
            xx = gx[7:0];
            guest_black = w[{xx[4:3], ~xx[2:0]}];
        end
    endfunction

    // The arrow: 0 outside, 1 outline (black), 2 fill (white).
    reg [8*11-1:0] arrow [0:16];
    initial begin
        arrow[0] = "X          ";
        arrow[1] = "XX         ";
        arrow[2] = "X.X        ";
        arrow[3] = "X..X       ";
        arrow[4] = "X...X      ";
        arrow[5] = "X....X     ";
        arrow[6] = "X.....X    ";
        arrow[7] = "X......X   ";
        arrow[8] = "X.......X  ";
        arrow[9] = "X........X ";
        arrow[10] = "X.....XXXXX";
        arrow[11] = "X..X..X    ";
        arrow[12] = "X.X X..X   ";
        arrow[13] = "XX  X..X   ";
        arrow[14] = "X    X..X  ";
        arrow[15] = "     X..X  ";
        arrow[16] = "      XX   ";
    end
    function integer arrow_at(input integer ax, input integer ay);
        reg [7:0] c;
        begin
            arrow_at = 0;
            if (ax >= 0 && ax < 11 && ay >= 0 && ay < 17) begin
                c = arrow[ay][8 * (10 - ax) +: 8];
                arrow_at = c == "X" ? 1 : c == "." ? 2 : 0;
            end
        end
    endfunction

    // Fabric scan timing (wikireader_fabric.sv): the word of a fetch is
    // ready seven clocks later and shown from the next load.
    reg [7:0] fx, fy;
    reg [6:0] st = 0;
    reg [31:0] next_word = 0, shown_word = 0;
    integer row_starts = 0;
    always @(posedge clk) begin
        st <= {st[5:0], fetch};
        if (fetch) begin fx <= fetch_x; fy <= y; end
        if (st[6]) next_word <= pattern(fy, fx[7:5]);
        if (load) shown_word <= next_word;
        if (row_start) row_starts = row_starts + 1;
    end
    assign black = shown_word[{x[4:3], ~x[2:0]}];

    function [7:0] decode(input [9:0] q);
        reg [7:0] d; integer i;
        begin
            d = q[9] ? ~q[7:0] : q[7:0];
            decode[0] = d[0];
            for (i = 1; i < 8; i = i + 1)
                decode[i] = q[8] ? d[i] ^ d[i-1] : ~(d[i] ^ d[i-1]);
        end
    endfunction
    function is_ctrl(input [9:0] q);
        is_ctrl = q == 10'b1101010100 || q == 10'b0010101011 || q == 10'b0101010100 || q == 10'b1010101011;
    endfunction
    function [1:0] ctrl(input [9:0] q);
        ctrl = q == 10'b1101010100 ? 0 : q == 10'b0010101011 ? 1 : q == 10'b0101010100 ? 2 : 3;
    endfunction
    function integer ones(input [9:0] q);
        integer i; begin ones = 0; for (i = 0; i < 10; i = i + 1) ones = ones + q[i]; end
    endfunction

    integer col = 0, line = -1, frames = 0, errors = 0, checked = 0, white = 0, arrow_dots = 0;
    integer hs_len = 0, last_vs = -1, last_hs = -1, t = 0;
    integer disp_b = 0, disp_g = 0, disp_r = 0, max_disp = 0, lines_in_frame = 0;
    reg prev_de = 0, prev_hs = 0, prev_vs = 0;
    always @(posedge pixel_clk) begin
        t = t + 1;
        if (is_ctrl(qb)) begin
            if (!is_ctrl(qg) || !is_ctrl(qr) || ctrl(qg) != 0 || ctrl(qr) != 0) begin
                errors = errors + 1; $display("ctrl mismatch at %0d", t);
            end
            if (prev_de && frames > 0) begin
                if (col != 1024) begin errors = errors + 1; $display("line %0d has %0d dots", line, col); end
                lines_in_frame = lines_in_frame + 1;
            end
            prev_de = 0;
            disp_b = 0; disp_g = 0; disp_r = 0;
            if (!(ctrl(qb) & 1)) begin
                hs_len = hs_len + 1;
                if (!prev_hs) begin
                    if (last_hs >= 0 && t - last_hs != 1344) begin errors = errors + 1; $display("line period %0d", t - last_hs); end
                    last_hs = t;
                end
            end else if (prev_hs) begin
                if (hs_len != 136) begin errors = errors + 1; $display("hsync %0d", hs_len); end
                hs_len = 0;
            end
            prev_hs = !(ctrl(qb) & 1);
            if (!(ctrl(qb) & 2)) begin
                if (!prev_vs) begin
                    if (last_vs >= 0 && t - last_vs != 1344 * 806)
                        $fatal(1, "Frame period %0d", t - last_vs);
                    last_vs = t;
                    if (frames > 0 && lines_in_frame != 768) begin errors = errors + 1; $display("frame has %0d lines", lines_in_frame); end
                    frames = frames + 1;
                    $display("vsync %0d at %0d, %0d dots checked, %0d white, max disparity %0d", frames, t, checked, white, max_disp);
                    lines_in_frame = 0;
                end
                line = -1;
            end
            if (prev_vs && (ctrl(qb) & 2) && t - last_vs != 1344 * 6)
                $fatal(1, "Vertical sync length %0d", t - last_vs);
            prev_vs = !(ctrl(qb) & 2);
        end else begin
            if (!prev_de) begin col = 0; line = line + 1; end
            prev_de = 1;
            disp_b = disp_b + 2 * ones(qb) - 10;
            disp_g = disp_g + 2 * ones(qg) - 10;
            disp_r = disp_r + 2 * ones(qr) - 10;
            if (disp_b > max_disp) max_disp = disp_b;
            if (-disp_b > max_disp) max_disp = -disp_b;
            if (is_ctrl(qg) || is_ctrl(qr) || decode(qb) != decode(qg) || decode(qb) != decode(qr) ||
                (decode(qb) != 8'h00 && decode(qb) != 8'hff)) begin
                errors = errors + 1; $display("data mismatch at %0d", t);
            end else if (frames >= 1) begin
                integer gx, gy, want, a;
                gx = col - 152; gy = line - 72;
                want = gx >= 0 && gx < 720 && gy >= 0 && gy < 624 && !guest_black(gx / 3, gy / 3);
                a = arrow_at(gx - POINTER_X * 3 / 2, gy - POINTER_Y * 3 / 2);
                if (a != 0) begin
                    want = a == 2;
                    arrow_dots = arrow_dots + 1;
                end
                if ((decode(qb) == 8'hff) != want) begin
                    errors = errors + 1;
                    if (errors < 20) $display("pixel %0d,%0d is %0h, want %0d", col, line, decode(qb), want);
                end
                checked = checked + 1;
                white = white + want;
            end
            col = col + 1;
        end
    end

    initial #60000000000 $fatal(1, "DVI test timed out");
    initial begin
        #100000000 reset = 0;
        wait (frames == 3);
        $display("%0d errors, %0d dots checked, %0d white, %0d arrow dots, %0d rows scanned, max disparity %0d",
                 errors, checked, white, arrow_dots, row_starts, max_disp);
        if (errors != 0 || checked != 2 * 1024 * 768 || arrow_dots != 2 * ARROW_DOTS || row_starts != 3 * 208 ||
            max_disp > 10)
            $fatal(1, "DVI test failed");
        $display("DVI test passed");
        $finish;
    end
endmodule
