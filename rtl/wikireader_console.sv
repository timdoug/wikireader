// EFSIF0 console on the Dock UART. The USB port uses the stock console's
// 57600 baud, 8N1. Keep the guest's configuration registers readable.
module wikireader_console #(
    parameter integer CLOCK_HZ = 27000000,
    parameter integer BAUD = 57600
) (
    input wire clk, reset, enable,
    input wire access, write,
    input wire [3:0] addr,
    input wire [7:0] wdata,
    output reg [7:0] rdata,
    input wire rx,
    output wire tx,
    output wire [2:0] events,
    // A byte is arriving or waits in the receive buffer.
    output wire rx_busy
);
    localparam integer BIT_TICKS = (CLOCK_HZ + BAUD/2) / BAUD;
    localparam integer TICK_BITS = $clog2(BIT_TICKS);
    localparam [TICK_BITS-1:0] BIT_RELOAD = TICK_BITS'(BIT_TICKS-1);
    localparam [TICK_BITS-1:0] HALF_RELOAD = TICK_BITS'(BIT_TICKS/2-1);

    reg [7:0] control, irda, run, reload_lo, reload_hi;
    reg [9:0] tx_frame;
    reg [3:0] tx_left;
    reg [TICK_BITS-1:0] tx_time, rx_time;
    reg [7:0] tx_byte, rx_byte, rx_shift;
    reg tx_pending, rx_pending, rx_active;
    reg [3:0] rx_bit;
    reg rx_meta, rx_sync, framing_error, overrun;

    assign tx = tx_frame[0];
    assign rx_busy = rx_active || rx_pending;
    wire reading_rx = access && !write && addr == 1;
    wire finish_rx = enable && rx_active && rx_time == 0 && rx_bit == 9;
    wire start_tx = enable && tx_left == 0 && tx_pending;
    assign events = {start_tx, finish_rx && rx_sync,
                     finish_rx && (!rx_sync || (rx_pending && !reading_rx))};
    always @* begin
        rdata = 0;
        if (enable)
            case (addr)
                1: rdata = rx_byte;
                2: rdata = {2'b0, tx_left != 0, framing_error, 1'b0, overrun, !tx_pending, rx_pending};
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
            tx_frame <= 10'h3ff;
            tx_left <= 0;
            tx_time <= 0;
            tx_pending <= 0;
            tx_byte <= 0;
            rx_meta <= 1;
            rx_sync <= 1;
            rx_active <= 0;
            rx_pending <= 0;
            rx_time <= 0;
            rx_bit <= 0;
            rx_byte <= 0;
            rx_shift <= 0;
            framing_error <= 0;
            overrun <= 0;
        end else begin
            rx_meta <= rx;
            rx_sync <= rx_meta;
            if (enable) begin
                if (start_tx) begin
                    tx_frame <= {1'b1, tx_byte, 1'b0};
                    tx_left <= 10;
                    tx_time <= BIT_RELOAD;
                    tx_pending <= 0;
                end else if (tx_left != 0) begin
                    if (tx_time != 0) tx_time <= tx_time - 1'b1;
                    else begin
                        tx_frame <= {1'b1, tx_frame[9:1]};
                        tx_left <= tx_left - 1'b1;
                        tx_time <= BIT_RELOAD;
                    end
                end
                if (reading_rx)
                    rx_pending <= 0;
                if (!rx_active && !rx_sync) begin
                    rx_active <= 1;
                    rx_bit <= 0;
                    rx_time <= HALF_RELOAD;
                end else if (rx_active) begin
                    if (rx_time != 0) rx_time <= rx_time - 1'b1;
                    else begin
                        rx_time <= BIT_RELOAD;
                        rx_bit <= rx_bit + 1'b1;
                        if (rx_bit == 0 && rx_sync)
                            rx_active <= 0;
                        else if (rx_bit == 9) begin
                            rx_active <= 0;
                            if (rx_sync) begin
                                rx_byte <= rx_shift;
                                rx_pending <= 1;
                                overrun <= overrun || (rx_pending && !reading_rx);
                            end else
                                framing_error <= 1;
                        end else if (rx_bit != 0)
                            rx_shift <= {rx_sync, rx_shift[7:1]};
                    end
                end
                if (access && write)
                    case (addr)
                        0: if (!tx_pending || tx_left == 0) begin
                            tx_byte <= wdata;
                            tx_pending <= 1;
                        end
                        2: begin
                            framing_error <= framing_error && wdata[4];
                            overrun <= overrun && wdata[2];
                        end
                        3: control <= wdata;
                        4: irda <= wdata;
                        5: run <= wdata;
                        6: reload_lo <= wdata;
                        7: reload_hi <= wdata;
                        default: begin end
                    endcase
            end
        end
    end
endmodule
