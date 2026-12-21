// The USB mouse (usb_host.sv) as the WikiReader touch panel and buttons.
// A mouse count moves the pointer half a guest dot. The left button
// touches at the pointer, the right button holds the history button and
// the middle button holds the search button. Touches go to the guest as the
// CTP reports in wikireader_ctp.sv: one when a touch starts and ends, and
// one at each move while it lasts. The pointer is shown from the first
// move after the mouse attaches until it detaches.
//
// press is high for a clock when a report presses a button.
//
// report_toggle changes once a report on the USB clock, and buttons, dx and
// dy hold from that change to the next report, at least a millisecond
// later. pointer_toggle changes once each time half_x, half_y or shown
// change, for the video clock to take them.
module primer_usb_pointer #(
    parameter integer CLOCK_HZ = 60000000
) (
    input  wire       clk, reset,
    input  wire       report_toggle, attached,
    input  wire [2:0] mouse_buttons,
    input  wire [7:0] dx, dy,
    output wire       touch_rx,
    output wire [2:0] buttons,
    output reg  [8:0] half_x, half_y,
    output reg        shown,
    output reg        pointer_toggle,
    output reg        press
);
    reg [2:0] report_sync;
    reg [1:0] attached_sync;
    wire report = report_sync[2] != report_sync[1];
    wire present = attached_sync[1];
    reg [2:0] held;
    // Search is bit 1 and history bit 2; mouse buttons are left, right and
    // middle from bit 0.
    assign buttons = {held[1], held[2], 1'b0};

    function automatic [8:0] clamp(input signed [10:0] value, input [8:0] limit);
        clamp = value < 0 ? 9'd0 : value > $signed({2'b0, limit}) ? limit : value[8:0];
    endfunction

    // A press waiting to be reported, so that a click shorter than a
    // report still touches.
    reg press_pending;
    wire sending, sent_down;
    wire [7:0] sent_x, sent_y;
    wire [7:0] x = half_x[8:1], y = half_y[8:1];
    wire changed = held[0] != sent_down || (held[0] && (x != sent_x || y != sent_y));
    wire start = !sending && !reset && (press_pending || changed);

    always @(posedge clk) begin
        press <= 0;
        report_sync <= {report_sync[1:0], report_toggle};
        attached_sync <= {attached_sync[0], attached};
        if (start)
            press_pending <= 0;
        if (!present) begin
            held <= 0;
            if (shown)
                pointer_toggle <= !pointer_toggle;
            shown <= 0;
        end else if (report) begin
            held <= mouse_buttons;
            press <= (mouse_buttons & ~held) != 0;
            if (mouse_buttons[0] && !held[0])
                press_pending <= 1;
            if (dx != 0 || dy != 0) begin
                half_x <= clamp($signed({2'b0, half_x}) + 11'($signed(dx)), 9'd479);
                half_y <= clamp($signed({2'b0, half_y}) + 11'($signed(dy)), 9'd415);
                shown <= 1;
                pointer_toggle <= !pointer_toggle;
            end
        end
        if (reset) begin
            report_sync <= 0;
            attached_sync <= 0;
            held <= 0;
            press_pending <= 0;
            half_x <= 240;
            half_y <= 208;
            shown <= 0;
            pointer_toggle <= 0;
            press <= 0;
        end
    end

    wikireader_ctp_sender #(.CLOCK_HZ(CLOCK_HZ)) ctp (
        .clk(clk), .reset(reset), .start(start), .down(press_pending || held[0]), .x(x), .y(y),
        .tx(touch_rx), .sending(sending), .sent_down(sent_down), .sent_x(sent_x), .sent_y(sent_y)
    );
endmodule
