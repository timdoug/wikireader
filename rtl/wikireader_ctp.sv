// The WikiReader's touch panel as the guest receives it: the CTP's
// 9600-baud UART reports, and the positions of the reader's on-screen
// keyboard keys for keyboards that tap them.

// Sends one CTP report of down, x and y for each start while sending is
// low. A report is six bytes: 0xaa, then x and y each doubled as two
// seven-bit values, most significant first, then the touch state. The
// firmware halves the raw CTP coordinates, so x and y are guest dots.
// sent_down, sent_x and sent_y hold the last report's values.
module wikireader_ctp_sender #(
    parameter integer CLOCK_HZ = 60000000
) (
    input  wire       clk, reset,
    input  wire       start, down,
    input  wire [7:0] x, y,
    output wire       tx, sending,
    output reg        sent_down,
    output reg  [7:0] sent_x, sent_y
);
    localparam integer BIT_CLOCKS = (CLOCK_HZ + 4800) / 9600;
    localparam integer BAUD_BITS = $clog2(BIT_CLOCKS);
    reg [BAUD_BITS-1:0] baud_count;
    reg [5:0] bits_left;
    reg [59:0] serial_bits;
    assign sending = bits_left != 0;
    assign tx = !sending || serial_bits[0];

    function automatic [9:0] uart_byte(input [7:0] data);
        uart_byte = {1'b1, data, 1'b0};
    endfunction

    always @(posedge clk) begin
        if (sending) begin
            if (baud_count != 0) begin
                baud_count <= baud_count - 1'b1;
            end else begin
                serial_bits <= {1'b1, serial_bits[59:1]};
                bits_left <= bits_left - 1'b1;
                baud_count <= BAUD_BITS'(BIT_CLOCKS - 1);
            end
        end else if (start) begin
            serial_bits <= {uart_byte({7'b0, down}), uart_byte({1'b0, y[5:0], 1'b0}),
                            uart_byte({6'b0, y[7:6]}), uart_byte({1'b0, x[5:0], 1'b0}),
                            uart_byte({6'b0, x[7:6]}), uart_byte(8'haa)};
            bits_left <= 6'd60;
            baud_count <= BAUD_BITS'(BIT_CLOCKS - 1);
            sent_down <= down;
            sent_x <= x;
            sent_y <= y;
        end
        if (reset) begin
            bits_left <= 0;
            baud_count <= 0;
            serial_bits <= '1;
            sent_down <= 0;
            sent_x <= 0;
            sent_y <= 0;
        end
    end
endmodule

// The on-screen keyboard key for a PS/2 scan code (set 2, unextended):
// found for A-Z, Space and Backspace, with the key's centre at x, y. The
// keys sit in ten columns on a 24-dot pitch centred at x = 12 + 24 *
// column, in rows centred at y = 139, 168 and 195.
module wikireader_key_tap (
    input  wire [7:0] code,
    output reg        found,
    output wire [7:0] x, y
);
    reg [3:0] column;
    reg [1:0] row;
    always @* begin
        found = 1;
        row = 0;
        column = 0;
        case (code)
            8'h15: column = 0; 8'h1d: column = 1; 8'h24: column = 2; 8'h2d: column = 3;
            8'h2c: column = 4; 8'h35: column = 5; 8'h3c: column = 6; 8'h43: column = 7;
            8'h44: column = 8; 8'h4d: column = 9;
            8'h1c: begin row = 1; column = 0; end
            8'h1b: begin row = 1; column = 1; end
            8'h23: begin row = 1; column = 2; end
            8'h2b: begin row = 1; column = 3; end
            8'h34: begin row = 1; column = 4; end
            8'h33: begin row = 1; column = 5; end
            8'h3b: begin row = 1; column = 6; end
            8'h42: begin row = 1; column = 7; end
            8'h4b: begin row = 1; column = 8; end
            8'h66: begin row = 1; column = 9; end
            8'h1a: begin row = 2; column = 0; end
            8'h22: begin row = 2; column = 1; end
            8'h21: begin row = 2; column = 2; end
            8'h2a: begin row = 2; column = 3; end
            8'h32: begin row = 2; column = 6; end
            8'h31: begin row = 2; column = 7; end
            8'h3a: begin row = 2; column = 8; end
            8'h29: begin row = 2; column = 4; end
            default: found = 0;
        endcase
    end
    assign x = code == 8'h29 ? 8'd120 : 8'd12 + 8'd24 * {4'b0, column};
    assign y = row == 0 ? 8'd139 : row == 1 ? 8'd168 : 8'd195;
endmodule
