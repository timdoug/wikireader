// The PS/2 keyboard of the OneChipBook-12: the WikiReader buttons, a
// pointer that touches the panel, and the scan codes for the keyboard port
// of the guest (wikireader_ps2_port.sv).
//
//   F1, F2, F3     the search, history and random buttons
//   F4             shows and hides the pointer
//
// While the pointer shows:
//
//   arrow keys     move it over the guest image, four dots at a press and
//                  eight at each typematic repeat
//   Enter          a touch at the pointer for as long as Enter is held;
//                  arrow keys pressed meanwhile drag the touch
//   Esc            hides the pointer
//
// Every other key goes to the guest as the scan code bytes the keyboard
// sent, and so do the arrow keys, Enter and Esc while the pointer is
// hidden. One of those six keys stays with the side that took the press
// until the release, so each side receives presses and releases in pairs.
//
// Touches go to the guest as the 9600-baud reports of the CTP
// (wikireader_ctp.sv has the format). A touch is reported when it starts,
// at each move while it lasts, and when it ends.
module onechipbook12_keyboard #(
    parameter integer CLOCK_HZ = 42954545
) (
    input  wire       clk, reset,
    input  wire       ps2_clk, ps2_data,
    output reg  [2:0] buttons,
    output wire       touch_rx,
    output reg  [7:0] pointer_x, pointer_y,
    output reg        pointer_shown,
    // A scan code byte for the guest.
    output reg        key_valid,
    output reg  [7:0] key_byte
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
    reg extended, release_code;
    wire is_button = !extended && (code == 8'h05 || code == 8'h06 || code == 8'h04);
    wire is_toggle = !extended && code == 8'h0c;
    // The keys of the pointer: up, down, left, right, Enter and Esc.
    reg [2:0] pointer_key;
    reg is_pointer_key;
    always @* begin
        is_pointer_key = 1;
        pointer_key = 0;
        case ({extended, code})
            9'h175: pointer_key = 0;
            9'h172: pointer_key = 1;
            9'h16b: pointer_key = 2;
            9'h174: pointer_key = 3;
            9'h05a: pointer_key = 4;
            9'h076: pointer_key = 5;
            default: is_pointer_key = 0;
        endcase
    end
    // Keys held down whose press moved the pointer, and whose press went
    // to the guest.
    reg [5:0] held_here, held_guest;
    reg toggle_held;
    wire here = is_pointer_key && (held_here[pointer_key] || (pointer_shown && !held_guest[pointer_key]));
    wire [7:0] step = held_here[pointer_key] ? 8'd8 : 8'd4;

    // Bytes still to send to the guest, the next one in bits 7:0.
    reg [23:0] send_bytes;
    reg [1:0] send_count;

    // The touch wanted, and a press and a release waiting to be reported.
    reg want_down, press_pending, release_pending;
    reg [7:0] want_x, want_y;

    // The state of the CTP report sender.
    wire sending, sent_down;
    wire [7:0] sent_x, sent_y;
    wire changed = want_down != sent_down || (want_down && (want_x != sent_x || want_y != sent_y));
    wire packet_start = !sending && !reset && (release_pending || press_pending || changed);
    wire next_down = release_pending ? 1'b0 : press_pending ? 1'b1 : want_down;
    wire [7:0] next_x = release_pending ? sent_x : want_x;
    wire [7:0] next_y = release_pending ? sent_y : want_y;

    always @(posedge clk) begin
        key_valid <= send_count != 0;
        key_byte <= send_bytes[7:0];
        if (send_count != 0) begin
            send_bytes <= {8'h00, send_bytes[23:8]};
            send_count <= send_count - 1'b1;
        end
        if (byte_valid) begin
            if (code == 8'he0) begin
                extended <= 1;
            end else if (code == 8'hf0) begin
                release_code <= 1;
            end else begin
                extended <= 0;
                release_code <= 0;
                if (is_button) begin
                    // F1 search (bit 1), F2 history (bit 2), F3 random (bit 0).
                    if (code == 8'h05) buttons[1] <= !release_code;
                    if (code == 8'h06) buttons[2] <= !release_code;
                    if (code == 8'h04) buttons[0] <= !release_code;
                end else if (is_toggle) begin
                    toggle_held <= !release_code;
                    if (!release_code && !toggle_held) begin
                        pointer_shown <= !pointer_shown;
                        want_down <= 0;
                    end
                end else if (here) begin
                    held_here[pointer_key] <= !release_code;
                    if (release_code) begin
                        if (pointer_key == 4)
                            want_down <= 0;
                    end else case (pointer_key)
                        0: pointer_y <= pointer_y < step ? 8'd0 : pointer_y - step;
                        1: pointer_y <= pointer_y > 8'd207 - step ? 8'd207 : pointer_y + step;
                        2: pointer_x <= pointer_x < step ? 8'd0 : pointer_x - step;
                        3: pointer_x <= pointer_x > 8'd239 - step ? 8'd239 : pointer_x + step;
                        4: if (!held_here[4] && pointer_shown) begin
                            release_pending <= want_down && !press_pending;
                            want_down <= 1;
                            press_pending <= 1;
                            want_x <= pointer_x;
                            want_y <= pointer_y;
                        end
                        default: begin
                            pointer_shown <= 0;
                            want_down <= 0;
                        end
                    endcase
                end else begin
                    if (is_pointer_key)
                        held_guest[pointer_key] <= !release_code;
                    case ({extended, release_code})
                        2'b00: begin send_bytes <= {16'h0000, code}; send_count <= 2'd1; end
                        2'b01: begin send_bytes <= {8'h00, code, 8'hf0}; send_count <= 2'd2; end
                        2'b10: begin send_bytes <= {8'h00, code, 8'he0}; send_count <= 2'd2; end
                        default: begin send_bytes <= {code, 16'hf0e0}; send_count <= 2'd3; end
                    endcase
                end
            end
        end
        if (want_down) begin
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
            held_here <= 0;
            held_guest <= 0;
            toggle_held <= 0;
            buttons <= 0;
            send_count <= 0;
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
    wikireader_ctp_sender #(.CLOCK_HZ(CLOCK_HZ)) ctp (
        .clk(clk), .reset(reset), .start(packet_start), .down(next_down), .x(next_x), .y(next_y),
        .tx(touch_rx), .sending(sending), .sent_down(sent_down), .sent_x(sent_x), .sent_y(sent_y)
    );
endmodule
