// Translate the Dock's I2C touch panel into the stock WikiReader CTP UART.
module primer_touch_input #(
    parameter integer CLOCK_HZ = 27000000
) (
    input  wire clk, reset, external_rx,
    input  wire scl_in, sda_in,
    output wire scl_low, sda_low, panel_reset_n, int_low,
    output wire guest_rx
);
    localparam integer BIT_CLOCKS = (CLOCK_HZ + 4800) / 9600;
    localparam integer BAUD_BITS = $clog2(BIT_CLOCKS);
    localparam [15:0] LEFT = 120, TOP = 32, RIGHT = 360, BOTTOM = 240;
    wire panel_detected, sample, contact;
    wire [15:0] panel_x, panel_y;
    reg [BAUD_BITS-1:0] baud_count;
    reg [5:0] bits_left;
    reg [59:0] serial_bits;
    reg [7:0] last_x, last_y;
    reg pressed;

    wire sending = bits_left != 0;
    wire inside_image = panel_x >= LEFT && panel_x < RIGHT &&
                        panel_y >= TOP && panel_y < BOTTOM;
    wire down = contact && inside_image;
    wire [7:0] x = down ? panel_x[7:0] - LEFT[7:0] : last_x;
    wire [7:0] y = down ? panel_y[7:0] - TOP[7:0] : last_y;

    function automatic [9:0] uart_byte(input [7:0] data);
        uart_byte = {1'b1, data, 1'b0};
    endfunction

    assign guest_rx = panel_detected ? (!sending || serial_bits[0]) : external_rx;

    primer_gt911 #(.CLOCK_HZ(CLOCK_HZ)) panel (
        .clk(clk), .reset(reset), .scl_in(scl_in), .sda_in(sda_in),
        .scl_low(scl_low), .sda_low(sda_low), .panel_reset_n(panel_reset_n), .int_low(int_low),
        .detected(panel_detected), .sample_valid(sample), .sample_ready(!sending),
        .contact(contact), .x(panel_x), .y(panel_y)
    );

    always @(posedge clk) begin
        if (reset) begin
            baud_count <= 0;
            bits_left <= 0;
            serial_bits <= '1;
            last_x <= 0;
            last_y <= 0;
            pressed <= 0;
        end else if (sending) begin
            if (baud_count != 0)
                baud_count <= baud_count - 1'b1;
            else begin
                serial_bits <= {1'b1, serial_bits[59:1]};
                bits_left <= bits_left - 1'b1;
                baud_count <= BAUD_BITS'(BIT_CLOCKS - 1);
            end
        end else if (sample && (down != pressed || (down && (x != last_x || y != last_y)))) begin
            // Firmware divides the raw CTP coordinates by two. Each
            // coordinate goes out as two seven-bit values, most significant first.
            serial_bits <= {uart_byte({7'b0, down}), uart_byte({1'b0, y[5:0], 1'b0}),
                            uart_byte({6'b0, y[7:6]}), uart_byte({1'b0, x[5:0], 1'b0}),
                            uart_byte({6'b0, x[7:6]}), uart_byte(8'haa)};
            bits_left <= 6'd60;
            baud_count <= BAUD_BITS'(BIT_CLOCKS - 1);
            last_x <= x;
            last_y <= y;
            pressed <= down;
        end
    end
endmodule
