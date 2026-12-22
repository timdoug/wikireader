// 8N1 serial lines between the ARM's byte FIFOs and the WikiReader's
// console and touch UART pins.

// Bytes from a FIFO, sent on a serial line. A frame starts only while hold
// is low: the receiver's flow control.
module kv260_uart_tx #(
    parameter integer CLOCK_HZ = 60000000,
    parameter integer BAUD = 57600,
    parameter integer DEPTH_BITS = 8
) (
    input  wire       clk, reset,
    input  wire       push,
    input  wire [7:0] data,
    output wire       full,
    output wire       tx,
    input  wire       hold = 1'b0
);
    localparam integer BIT_CLOCKS = (CLOCK_HZ + BAUD / 2) / BAUD;
    reg [7:0] fifo [0:(1 << DEPTH_BITS) - 1];
    reg [DEPTH_BITS:0] head, tail;
    reg [9:0] frame;
    reg [3:0] left;
    reg [$clog2(BIT_CLOCKS)-1:0] count;
    // The difference has the width of the pointers, so it stays correct after
    // head wraps.
    wire [DEPTH_BITS:0] used = head - tail;
    assign full = used[DEPTH_BITS];
    assign tx = frame[0];
    always @(posedge clk) begin
        if (push && !full)
            fifo[head[DEPTH_BITS-1:0]] <= data;
        if (reset) begin
            head <= 0;
            tail <= 0;
            frame <= 10'h3ff;
            left <= 0;
            count <= 0;
        end else begin
            if (push && !full)
                head <= head + 1'b1;
            if (left == 0) begin
                if (head != tail && !hold) begin
                    frame <= {1'b1, fifo[tail[DEPTH_BITS-1:0]], 1'b0};
                    tail <= tail + 1'b1;
                    left <= 4'd10;
                    count <= ($clog2(BIT_CLOCKS))'(BIT_CLOCKS - 1);
                end
            end else if (count != 0) begin
                count <= count - 1'b1;
            end else begin
                frame <= {1'b1, frame[9:1]};
                left <= left - 1'b1;
                count <= ($clog2(BIT_CLOCKS))'(BIT_CLOCKS - 1);
            end
        end
    end
endmodule

// A serial line received into a FIFO.
module kv260_uart_rx #(
    parameter integer CLOCK_HZ = 60000000,
    parameter integer BAUD = 57600,
    parameter integer DEPTH_BITS = 10
) (
    input  wire       clk, reset,
    input  wire       rx,
    input  wire       pop,
    output wire       valid,
    output wire [7:0] data,
    output reg        overflow
);
    localparam integer BIT_CLOCKS = (CLOCK_HZ + BAUD / 2) / BAUD;
    localparam integer COUNT_BITS = $clog2(BIT_CLOCKS * 3 / 2 + 1);
    reg [7:0] fifo [0:(1 << DEPTH_BITS) - 1];
    reg [DEPTH_BITS:0] head, tail;
    reg [COUNT_BITS-1:0] count;
    reg [3:0] bit_index;
    reg [7:0] shift;
    reg busy, line;
    wire [DEPTH_BITS:0] used = head - tail;
    wire full = used[DEPTH_BITS];
    assign valid = head != tail;
    assign data = fifo[tail[DEPTH_BITS-1:0]];
    always @(posedge clk) begin
        line <= rx;
        if (reset) begin
            head <= 0;
            tail <= 0;
            busy <= 0;
            overflow <= 0;
        end else begin
            if (pop && valid)
                tail <= tail + 1'b1;
            if (!busy) begin
                if (!line) begin
                    // Sample in the middle of each data bit.
                    busy <= 1;
                    bit_index <= 0;
                    count <= COUNT_BITS'(BIT_CLOCKS * 3 / 2 - 1);
                end
            end else if (count != 0) begin
                count <= count - 1'b1;
            end else if (bit_index < 8) begin
                shift <= {line, shift[7:1]};
                bit_index <= bit_index + 1'b1;
                count <= COUNT_BITS'(BIT_CLOCKS - 1);
            end else begin
                busy <= 0;
                if (line) begin
                    if (!full) begin
                        fifo[head[DEPTH_BITS-1:0]] <= shift;
                        head <= head + 1'b1;
                    end else begin
                        overflow <= 1;
                    end
                end
            end
        end
    end
endmodule
