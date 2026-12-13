// Drives the fabric's display scanner inputs (wikireader_fabric.sv) for one
// guest row, row, on each start: scan_row_start, LEAD clocks for the
// display's external-memory read, then the 240 dots at two clocks a dot.
// store marks each dot's second clock, when scan_black holds the colour of
// the dot at scan_x on row scan_y. A row takes 2 * 240 + LEAD clocks.
module wikireader_row_scanner #(
    parameter integer LEAD = 128
) (
    input  wire       clk, reset,
    input  wire       start,
    input  wire [7:0] row,
    output wire       scan_fetch, scan_load, scan_row_start,
    output wire [7:0] scan_fetch_x, scan_x,
    output reg  [7:0] scan_y,
    output wire       store
);
    reg scanning;
    reg [9:0] count;

    // count runs from scan_row_start. The fetch dot runs eight dots ahead
    // of the stored dot, and a dot lasts two clocks.
    wire [9:0] from_fetch = count - 10'(LEAD - 16);
    wire [9:0] from_dot = count - 10'(LEAD);
    wire fetching = scanning && count >= 10'(LEAD - 16);
    wire showing = scanning && count >= 10'(LEAD);
    assign scan_fetch_x = from_fetch[8:1];
    assign scan_x = from_dot[8:1];
    assign scan_row_start = scanning && count == 0;
    assign scan_fetch = fetching && !from_fetch[0] && from_fetch[8:1] < 240 &&
                        from_fetch[5:1] == 0;
    assign scan_load = showing && !from_dot[0] && from_dot[5:1] == 0;
    assign store = showing && from_dot[0];

    always @(posedge clk) begin
        if (scanning) begin
            count <= count + 10'd1;
            if (store && scan_x == 239)
                scanning <= 0;
        end
        if (start) begin
            scanning <= 1;
            count <= 0;
            scan_y <= row;
        end
        if (reset) begin
            scanning <= 0;
            count <= 0;
        end
    end
endmodule
