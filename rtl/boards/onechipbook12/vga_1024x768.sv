// 1024x768 VGA output for the OneChipBook-12, the 240x208 guest image
// shown three times its size (720x624) in the middle of the screen.
//
// The pixel clock runs the VESA 1024x768 timing (1344 x 806 clocks, both
// syncs negative): 64.43 MHz gives 59.5 Hz. Each guest row is drawn on three
// lines from a two-row buffer, a dual-clock block RAM.
//
// While one row is on screen, the pixel side asks the CPU side for the next
// one with a toggle. The CPU side then drives the fabric's scan inputs
// with two clocks per dot: scan_row_start, LEAD clocks for the display's
// external-memory read, then the 240 dots, each dot's colour going into the
// row buffer on its second clock. A row takes 2 * 240 + LEAD CPU clocks,
// and three lines give it about 2,700.
module onechipbook12_vga #(
    parameter integer LEAD = 128
) (
    // CPU side
    input  wire       clk, reset,
    output wire       scan_fetch, scan_load, scan_row_start,
    output wire [7:0] scan_fetch_x, scan_x,
    output reg  [7:0] scan_y,
    input  wire       scan_black,
    // The keyboard's pointer, drawn inverted as a cross seven dots wide.
    input  wire [7:0] pointer_x, pointer_y,
    input  wire       pointer_shown,

    // Pixel side
    input  wire       pclk,
    output reg        vga_hs, vga_vs,
    output reg  [5:0] vga_r, vga_g, vga_b
);
    localparam [10:0] H_ACTIVE = 1024, H_SYNC_START = 1048, H_SYNC_END = 1184, H_TOTAL = 1344;
    localparam [9:0] V_ACTIVE = 768, V_SYNC_START = 771, V_SYNC_END = 777, V_TOTAL = 806;
    localparam [10:0] LEFT = 152, RIGHT = LEFT + 720;
    localparam [9:0] TOP = 72, BOTTOM = TOP + 624;

    reg row_buffer [0:511];

    // ------------------------------------------------------------------
    // Pixel side
    // ------------------------------------------------------------------
    reg [2:0] preset_sync = 3'b111;
    wire preset = preset_sync[2];
    always @(posedge pclk)
        preset_sync <= {preset_sync[1:0], reset};

    reg [10:0] h;
    reg [9:0] v;
    reg [1:0] x_sub, y_sub;
    reg [7:0] gx, gy;
    reg request_toggle;
    reg [7:0] request_row;
    wire rows = v >= TOP && v < BOTTOM;
    wire in_image = rows && h >= LEFT && h < RIGHT;

    function automatic near(input [7:0] a, input [7:0] b);
        near = a - b <= 8'd3 || b - a <= 8'd3;
    endfunction
    wire pointer = pointer_shown && ((gx == pointer_x && near(gy, pointer_y)) ||
                                     (gy == pointer_y && near(gx, pointer_x)));
    reg q, in_image_q, pointer_q, hs_q, vs_q;
    always @(posedge pclk)
        q <= row_buffer[{gy[0], gx}];

    always @(posedge pclk) begin
        in_image_q <= in_image;
        pointer_q <= pointer;
        hs_q <= !(h >= H_SYNC_START && h < H_SYNC_END);
        vs_q <= !(v >= V_SYNC_START && v < V_SYNC_END);
        vga_hs <= hs_q;
        vga_vs <= vs_q;
        {vga_r, vga_g, vga_b} <= in_image_q && (q == pointer_q) ? 18'h3ffff : 18'h0;

        if (h == H_TOTAL - 1) begin
            h <= 0;
            v <= v == V_TOTAL - 1 ? 10'd0 : v + 10'd1;
            // Guest row and its line within the three.
            if (v == TOP - 1) begin
                gy <= 0;
                y_sub <= 0;
            end else if (y_sub == 2) begin
                y_sub <= 0;
                gy <= gy + 8'd1;
            end else begin
                y_sub <= y_sub + 2'd1;
            end
        end else begin
            h <= h + 11'd1;
        end
        if (h == LEFT - 1) begin
            gx <= 0;
            x_sub <= 0;
        end else if (x_sub == 2) begin
            x_sub <= 0;
            gx <= gx + 8'd1;
        end else begin
            x_sub <= x_sub + 2'd1;
        end

        // Ask for row 0 three lines ahead of the image, and for each next
        // row at the start of the current row's first line.
        if (h == 0 && (v == TOP - 3 || (rows && y_sub == 0 && gy != 207))) begin
            request_toggle <= !request_toggle;
            request_row <= v == TOP - 3 ? 8'd0 : gy + 8'd1;
        end

        if (preset) begin
            h <= 0;
            v <= 0;
            gx <= 0;
            gy <= 0;
            x_sub <= 0;
            y_sub <= 0;
            request_toggle <= 0;
            request_row <= 0;
            vga_hs <= 1;
            vga_vs <= 1;
            {vga_r, vga_g, vga_b} <= 0;
        end
    end

    // ------------------------------------------------------------------
    // CPU side
    // ------------------------------------------------------------------
    reg [2:0] toggle_sync;
    reg scanning;
    reg [9:0] count;
    always @(posedge clk)
        toggle_sync <= {toggle_sync[1:0], request_toggle};

    // count runs from scan_row_start. The fetch dot runs eight dots ahead
    // of the shown dot, and a dot lasts two clocks.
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
        if (toggle_sync[2] != toggle_sync[1]) begin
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
