// The Dock sends 1024x768 over HDMI with DVI encoding. The classic
// 240x208 image is tripled to 720x624. Native mode uses every pixel.
// Both modes share a two-row RAM. The board serializes the three TMDS
// words and the clock.

// Scan one guest row for each toggle of request. request_y holds the row
// from the toggle until the next one.
module primer_dvi_scan #(
    // Clocks from row_start to the first dot. The cache reads the row from
    // DDR3 in this time.
    parameter integer FIRST_DOT = 1024
) (
    input  wire       clk,
    input  wire       reset,
    input  wire       request,
    input  wire [7:0] request_y,
    output wire       fetch,
    output wire       load,
    output wire       row_start,
    output wire [7:0] fetch_x,
    output wire [7:0] guest_x,
    output wire [7:0] guest_y,
    input  wire       guest_black,
    output reg        write,
    output reg  [8:0] write_addr,
    output reg        write_bit
);
    reg [2:0] request_sync;
    reg [7:0] y;
    reg [10:0] h;
    reg busy;
    // A group of 32 dots is loaded on the clock numbered by its first dot,
    // and each dot is sampled one clock after its number.
    wire [10:0] dot = h - 11'(FIRST_DOT);
    assign guest_x = dot[7:0] - 8'd1;
    assign guest_y = y;
    assign fetch_x = dot[7:0] + 8'd8;
    assign fetch = busy && dot + 11'd8 < 11'd240 && fetch_x[4:0] == 5'd0;
    assign load = busy && dot < 11'd240 && dot[4:0] == 5'd0;
    assign row_start = busy && h == 0;
    always @(posedge clk) begin
        request_sync <= {request_sync[1:0], request};
        write <= busy && dot >= 11'd1 && dot <= 11'd240;
        write_addr <= {y[0], guest_x};
        write_bit <= !guest_black;
        if (reset) begin
            busy <= 0;
            h <= 0;
        end else if (busy) begin
            h <= h + 11'd1;
            if (dot == 11'd240)
                busy <= 0;
        end else if (request_sync[2] != request_sync[1]) begin
            busy <= 1;
            h <= 0;
            y <= request_y;
        end
    end
endmodule

// TMDS encoding of one channel (DVI 1.0, section 3.2). The running
// disparity is kept in units of two bits.
module primer_tmds_encoder (
    input  wire       clk,
    input  wire       de,
    input  wire [1:0] ctrl,
    input  wire [7:0] d,
    output reg  [9:0] q
);
    wire [3:0] ones = d[0] + d[1] + d[2] + d[3] + d[4] + d[5] + d[6] + d[7];
    wire use_xnor = ones > 4'd4 || (ones == 4'd4 && !d[0]);
    wire [8:0] m;
    assign m[0] = d[0];
    genvar i;
    generate for (i = 1; i < 8; i = i + 1) begin : chain
        assign m[i] = use_xnor ? ~(m[i-1] ^ d[i]) : (m[i-1] ^ d[i]);
    end endgenerate
    assign m[8] = !use_xnor;
    wire [3:0] n1 = m[0] + m[1] + m[2] + m[3] + m[4] + m[5] + m[6] + m[7];
    // Half of the ones less the zeros in m[7:0].
    wire signed [4:0] diff = $signed({1'b0, n1}) - 5'sd4;
    reg signed [4:0] bias = 0;
    always @(posedge clk) begin
        if (!de) begin
            bias <= 0;
            case (ctrl)
                2'b00: q <= 10'b1101010100;
                2'b01: q <= 10'b0010101011;
                2'b10: q <= 10'b0101010100;
                default: q <= 10'b1010101011;
            endcase
        end else if (bias == 0 || diff == 0) begin
            q <= {~m[8], m[8], m[8] ? m[7:0] : ~m[7:0]};
            bias <= m[8] ? bias + diff : bias - diff;
        end else if ((bias > 0 && diff > 0) || (bias < 0 && diff < 0)) begin
            q <= {1'b1, m[8], ~m[7:0]};
            bias <= bias + {4'b0, m[8]} - diff;
        end else begin
            q <= {1'b0, m[8], m[7:0]};
            bias <= bias - {4'b0, ~m[8]} + diff;
        end
    end
endmodule

module primer_dvi #(parameter integer RAM_BITS = 25) (
    input  wire       clk,
    input  wire       reset,
    input  wire [RAM_BITS-7:0] native_base,
    output wire        native_req,
    output wire [RAM_BITS-5:0] native_line,
    output wire [2:0]  native_index,
    input  wire [1:0]  native_valid,
    input  wire [31:0] native_word,
    input  wire       pixel_clk,
    output wire       fetch,
    output wire       load,
    output wire       row_start,
    output wire [7:0] fetch_x,
    output wire [7:0] guest_x,
    output wire [7:0] guest_y,
    input  wire       guest_black,
    // The pointer from usb_pointer.sv in half guest dots, taken when
    // pointer_toggle changes, and drawn as an arrow with the tip there.
    input  wire [8:0] pointer_x,
    input  wire [8:0] pointer_y,
    input  wire       pointer_shown,
    input  wire       pointer_toggle,
    output wire [9:0] tmds_blue,
    output wire [9:0] tmds_green,
    output wire [9:0] tmds_red
);
    localparam integer H_ACTIVE = 1024, H_FRONT = 24, H_SYNC = 136, H_TOTAL = 1344;
    localparam integer V_ACTIVE = 768, V_FRONT = 3, V_SYNC = 6, V_TOTAL = 806;
    localparam [10:0] LEFT = 11'((H_ACTIVE - 720) / 2), TOP = 11'((V_ACTIVE - 624) / 2);

    // Two guest rows, written on the CPU clock and read on the pixel clock.
    wire wide, pixel_black;
    wire write, write_bit;
    wire [8:0] write_addr;


    // The frame runs from configuration on, and the guest area is blank
    // while the fabric is in reset.
    reg [1:0] reset_sync = 2'b11;
    reg [10:0] h = 0, v = 0;
    reg request = 0;
    reg [7:0] request_y = 0;
    reg de, hs, vs, shown;
    wire [10:0] gx = h - LEFT, gy = v - TOP;
    reg [1:0] x_repeat, y_repeat;
    reg [7:0] dot_x, dot_y;
    wikireader_video_rows #(.RAM_BITS(RAM_BITS), .HEIGHT(V_ACTIVE), .TOTAL(V_TOTAL)) rows_ram (
        .clk(clk), .reset(reset), .preset(reset_sync[1]), .pclk(pixel_clk), .h(h), .v(v),
        .store(write), .store_addr(write_addr), .black(!write_bit),
        .read_addr({dot_y[0], dot_x}), .pixel_black(pixel_black), .wide(wide),
        .native_base(native_base), .native_req(native_req), .native_line(native_line),
        .native_index(native_index), .native_valid(native_valid), .native_word(native_word)
    );
    always @(posedge pixel_clk) begin
        reset_sync <= {reset_sync[0], reset};
        h <= h == 11'(H_TOTAL - 1) ? 11'd0 : h + 11'd1;
        if (h == 11'(H_TOTAL - 1))
            v <= v == 11'(V_TOTAL - 1) ? 11'd0 : v + 11'd1;
        // Prefetch three lines ahead. A classic scan needs 1024 clocks
        // of DDR3 lead time plus 240 dots, out of 4032 clocks available.
        if (h == LEFT - 1) begin
            dot_x <= 0;
            x_repeat <= 0;
        end else if (x_repeat == 2) begin
            dot_x <= dot_x + 8'd1;
            x_repeat <= 0;
        end else
            x_repeat <= x_repeat + 2'd1;
        if (h == 11'(H_TOTAL - 1)) begin
            if (v == TOP - 1) begin
                dot_y <= 0;
                y_repeat <= 0;
            end else if (y_repeat == 2) begin
                dot_y <= dot_y + 8'd1;
                y_repeat <= 0;
            end else
                y_repeat <= y_repeat + 2'd1;
        end
        if (!wide && h == 0 && (v == TOP - 3 ||
                (gy < 624 && y_repeat == 0 && dot_y != 207))) begin
            request <= !request;
            request_y <= v == TOP - 3 ? 8'd0 : dot_y + 8'd1;
        end
        shown <= (wide || (gx < 720 && gy < 624)) && !reset_sync[1];
        de <= h < 11'(H_ACTIVE) && v < 11'(V_ACTIVE);
        hs <= !(h >= 11'(H_ACTIVE + H_FRONT) && h < 11'(H_ACTIVE + H_FRONT + H_SYNC));
        vs <= !(v >= 11'(V_ACTIVE + V_FRONT) && v < 11'(V_ACTIVE + V_FRONT + V_SYNC));
    end

    // Mouse reports use half guest dots. Scale the tip by 3/2, keeping
    // the arrow itself eleven pixels wide and seventeen high.
    reg [2:0] pointer_sync = 0;
    reg [9:0] arrow_x = 0, arrow_y = 0;
    reg arrow_shown = 0, outline_dot, fill_dot;
    reg [10:0] outline, fill;
    wire [10:0] ax = gx - {1'b0, arrow_x}, ay = gy - {1'b0, arrow_y};
    always @* begin
        case (ay[4:0])
            5'd0: {outline, fill} = {11'h001, 11'h000};  // X
            5'd1: {outline, fill} = {11'h003, 11'h000};  // XX
            5'd2: {outline, fill} = {11'h005, 11'h002};  // X.X
            5'd3: {outline, fill} = {11'h009, 11'h006};  // X..X
            5'd4: {outline, fill} = {11'h011, 11'h00e};  // X...X
            5'd5: {outline, fill} = {11'h021, 11'h01e};  // X....X
            5'd6: {outline, fill} = {11'h041, 11'h03e};  // X.....X
            5'd7: {outline, fill} = {11'h081, 11'h07e};  // X......X
            5'd8: {outline, fill} = {11'h101, 11'h0fe};  // X.......X
            5'd9: {outline, fill} = {11'h201, 11'h1fe};  // X........X
            5'd10: {outline, fill} = {11'h7c1, 11'h03e}; // X.....XXXXX
            5'd11: {outline, fill} = {11'h049, 11'h036}; // X..X..X
            5'd12: {outline, fill} = {11'h095, 11'h062}; // X.X X..X
            5'd13: {outline, fill} = {11'h093, 11'h060}; // XX  X..X
            5'd14: {outline, fill} = {11'h121, 11'h0c0}; // X    X..X
            5'd15: {outline, fill} = {11'h120, 11'h0c0}; //      X..X
            5'd16: {outline, fill} = {11'h0c0, 11'h000}; //       XX
            default: {outline, fill} = 0;
        endcase
    end
    always @(posedge pixel_clk) begin
        pointer_sync <= {pointer_sync[1:0], pointer_toggle};
        if (pointer_sync[2] != pointer_sync[1]) begin
            arrow_x <= {1'b0, pointer_x} + {2'b0, pointer_x[8:1]};
            arrow_y <= {1'b0, pointer_y} + {2'b0, pointer_y[8:1]};
            arrow_shown <= pointer_shown;
        end
        outline_dot <= !wide && arrow_shown && ax < 11'd11 && ay < 11'd17 && outline[ax[3:0]];
        fill_dot <= !wide && arrow_shown && ax < 11'd11 && ay < 11'd17 && fill[ax[3:0]];
    end
    wire [7:0] level = fill_dot || (!outline_dot && shown && !pixel_black) ? 8'hff : 8'h00;

    primer_dvi_scan scan (
        .clk(clk), .reset(reset), .request(request), .request_y(request_y),
        .fetch(fetch), .load(load), .row_start(row_start), .fetch_x(fetch_x),
        .guest_x(guest_x), .guest_y(guest_y), .guest_black(guest_black),
        .write(write), .write_addr(write_addr), .write_bit(write_bit)
    );

    primer_tmds_encoder blue (.clk(pixel_clk), .de(de), .ctrl({vs, hs}), .d(level), .q(tmds_blue));
    primer_tmds_encoder green (.clk(pixel_clk), .de(de), .ctrl(2'b00), .d(level), .q(tmds_green));
    primer_tmds_encoder red (.clk(pixel_clk), .de(de), .ctrl(2'b00), .d(level), .q(tmds_red));
endmodule
