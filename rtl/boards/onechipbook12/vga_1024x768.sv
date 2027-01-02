// 1024x768 VGA output for the OneChipBook-12, the 240x208 guest image
// shown three times its size (720x624) in the middle of the screen.
//
// The pixel clock runs the VESA 1024x768 timing (1344 x 806 clocks, both
// syncs negative): 64.43 MHz gives 59.5 Hz. Each guest row is drawn on three
// lines from a two-row buffer, a dual-clock block RAM.
//
// While one row is on screen, the pixel side asks the CPU side for the next
// one with a toggle. The CPU side's wikireader_row_scanner then drives the
// fabric's scan inputs with two clocks per dot: scan_row_start, LEAD clocks for the display's
// external-memory read, then the 240 dots, each dot's colour going into the
// row buffer on its second clock. A row takes 2 * 240 + LEAD CPU clocks,
// and three lines give it about 2,700.
module onechipbook12_vga #(
    parameter integer LEAD = 128
) (
    // CPU side
    input  wire [18:0] native_base,
    output wire        native_req,
    output wire [20:0] native_line,
    output wire [2:0]  native_index,
    input  wire [1:0]  native_valid,
    input  wire [31:0] native_word,
    input  wire       clk, reset,
    output wire       scan_fetch, scan_load, scan_row_start,
    output wire [7:0] scan_fetch_x, scan_x,
    output wire [7:0] scan_y,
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

    wire wide /* verilator public_flat_rd */;
    wire q;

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

    // The seven-dot cross uses the same wrapped 8-bit distance for
    // both arms. Values 253 through 255 represent -3 through -1.
    function automatic near(input [7:0] delta);
        near = delta <= 8'd3 || delta >= 8'd253;
    endfunction
    wire [7:0] dx = gx - pointer_x;
    wire [7:0] dy = gy - pointer_y;
    wire pointer = pointer_shown && ((dx == 0 && near(dy)) || (dy == 0 && near(dx)));
    reg in_image_q, pointer_q, hs_q, vs_q;

    always @(posedge pclk) begin
        in_image_q <= wide ? h < H_ACTIVE && v < V_ACTIVE : in_image;
        pointer_q <= !wide && pointer;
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
        if (!wide && h == 0 && (v == TOP - 3 || (rows && y_sub == 0 && gy != 207))) begin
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
    always @(posedge clk)
        toggle_sync <= {toggle_sync[1:0], request_toggle};

    wire store;
    wikireader_row_scanner #(.LEAD(LEAD)) scanner (
        .clk(clk), .reset(reset), .start(toggle_sync[2] != toggle_sync[1]), .row(request_row),
        .scan_fetch(scan_fetch), .scan_load(scan_load), .scan_row_start(scan_row_start),
        .scan_fetch_x(scan_fetch_x), .scan_x(scan_x), .scan_y(scan_y), .store(store)
    );
    wikireader_video_rows rows_ram (
        .clk(clk), .reset(reset), .pclk(pclk), .preset(preset), .h(h), .v({1'b0, v}),
        .store(store), .store_addr({scan_y[0], scan_x}), .black(scan_black),
        .read_addr({gy[0], gx}), .pixel_black(q), .wide(wide),
        .native_base(native_base), .native_req(native_req), .native_line(native_line),
        .native_index(native_index), .native_valid(native_valid), .native_word(native_word)
    );
endmodule
