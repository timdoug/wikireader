// The OneChipBook-12's PS/2 keyboard as the WikiReader's buttons and touch
// panel.
//
//   F1, F2, F3     the search, history and random buttons
//   A-Z, Space     a tap on that key of the reader's on-screen keyboard
//   Backspace      a tap on the on-screen keyboard's backspace key
//   arrow keys     move a pointer over the guest image, four dots a step
//   Enter          a touch at the pointer for as long as Enter is held;
//                  arrow keys pressed meanwhile drag the touch
//   Esc            hides the pointer until the next arrow key
//
// Touches go to the guest as the CTP's 9600-baud reports (touch_input.sv
// has the format). A touch is reported at its start and its end, and at
// each move while it lasts.
module onechipbook12_keyboard #(
    parameter integer CLOCK_HZ = 42954545
) (
    input  wire       clk, reset,
    input  wire       ps2_clk, ps2_data,
    output reg  [2:0] buttons,
    output wire       touch_rx,
    output reg  [7:0] pointer_x, pointer_y,
    output reg        pointer_shown
);
    // ------------------------------------------------------------------
    // PS/2 receiver
    // ------------------------------------------------------------------
    // The clock line is filtered over eight samples. A frame is a start
    // bit, eight data bits from bit 0, odd parity and a stop bit, each
    // read on a falling clock edge. A gap of 100 us inside a frame
    // restarts it.
    localparam integer GAP_CLOCKS = CLOCK_HZ / 10000;
    reg [2:0] clk_sync, data_sync;
    reg [7:0] clk_history;
    reg clk_level;
    reg [3:0] bit_count;
    reg [10:0] frame;
    reg [$clog2(GAP_CLOCKS + 1)-1:0] gap;
    reg byte_valid;
    reg [7:0] code;
    always @(posedge clk) begin
        clk_sync <= {clk_sync[1:0], ps2_clk};
        data_sync <= {data_sync[1:0], ps2_data};
        clk_history <= {clk_history[6:0], clk_sync[2]};
        byte_valid <= 0;
        if (gap != 0)
            gap <= gap - 1'b1;
        else
            bit_count <= 0;
        if (clk_history == 8'h00 && clk_level) begin
            clk_level <= 0;
            gap <= GAP_CLOCKS[$bits(gap)-1:0];
            frame <= {data_sync[2], frame[10:1]};
            if (bit_count == 10) begin
                bit_count <= 0;
                // Before the stop bit shifts in, frame[1] holds the start
                // bit, frame[9:2] the data and frame[10] the parity.
                if (!frame[1] && data_sync[2] && ^frame[10:2]) begin
                    byte_valid <= 1;
                    code <= frame[9:2];
                end
            end else begin
                bit_count <= bit_count + 1'b1;
            end
        end else if (clk_history == 8'hff) begin
            clk_level <= 1;
        end
        if (reset) begin
            clk_level <= 1;
            bit_count <= 0;
            gap <= 0;
        end
    end

    // ------------------------------------------------------------------
    // Scan code set 2
    // ------------------------------------------------------------------
    // Reader keyboard keys: ten columns on a 24-dot pitch centred at
    // x = 12 + 24 * column, rows centred at y = 139, 168 and 195.
    function automatic [16:0] key_tap(input [7:0] c);
        reg [3:0] column;
        reg [1:0] row;
        reg found;
        begin
            found = 1;
            row = 0;
            column = 0;
            case (c)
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
            key_tap = {found,
                       c == 8'h29 ? 8'd120 : 8'd12 + 8'd24 * {4'b0, column},
                       row == 0 ? 8'd139 : row == 1 ? 8'd168 : 8'd195};
        end
    endfunction

    reg extended, release_code;
    reg [8:0] held_key;
    reg enter_held;

    // Touch wanted: a press waiting to be reported, and the touch's state.
    reg want_down, press_pending, release_pending;
    reg [7:0] want_x, want_y;

    // CTP report sender state (see below).
    localparam integer BIT_CLOCKS = (CLOCK_HZ + 4800) / 9600;
    localparam integer BAUD_BITS = $clog2(BIT_CLOCKS);
    reg [BAUD_BITS-1:0] baud_count;
    reg [5:0] bits_left;
    reg [59:0] serial_bits;
    reg sent_down;
    reg [7:0] sent_x, sent_y;
    wire sending = bits_left != 0;
    wire changed = want_down != sent_down || (want_down && (want_x != sent_x || want_y != sent_y));
    wire packet_start = !sending && !reset && (release_pending || press_pending || changed);
    wire next_down = release_pending ? 1'b0 : press_pending ? 1'b1 : want_down;
    wire [7:0] next_x = release_pending ? sent_x : want_x;
    wire [7:0] next_y = release_pending ? sent_y : want_y;
    assign touch_rx = !sending || serial_bits[0];

    wire [16:0] tap = key_tap(code);
    wire [8:0] key = {extended, code};
    always @(posedge clk) begin
        if (byte_valid) begin
            if (code == 8'he0) begin
                extended <= 1;
            end else if (code == 8'hf0) begin
                release_code <= 1;
            end else begin
                extended <= 0;
                release_code <= 0;
                if (!extended && (code == 8'h05 || code == 8'h06 || code == 8'h04)) begin
                    // F1 search (bit 1), F2 history (bit 2), F3 random (bit 0).
                    if (code == 8'h05) buttons[1] <= !release_code;
                    if (code == 8'h06) buttons[2] <= !release_code;
                    if (code == 8'h04) buttons[0] <= !release_code;
                end else if (!extended && tap[16]) begin
                    if (release_code) begin
                        if (held_key == key) begin
                            held_key <= 0;
                            want_down <= 0;
                        end
                    end else if (held_key != key) begin
                        // A key pressed before the last one's release ends
                        // the last touch first.
                        release_pending <= want_down && !press_pending;
                        held_key <= key;
                        want_down <= 1;
                        press_pending <= 1;
                        want_x <= tap[15:8];
                        want_y <= tap[7:0];
                    end
                end else if (code == 8'h5a) begin
                    if (release_code) begin
                        enter_held <= 0;
                        want_down <= 0;
                    end else if (!enter_held) begin
                        release_pending <= want_down && !press_pending;
                        enter_held <= 1;
                        held_key <= 0;
                        want_down <= 1;
                        press_pending <= 1;
                        want_x <= pointer_x;
                        want_y <= pointer_y;
                    end
                end else if (!extended && code == 8'h76) begin
                    if (!release_code)
                        pointer_shown <= 0;
                end else if (extended && !release_code &&
                             (code == 8'h75 || code == 8'h72 || code == 8'h6b || code == 8'h74)) begin
                    pointer_shown <= 1;
                    case (code)
                        8'h75: pointer_y <= pointer_y < 4 ? 8'd0 : pointer_y - 8'd4;
                        8'h72: pointer_y <= pointer_y > 203 ? 8'd207 : pointer_y + 8'd4;
                        8'h6b: pointer_x <= pointer_x < 4 ? 8'd0 : pointer_x - 8'd4;
                        default: pointer_x <= pointer_x > 235 ? 8'd239 : pointer_x + 8'd4;
                    endcase
                end
            end
        end
        if (enter_held) begin
            want_x <= pointer_x;
            want_y <= pointer_y;
        end
        if (packet_start) begin
            if (release_pending)
                release_pending <= 0;
            else
                press_pending <= 0;
        end
        if (reset) begin
            extended <= 0;
            release_code <= 0;
            held_key <= 0;
            enter_held <= 0;
            buttons <= 0;
            want_down <= 0;
            press_pending <= 0;
            release_pending <= 0;
            pointer_x <= 120;
            pointer_y <= 104;
            pointer_shown <= 0;
        end
    end

    // ------------------------------------------------------------------
    // CTP reports
    // ------------------------------------------------------------------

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
        end else if (packet_start) begin
            serial_bits <= {uart_byte({7'b0, next_down}), uart_byte({1'b0, next_y[5:0], 1'b0}),
                            uart_byte({6'b0, next_y[7:6]}), uart_byte({1'b0, next_x[5:0], 1'b0}),
                            uart_byte({6'b0, next_x[7:6]}), uart_byte(8'haa)};
            bits_left <= 6'd60;
            baud_count <= BAUD_BITS'(BIT_CLOCKS - 1);
            sent_down <= next_down;
            sent_x <= next_x;
            sent_y <= next_y;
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
