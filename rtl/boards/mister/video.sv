// Video for the MiSTer framework: the 240x208 guest image on 15 kHz
// timing, one guest dot a pixel. The framework's scaler takes it to HDMI,
// and the analogue output drives a 15 kHz monitor directly.
//
// A pixel lasts ten CPU clocks (ce_pix, 6 MHz at 60 MHz). A line is 384
// pixels (15.625 kHz) and a frame 262 lines (59.64 Hz). Each line starts
// with the 240 dots, then 38 border pixels, a 9-pixel front porch, a 28-pixel
// sync and 69 pixels of back porch and border. Lines 0-207 show the guest
// rows; the vertical sync spans lines 227-229.
//
// One row of a two-row buffer is filled during the line before it shows:
// at pixel 240 of that line, the scanner drives the fabric's scan inputs
// with two clocks per dot, scan_row_start, LEAD clocks for the display's
// external-memory read, then the 240 dots. That takes 2 * 240 + LEAD
// clocks of the 1,440 clocks left in the line.
module mister_video #(
    parameter integer LEAD = 128,
    parameter integer PIXEL_CLOCKS = 10
) (
    input  wire       clk, reset,
    output wire       scan_fetch, scan_load, scan_row_start,
    output wire [7:0] scan_fetch_x, scan_x,
    output reg  [7:0] scan_y,
    input  wire       scan_black,
    // The input pointer, drawn inverted as a cross seven dots wide.
    input  wire [7:0] pointer_x, pointer_y,
    input  wire       pointer_shown,

    output reg        ce_pix,
    output reg        hsync, vsync, hblank, vblank,
    output reg  [7:0] r, g, b
);
    localparam [8:0] H_ACTIVE = 240, H_SYNC_START = 287, H_SYNC_END = 315, H_TOTAL = 384;
    localparam [8:0] V_ACTIVE = 208, V_SYNC_START = 227, V_SYNC_END = 230, V_TOTAL = 262;

    reg row_buffer [0:511];

    // ------------------------------------------------------------------
    // Pixel timing
    // ------------------------------------------------------------------
    localparam integer DIVIDER_BITS = $clog2(PIXEL_CLOCKS);
    reg [DIVIDER_BITS-1:0] divider;
    reg [8:0] h, v;
    always @(posedge clk) begin
        ce_pix <= divider == 0;
        divider <= divider == 0 ? DIVIDER_BITS'(PIXEL_CLOCKS - 1) : divider - 1'b1;
        if (reset)
            divider <= 0;
    end

    function automatic near(input [7:0] u, input [7:0] w);
        near = u - w <= 8'd3 || w - u <= 8'd3;
    endfunction
    wire [7:0] gx = h[7:0], gy = v[7:0];
    wire in_image = h < H_ACTIVE && v < V_ACTIVE;
    wire pointer = pointer_shown && ((gx == pointer_x && near(gy, pointer_y)) ||
                                     (gy == pointer_y && near(gx, pointer_x)));
    // The counters move on ce_pix, so the row buffer's output for the
    // current dot has settled by the next one.
    reg q;
    always @(posedge clk)
        q <= row_buffer[{gy[0], gx}];

    // A row request, made at pixel 240 of the line before the row: row 0
    // on the frame's last line, row v + 1 on lines 0-206.
    reg request;
    reg [7:0] request_row;
    always @(posedge clk) begin
        request <= 0;
        if (ce_pix) begin
            hblank <= !(h < H_ACTIVE);
            vblank <= !(v < V_ACTIVE);
            hsync <= h >= H_SYNC_START && h < H_SYNC_END;
            vsync <= v >= V_SYNC_START && v < V_SYNC_END;
            {r, g, b} <= in_image && (q == pointer) ? 24'hffffff : 24'h0;

            if (h == H_ACTIVE && (v < V_ACTIVE - 1 || v == V_TOTAL - 1)) begin
                request <= 1;
                request_row <= v == V_TOTAL - 1 ? 8'd0 : v[7:0] + 8'd1;
            end
            if (h == H_TOTAL - 1) begin
                h <= 0;
                v <= v == V_TOTAL - 1 ? 9'd0 : v + 9'd1;
            end else begin
                h <= h + 9'd1;
            end
        end
        if (reset) begin
            h <= 0;
            v <= 0;
            request <= 0;
            {hsync, vsync, hblank, vblank} <= 4'b0011;
            {r, g, b} <= 0;
        end
    end

    // ------------------------------------------------------------------
    // Fabric scanner
    // ------------------------------------------------------------------
    reg scanning;
    reg [9:0] count;

    // count runs from scan_row_start. The fetch dot runs eight dots ahead
    // of the stored dot, and a dot lasts two clocks.
    wire [9:0] from_fetch = count - 10'(LEAD - 16);
    wire [9:0] from_dot = count - 10'(LEAD);
    wire fetching = scanning && count >= 10'(LEAD - 16);
    wire showing = scanning && count >= 10'(LEAD);
    assign scan_fetch_x = from_fetch[8:1];
    assign scan_x = from_dot[8:1];
    assign scan_row_start = scanning && count == 0;
    assign scan_fetch = fetching && !from_fetch[0] && from_fetch[8:1] < 240 &&
                        from_fetch[5:1] == 0;
    assign scan_load = showing && !from_dot[0] && from_dot[5:1] == 0;
    wire store = showing && from_dot[0];

    always @(posedge clk) begin
        if (store)
            row_buffer[{scan_y[0], scan_x}] <= scan_black;
        if (scanning) begin
            count <= count + 10'd1;
            if (store && scan_x == 239)
                scanning <= 0;
        end
        if (request) begin
            scanning <= 1;
            count <= 0;
            scan_y <= request_row;
        end
        if (reset) begin
            scanning <= 0;
            count <= 0;
        end
    end
endmodule
