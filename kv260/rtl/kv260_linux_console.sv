// Both ends of the guest console are on the same clock. Keep the EFSIF
// register interface on one side and the ARM's two byte ports on the
// other. TX-ready and input-full apply backpressure to the writers.
module kv260_linux_console (
    input  wire       clk, reset, enable,
    input  wire       access, write,
    input  wire [3:0] addr,
    input  wire [7:0] wdata,
    output reg  [7:0] rdata,
    output wire [2:0] events,
    input  wire       host_push,
    input  wire [7:0] host_wdata,
    output wire       host_full,
    input  wire       host_pop,
    output wire [7:0] host_rdata,
    output wire       host_valid,
    output reg        overflow
);
    reg [7:0] control, irda, run, reload_lo, reload_hi;
    wire [7:0] rx_byte;
    wire rx_valid, rx_arrival, tx_full;
    wire rx_read = enable && access && !write && addr == 1;
    wire tx_write = enable && access && write && addr == 0;

    kv260_console_fifo #(.BITS(8)) rx (
        .clk(clk), .reset(reset), .enable(enable),
        .push(host_push), .in_data(host_wdata), .full(host_full),
        .pop(rx_read), .out_data(rx_byte), .valid(rx_valid), .advance(rx_arrival)
    );
    kv260_console_fifo #(.BITS(10)) tx (
        .clk(clk), .reset(reset), .enable(1'b1),
        .push(tx_write), .in_data(wdata), .full(tx_full),
        .pop(host_pop), .out_data(host_rdata), .valid(host_valid), .advance()
    );

    // Each byte newly exposed in RXD raises its own interrupt, including
    // bytes beyond the Linux interrupt handler's per-call limit.
    assign events = {tx_write && !tx_full, rx_arrival, 1'b0};
    always @* begin
        rdata = 0;
        if (enable)
            case (addr)
                1: rdata = rx_byte;
                2: rdata = {2'b0, host_valid, 3'b0, !tx_full, rx_valid};
                3: rdata = control;
                4: rdata = irda;
                5: rdata = run;
                6: rdata = reload_lo;
                7: rdata = reload_hi;
                default: rdata = 0;
            endcase
    end

    always @(posedge clk) begin
        if (reset) begin
            control <= 0;
            irda <= 0;
            run <= 0;
            reload_lo <= 0;
            reload_hi <= 0;
            overflow <= 0;
        end else if (enable && access && write) begin
            case (addr)
                0: if (tx_full) overflow <= 1;
                3: control <= wdata;
                4: irda <= wdata;
                5: run <= wdata;
                6: reload_lo <= wdata;
                7: reload_hi <= wdata;
                default: begin end
            endcase
        end
    end
endmodule

// A synchronous RAM and one output register. The tail advances on a
// prefetch from RAM. Its byte then stays in the register until consumed.
// Full and empty both prevent a read and write to the same RAM address.
module kv260_console_fifo #(
    parameter integer BITS = 8
) (
    input  wire       clk, reset, enable,
    input  wire       push,
    input  wire [7:0] in_data,
    output wire       full,
    input  wire       pop,
    output reg  [7:0] out_data,
    output reg        valid,
    output wire       advance
);
    reg [7:0] fifo [0:(1 << BITS)-1];
    reg [BITS:0] head, tail;
    wire [BITS:0] used = head - tail;
    assign full = used[BITS];
    assign advance = enable && (!valid || pop) && head != tail;

    always @(posedge clk) begin
        if (push && !full)
            fifo[head[BITS-1:0]] <= in_data;
        if (advance)
            out_data <= fifo[tail[BITS-1:0]];
        if (reset) begin
            head <= 0;
            tail <= 0;
            valid <= 0;
        end else begin
            if (push && !full)
                head <= head + 1'b1;
            if (advance)
                tail <= tail + 1'b1;
            if (advance || pop)
                valid <= advance;
        end
    end
endmodule
