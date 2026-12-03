// Drive the Dock's 4.3-inch parallel RGB panel from the 27 MHz board clock.
module panel_480x272 (
    input  wire        clk,
    input  wire        reset,
    output wire        dclk,
    output reg         de,
    output reg         hs,
    output reg         vs,
    output reg         white,
    output wire [7:0]  guest_x,
    output wire [7:0]  guest_y,
    input  wire        guest_black
);
    localparam [9:0] H_SYNC = 10'd41, H_BACK = 10'd2, H_ACTIVE = 10'd480, H_FRONT = 10'd2;
    localparam [8:0] V_SYNC = 9'd10, V_BACK = 9'd2, V_ACTIVE = 9'd272, V_FRONT = 9'd2;
    localparam [9:0] H_START = H_SYNC + H_BACK, H_END = H_START + H_ACTIVE;
    localparam [8:0] V_START = V_SYNC + V_BACK, V_END = V_START + V_ACTIVE;
    localparam [9:0] LEFT = H_START + 10'd120, RIGHT = LEFT + 10'd240;
    localparam [8:0] TOP = V_START + 9'd32, BOTTOM = TOP + 9'd208;

    reg [1:0] phase;
    reg dclk_pos, dclk_neg;
    reg [9:0] h;
    reg [8:0] v;
    wire inside_guest = h >= LEFT && h < RIGHT && v >= TOP && v < BOTTOM;
    assign guest_x = h[7:0] - LEFT[7:0];
    assign guest_y = v[7:0] - TOP[7:0];
    // RGB and sync outputs are stable a full system cycle before DCLK rises.
    // Two clock edges give the divide-by-three output an even duty cycle.
    assign dclk = dclk_pos | dclk_neg;
    always @(negedge clk)
        dclk_neg <= dclk_pos;

    always @(posedge clk) begin
        if (reset) begin
            phase <= 0;
            dclk_pos <= 1'b0;
            h <= 0;
            v <= 0;
            de <= 1'b0;
            hs <= 1'b0;
            vs <= 1'b0;
            white <= 1'b0;
        end else begin
            dclk_pos <= phase == 2;
            if (phase == 1) begin
                de <= h >= H_START && h < H_END && v >= V_START && v < V_END;
                hs <= h >= H_SYNC;
                vs <= v >= V_SYNC;
                white <= inside_guest && !guest_black;
            end
            if (phase == 2) begin
                phase <= 0;
                if (h == H_END + H_FRONT - 10'd1) begin
                    h <= 0;
                    v <= v == V_END + V_FRONT - 9'd1 ? 9'd0 : v + 9'd1;
                end else begin
                    h <= h + 10'd1;
                end
            end else begin
                phase <= phase + 2'd1;
            end
        end
    end
endmodule
