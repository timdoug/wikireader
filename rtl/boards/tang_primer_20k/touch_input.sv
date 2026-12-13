// Translate the Dock's I2C touch panel into the stock WikiReader CTP UART.
module primer_touch_input #(
    parameter integer CLOCK_HZ = 27000000
) (
    input  wire clk, reset, external_rx,
    input  wire scl_in, sda_in,
    output wire scl_low, sda_low, panel_reset_n, int_low,
    output wire guest_rx
);
    localparam [15:0] LEFT = 120, TOP = 32, RIGHT = 360, BOTTOM = 240;
    wire panel_detected, sample, contact;
    wire [15:0] panel_x, panel_y;
    wire sending, pressed, tx;
    wire [7:0] last_x, last_y;

    wire inside_image = panel_x >= LEFT && panel_x < RIGHT &&
                        panel_y >= TOP && panel_y < BOTTOM;
    wire down = contact && inside_image;
    wire [7:0] x = down ? panel_x[7:0] - LEFT[7:0] : last_x;
    wire [7:0] y = down ? panel_y[7:0] - TOP[7:0] : last_y;

    assign guest_rx = panel_detected ? tx : external_rx;

    primer_gt911 #(.CLOCK_HZ(CLOCK_HZ)) panel (
        .clk(clk), .reset(reset), .scl_in(scl_in), .sda_in(sda_in),
        .scl_low(scl_low), .sda_low(sda_low), .panel_reset_n(panel_reset_n), .int_low(int_low),
        .detected(panel_detected), .sample_valid(sample), .sample_ready(!sending),
        .contact(contact), .x(panel_x), .y(panel_y)
    );

    wikireader_ctp_sender #(.CLOCK_HZ(CLOCK_HZ)) ctp (
        .clk(clk), .reset(reset),
        .start(sample && (down != pressed || (down && (x != last_x || y != last_y)))),
        .down(down), .x(x), .y(y), .tx(tx), .sending(sending),
        .sent_down(pressed), .sent_x(last_x), .sent_y(last_y)
    );
endmodule
