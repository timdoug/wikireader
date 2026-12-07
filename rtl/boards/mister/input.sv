// MiSTer input as the WikiReader's buttons and touch panel. Keyboard,
// mouse and joystick events come from hps_io.
//
// Keyboard (scan code set 2 in the ps2_key format of hps_io):
//   F1, F2, F3     the search, history and random buttons
//   A-Z, Space     a tap on that key of the reader's on-screen keyboard
//   Backspace      a tap on the on-screen keyboard's backspace key
//   arrow keys     move the pointer four dots a step
//   Enter          a touch at the pointer for as long as Enter is held
//   Esc            hides the pointer until it moves again
// Mouse: moves the pointer, half a dot a count; the left button touches.
// Joystick: the d-pad moves the pointer one dot each 16 ms; button 1
// touches, buttons 2-4 are the search, history and random buttons.
//
// Touches go to the guest as the CTP's 9600-baud reports (the format is
// in the Primer's touch_input.sv). A touch is reported when it starts and
// ends, and at each move while it lasts. A pointer touch follows the pointer.
module mister_input #(
    parameter integer CLOCK_HZ = 60000000
) (
    input  wire        clk, reset,
    input  wire [10:0] ps2_key,
    input  wire [24:0] ps2_mouse,
    input  wire [31:0] joystick,
    output wire [2:0]  buttons,
    output wire        touch_rx,
    output reg  [7:0]  pointer_x, pointer_y,
    output reg         pointer_shown
);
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

    // ------------------------------------------------------------------
    // Events
    // ------------------------------------------------------------------
    reg key_toggle, mouse_toggle;
    wire key_event = ps2_key[10] != key_toggle;
    wire mouse_event = ps2_mouse[24] != mouse_toggle;
    wire pressed = ps2_key[9];
    wire extended = ps2_key[8];
    wire [7:0] code = ps2_key[7:0];
    wire [16:0] tap = key_tap(code);

    reg [2:0] key_buttons;
    assign buttons = key_buttons | {joystick[6], joystick[5], joystick[7]};

    // The pointer in half dots, so that a mouse count moves half a dot.
    reg [8:0] half_x, half_y;
    wire signed [9:0] mouse_dx = {ps2_mouse[4], ps2_mouse[4], ps2_mouse[15:8]};
    wire signed [9:0] mouse_dy = {ps2_mouse[5], ps2_mouse[5], ps2_mouse[23:16]};
    function automatic [8:0] clamp(input signed [11:0] value, input [8:0] limit);
        clamp = value < 0 ? 9'd0 : value > $signed({3'b0, limit}) ? limit : value[8:0];
    endfunction
    always @*
        {pointer_x, pointer_y} = {half_x[8:1], half_y[8:1]};

    // The d-pad steps once each 16 ms while held.
    localparam integer STEP_CLOCKS = CLOCK_HZ / 62;
    localparam integer STEP_BITS = $clog2(STEP_CLOCKS);
    reg [STEP_BITS-1:0] step_count;
    wire step = step_count == 0;
    wire [3:0] dpad = joystick[3:0];

    reg [7:0] held_key;
    reg enter_held, mouse_left;
    wire pointer_touch = enter_held || mouse_left || joystick[4];
    reg pointer_touch_q, touch_follows_pointer;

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

    always @(posedge clk) begin
        key_toggle <= ps2_key[10];
        mouse_toggle <= ps2_mouse[24];
        pointer_touch_q <= pointer_touch;
        step_count <= step ? STEP_BITS'(STEP_CLOCKS - 1) : step_count - 1'b1;

        if (key_event) begin
            if (!extended && (code == 8'h05 || code == 8'h06 || code == 8'h04)) begin
                // F1 search (bit 1), F2 history (bit 2), F3 random (bit 0).
                if (code == 8'h05) key_buttons[1] <= pressed;
                if (code == 8'h06) key_buttons[2] <= pressed;
                if (code == 8'h04) key_buttons[0] <= pressed;
            end else if (!extended && tap[16]) begin
                if (!pressed) begin
                    if (held_key == code) begin
                        held_key <= 0;
                        want_down <= 0;
                    end
                end else if (held_key != code) begin
                    // A key pressed before the last touch ends ends that
                    // touch first.
                    release_pending <= want_down && !press_pending;
                    held_key <= code;
                    touch_follows_pointer <= 0;
                    want_down <= 1;
                    press_pending <= 1;
                    want_x <= tap[15:8];
                    want_y <= tap[7:0];
                end
            end else if (code == 8'h5a) begin
                enter_held <= pressed;
            end else if (!extended && code == 8'h76) begin
                if (pressed)
                    pointer_shown <= 0;
            end else if (extended && pressed &&
                         (code == 8'h75 || code == 8'h72 || code == 8'h6b || code == 8'h74)) begin
                pointer_shown <= 1;
                case (code)
                    8'h75: half_y <= clamp($signed({3'b0, half_y}) - 12'sd8, 9'd415);
                    8'h72: half_y <= clamp($signed({3'b0, half_y}) + 12'sd8, 9'd415);
                    8'h6b: half_x <= clamp($signed({3'b0, half_x}) - 12'sd8, 9'd479);
                    default: half_x <= clamp($signed({3'b0, half_x}) + 12'sd8, 9'd479);
                endcase
            end
        end

        if (mouse_event) begin
            mouse_left <= ps2_mouse[0];
            if (ps2_mouse[15:8] != 0 || ps2_mouse[23:16] != 0) begin
                pointer_shown <= 1;
                // Mouse Y counts up the screen.
                half_x <= clamp($signed({3'b0, half_x}) + 12'(mouse_dx), 9'd479);
                half_y <= clamp($signed({3'b0, half_y}) - 12'(mouse_dy), 9'd415);
            end
        end else if (step && dpad != 0) begin
            pointer_shown <= 1;
            if (dpad[0]) half_x <= clamp($signed({3'b0, half_x}) + 12'sd2, 9'd479);
            if (dpad[1]) half_x <= clamp($signed({3'b0, half_x}) - 12'sd2, 9'd479);
            if (dpad[2]) half_y <= clamp($signed({3'b0, half_y}) + 12'sd2, 9'd415);
            if (dpad[3]) half_y <= clamp($signed({3'b0, half_y}) - 12'sd2, 9'd415);
        end

        if (pointer_touch && !pointer_touch_q) begin
            release_pending <= want_down && !press_pending;
            held_key <= 0;
            touch_follows_pointer <= 1;
            want_down <= 1;
            press_pending <= 1;
            want_x <= pointer_x;
            want_y <= pointer_y;
        end else if (pointer_touch && touch_follows_pointer) begin
            want_x <= pointer_x;
            want_y <= pointer_y;
        end else if (!pointer_touch && pointer_touch_q && touch_follows_pointer) begin
            touch_follows_pointer <= 0;
            want_down <= 0;
        end

        if (packet_start) begin
            if (release_pending)
                release_pending <= 0;
            else
                press_pending <= 0;
        end
        if (reset) begin
            held_key <= 0;
            enter_held <= 0;
            mouse_left <= 0;
            pointer_touch_q <= 0;
            touch_follows_pointer <= 0;
            key_buttons <= 0;
            want_down <= 0;
            press_pending <= 0;
            release_pending <= 0;
            half_x <= 240;
            half_y <= 208;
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
