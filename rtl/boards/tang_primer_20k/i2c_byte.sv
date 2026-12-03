// Open-drain I2C master. Each command is a START, STOP, or one byte.
module primer_i2c_byte #(
    parameter integer CLOCK_HZ = 27000000
) (
    input  wire       clk, reset,
    input  wire       scl_in, sda_in,
    output reg        scl_low, sda_low,
    input  wire       valid, start, stop, read_byte, nack,
    input  wire [7:0] tx_data,
    output wire       ready,
    output reg        done, timeout, ack,
    output reg  [7:0] rx_data
);
    // Round up to keep SCL at or below 100 kHz.
    localparam integer QUARTER = (CLOCK_HZ + 399999) / 400000;
    localparam integer DIV_BITS = $clog2(QUARTER);
    localparam [13:0] DEADLINE = 14'd8000;  // roughly 20 ms of clock stretching
    localparam [3:0] IDLE = 0, START_RISE = 1, START_ASSERT = 2, START_LOW = 3,
        STOP_RISE = 4, STOP_RELEASE = 5, STOP_HOLD = 6, BIT_SETUP = 7,
        BIT_RISE = 8, BIT_SAMPLE = 9, BIT_LOW = 10;

    (* async_reg = "true" *) reg scl_meta, scl_sync, sda_meta, sda_sync;
    reg [DIV_BITS-1:0] divider;
    reg [13:0] elapsed;
    reg [3:0] state, bit_index;
    reg [8:0] tx_bits, rx_bits;
    assign ready = state == IDLE;

    always @(posedge clk) begin
        if (reset) begin
            scl_meta <= 1;
            scl_sync <= 1;
            sda_meta <= 1;
            sda_sync <= 1;
            divider <= 0;
            elapsed <= 0;
            state <= IDLE;
            bit_index <= 0;
            tx_bits <= 0;
            rx_bits <= 0;
            rx_data <= 0;
            scl_low <= 0;
            sda_low <= 0;
            done <= 0;
            timeout <= 0;
            ack <= 0;
        end else begin
            scl_meta <= scl_in;
            scl_sync <= scl_meta;
            sda_meta <= sda_in;
            sda_sync <= sda_meta;
            done <= 0;
            if (ready) begin
                if (valid) begin
                    divider <= DIV_BITS'(QUARTER - 1);
                    elapsed <= 0;
                    timeout <= 0;
                    if (start) begin
                        sda_low <= 0;
                        state <= START_RISE;
                    end else if (stop) begin
                        scl_low <= 1;
                        sda_low <= 1;
                        state <= STOP_RISE;
                    end else begin
                        bit_index <= 8;
                        tx_bits <= read_byte ? {8'hff, nack} : {tx_data, 1'b1};
                        state <= BIT_SETUP;
                    end
                end
            end else if (divider != 0) begin
                divider <= divider - 1'b1;
            end else begin
                divider <= DIV_BITS'(QUARTER - 1);
                elapsed <= elapsed + 1'b1;
                if (elapsed == DEADLINE) begin
                    // Release both lines so a missing or stuck panel can't
                    // retain the bus or delay the CPU.
                    scl_low <= 0;
                    sda_low <= 0;
                    state <= IDLE;
                    timeout <= 1;
                    done <= 1;
                end else case (state)
                    START_RISE: begin
                        scl_low <= 0;
                        state <= START_ASSERT;
                    end
                    START_ASSERT: if (scl_sync && sda_sync) begin
                        sda_low <= 1;
                        state <= START_LOW;
                    end
                    START_LOW: begin
                        scl_low <= 1;
                        state <= IDLE;
                        done <= 1;
                    end
                    STOP_RISE: begin
                        scl_low <= 0;
                        state <= STOP_RELEASE;
                    end
                    STOP_RELEASE: if (scl_sync) begin
                        sda_low <= 0;
                        state <= STOP_HOLD;
                    end
                    STOP_HOLD: begin
                        state <= IDLE;
                        done <= 1;
                    end
                    BIT_SETUP: begin
                        sda_low <= !tx_bits[bit_index];
                        state <= BIT_RISE;
                    end
                    BIT_RISE: begin
                        scl_low <= 0;
                        state <= BIT_SAMPLE;
                    end
                    BIT_SAMPLE: if (scl_sync) begin
                        rx_bits <= {rx_bits[7:0], sda_sync};
                        state <= BIT_LOW;
                    end
                    BIT_LOW: begin
                        scl_low <= 1;
                        if (bit_index == 0) begin
                            rx_data <= rx_bits[8:1];
                            ack <= !rx_bits[0];
                            state <= IDLE;
                            done <= 1;
                        end else begin
                            bit_index <= bit_index - 1'b1;
                            state <= BIT_SETUP;
                        end
                    end
                    default: state <= IDLE;
                endcase
            end
        end
    end
endmodule
