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
// in wikireader_ctp.sv). A touch is reported when it starts and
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

    // ------------------------------------------------------------------
    // Events
    // ------------------------------------------------------------------
    reg key_toggle, mouse_toggle;
    wire key_event = ps2_key[10] != key_toggle;
    wire mouse_event = ps2_mouse[24] != mouse_toggle;
    wire pressed = ps2_key[9];
    wire extended = ps2_key[8];
    wire [7:0] code = ps2_key[7:0];
    wire tap_found;
    wire [7:0] tap_x, tap_y;
    wikireader_key_tap key_tap (.code(code), .found(tap_found), .x(tap_x), .y(tap_y));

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

    // The CTP report sender's state.
    wire sending, sent_down;
    wire [7:0] sent_x, sent_y;
    wire changed = want_down != sent_down || (want_down && (want_x != sent_x || want_y != sent_y));
    wire packet_start = !sending && !reset && (release_pending || press_pending || changed);
    wire next_down = release_pending ? 1'b0 : press_pending ? 1'b1 : want_down;
    wire [7:0] next_x = release_pending ? sent_x : want_x;
    wire [7:0] next_y = release_pending ? sent_y : want_y;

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
            end else if (!extended && tap_found) begin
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
                    want_x <= tap_x;
                    want_y <= tap_y;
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
    wikireader_ctp_sender #(.CLOCK_HZ(CLOCK_HZ)) ctp (
        .clk(clk), .reset(reset), .start(packet_start), .down(next_down), .x(next_x), .y(next_y),
        .tx(touch_rx), .sending(sending), .sent_down(sent_down), .sent_x(sent_x), .sent_y(sent_y)
    );
endmodule
