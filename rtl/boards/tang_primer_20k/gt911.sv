// Read the first contact from a GT911 using its panel-supplied configuration.
module primer_gt911 #(
    parameter integer CLOCK_HZ = 27000000
) (
    input  wire        clk, reset,
    input  wire        scl_in, sda_in,
    output wire        scl_low, sda_low,
    output wire        panel_reset_n, int_low,
    output reg         detected,
    output wire        sample_valid,
    input  wire        sample_ready,
    output wire        contact,
    output reg  [15:0] x, y
);
    localparam integer RESET_HOLD = CLOCK_HZ / 40;
    localparam integer RESET_SYNC = CLOCK_HZ / 16;
    localparam integer POLL_DELAY = CLOCK_HZ / 100;
    localparam integer DELAY_BITS = $clog2(RESET_SYNC);
    localparam [2:0] RESET_PANEL = 0, SYNC_PANEL = 1, PROBE = 2, POLL_PAUSE = 3,
        READ_POINTS = 4, CLEAR_STATUS = 5, REPORT = 6, ABSENT = 7;
    localparam [3:0] END_TRANSACTION = 12;

    reg [2:0] state;
    reg [DELAY_BITS-1:0] delay_left;
    reg [3:0] phase;
    reg pending, failed, product_matches, sample_ok;
    reg [7:0] status, tx_data;
    wire [7:0] rx_data;
    wire ready, done, timeout, ack;
    wire transaction = state == PROBE || state == READ_POINTS || state == CLEAR_STATUS;
    wire repeated_start = phase == 4 && state != CLEAR_STATUS;
    wire reading = phase >= 6 && phase < END_TRANSACTION;
    wire finishing_read = phase == (state == PROBE ? 4'd8 : 4'd11);
    wire writing = phase != 0 && !repeated_start && !reading && phase != END_TRANSACTION;

    // INT low at reset selects the seven-bit address 0x5d. Release it after
    // the panel's startup synchronization so the controller can drive it.
    assign panel_reset_n = !reset && state != RESET_PANEL;
    assign int_low = reset || state == RESET_PANEL || state == SYNC_PANEL;
    assign sample_valid = state == REPORT;
    assign contact = sample_ok && status[3:0] != 0 && status[3:0] <= 5;

    always @* begin
        case (phase)
            1: tx_data = 8'hba;
            2: tx_data = 8'h81;
            3: tx_data = state == PROBE ? 8'h40 : 8'h4e;
            5: tx_data = 8'hbb;
            default: tx_data = 0;
        endcase
    end

    primer_i2c_byte #(.CLOCK_HZ(CLOCK_HZ)) i2c (
        .clk(clk), .reset(reset), .scl_in(scl_in), .sda_in(sda_in),
        .scl_low(scl_low), .sda_low(sda_low), .valid(transaction && !pending),
        .start(phase == 0 || repeated_start), .stop(phase == END_TRANSACTION),
        .read_byte(reading), .nack(finishing_read), .tx_data(tx_data),
        .ready(ready), .done(done), .timeout(timeout), .ack(ack), .rx_data(rx_data)
    );

    always @(posedge clk) begin
        if (reset) begin
            state <= RESET_PANEL;
            delay_left <= DELAY_BITS'(RESET_HOLD - 1);
            phase <= 0;
            pending <= 0;
            failed <= 0;
            product_matches <= 1;
            detected <= 0;
            sample_ok <= 0;
            status <= 0;
            x <= 0;
            y <= 0;
        end else begin
            case (state)
                RESET_PANEL, SYNC_PANEL, POLL_PAUSE: begin
                    if (delay_left != 0)
                        delay_left <= delay_left - 1'b1;
                    else if (state == RESET_PANEL) begin
                        delay_left <= DELAY_BITS'(RESET_SYNC - 1);
                        state <= SYNC_PANEL;
                    end else
                        state <= state == SYNC_PANEL ? PROBE : READ_POINTS;
                end
                REPORT: if (sample_ready) begin
                    delay_left <= DELAY_BITS'(POLL_DELAY - 1);
                    state <= POLL_PAUSE;
                end
                default: begin end
            endcase

            if (transaction && ready && !pending)
                pending <= 1;
            if (done) begin
                pending <= 0;
                if (timeout || phase == END_TRANSACTION) begin
                    phase <= 0;
                    failed <= 0;
                    case (state)
                        PROBE: begin
                            if (!timeout && !failed && product_matches) begin
                                detected <= 1;
                                state <= READ_POINTS;
                            end else
                                state <= ABSENT;
                        end
                        READ_POINTS: begin
                            if (timeout || failed) begin
                                sample_ok <= 0;
                                state <= REPORT;
                            end else if (status[7])
                                state <= CLEAR_STATUS;
                            else begin
                                delay_left <= DELAY_BITS'(POLL_DELAY - 1);
                                state <= POLL_PAUSE;
                            end
                        end
                        CLEAR_STATUS: begin
                            sample_ok <= !timeout && !failed;
                            state <= REPORT;
                        end
                        default: begin end
                    endcase
                end else if (writing && !ack) begin
                    failed <= 1;
                    phase <= END_TRANSACTION;
                end else begin
                    if (state == PROBE) begin
                        case (phase)
                            6: product_matches <= rx_data == 8'h39;
                            7, 8: product_matches <= product_matches && rx_data == 8'h31;
                            default: begin end
                        endcase
                    end else if (state == READ_POINTS) begin
                        case (phase)
                            6: status <= rx_data;
                            8: x[7:0] <= rx_data;
                            9: x[15:8] <= rx_data;
                            10: y[7:0] <= rx_data;
                            11: y[15:8] <= rx_data;
                            default: begin end
                        endcase
                    end
                    if ((state == CLEAR_STATUS && phase == 4) || (reading && finishing_read))
                        phase <= END_TRANSACTION;
                    else
                        phase <= phase + 1'b1;
                end
            end
        end
    end
endmodule
