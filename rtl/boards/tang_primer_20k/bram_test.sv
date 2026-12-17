// Check block RAM initial contents on the board. Read the 64 KiB boot flash
// image through the same page map and payload ROM as the WikiReader build
// and print a Fletcher-16 pair for each 256-byte page over the Dock serial
// port at 57600 baud, 8N1: "pp aaaabbbb". bram_check.py compares the lines
// with the checksums of the flash image file. LED 0 lights when the dump is
// complete. S0 repeats it.
module primer_bram_test #(
    parameter integer BAUD_DIV = 469        // 27 MHz / 57600
) (
    input  wire       clk, reset_n,
    output wire [1:0] led_n,
    output wire       uart_tx
);
    reg [7:0] page_map [0:255];
    initial $readmemh("build/primer-stock/flash-map.hex", page_map);

    reg [15:0] address = 0;
    wire [7:0] page = page_map[address[15:8]];
    wire [6:0] page_index = page[6:0] - 1'b1;
    wire [7:0] data;
    wikireader_flash_payload payload (
        .clk(clk), .address({page_index, address[7:0]}), .data(data)
    );

    function automatic [7:0] hex(input [3:0] n);
        hex = n < 10 ? "0" + n : "a" + n - 10;
    endfunction

    reg [1:0] reset_pipe = 2'b11;
    always @(posedge clk) reset_pipe <= {reset_pipe[0], !reset_n};
    wire reset = reset_pipe[1];

    // A line is right-aligned in msg; leading zero bytes are skipped.
    reg [8*13-1:0] msg = 0;
    reg [3:0] msg_left = 0;
    reg [8:0] baud = 0;
    reg [9:0] tx_shift = 10'h3ff;
    reg [3:0] tx_bits = 0;
    assign uart_tx = tx_shift[0];
    wire printing = msg_left != 0 || tx_bits != 0;

    localparam [1:0] ISSUE = 0, SUM = 1, REPORT = 2, DONE = 3;
    reg [1:0] state = ISSUE;
    reg erased = 0;
    reg [15:0] sum_a = 0, sum_b = 0;
    reg [7:0] report_page = 0;
    wire [7:0] byte_read = erased ? 8'hff : data;
    wire [15:0] next_a = sum_a + byte_read;

    always @(posedge clk) begin
        if (tx_bits != 0) begin
            if (baud == BAUD_DIV - 1) begin
                baud <= 0;
                tx_shift <= {1'b1, tx_shift[9:1]};
                tx_bits <= tx_bits - 1'b1;
            end else baud <= baud + 1'b1;
        end else if (msg_left != 0) begin
            if (msg[8*13-1 -: 8] != 0) begin
                tx_shift <= {1'b1, msg[8*13-1 -: 8], 1'b0};
                tx_bits <= 10;
                baud <= 0;
            end
            msg <= msg << 8;
            msg_left <= msg_left - 1'b1;
        end

        if (reset) begin
            state <= ISSUE;
            address <= 0;
            sum_a <= 0;
            sum_b <= 0;
        end else case (state)
            // The payload ROM answers on the clock after the address.
            ISSUE: begin
                erased <= page == 0;
                state <= SUM;
            end
            SUM: begin
                sum_a <= next_a;
                sum_b <= sum_b + next_a;
                if (&address[7:0]) begin
                    report_page <= address[15:8];
                    state <= REPORT;
                end else state <= ISSUE;
                address <= address + 1'b1;
            end
            REPORT: if (!printing) begin
                msg <= {hex(report_page[7:4]), hex(report_page[3:0]), " ",
                        hex(sum_a[15:12]), hex(sum_a[11:8]), hex(sum_a[7:4]), hex(sum_a[3:0]),
                        hex(sum_b[15:12]), hex(sum_b[11:8]), hex(sum_b[7:4]), hex(sum_b[3:0]),
                        "\015\n"};
                msg_left <= 13;
                sum_a <= 0;
                sum_b <= 0;
                state <= report_page == 8'hff ? DONE : ISSUE;
            end
            DONE: begin end
        endcase
    end

    assign led_n = {1'b1, state != DONE};
endmodule
