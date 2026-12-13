// Six S1C33E07 reload timers, clocked by the board's MCLK.
module wikireader_timer16 #(
    // A clear bit leaves out that channel: its registers read zero and its
    // compare outputs stay low.
    parameter [5:0] CHANNELS = 6'h3f
) (
    input wire clk, reset, write,
    input wire [5:0] clock_enable,
    input wire [6:0] offset,
    input wire [15:0] wdata,
    output reg [15:0] rdata,
    output wire [5:0] compare_a, compare_b
);
    reg advanced;
    reg [5:0] paused;
    reg [15:0] dac [0:2];
    wire [15:0] channel_regs [0:23];
    wire [3:0] clock_regs [0:5];
    wire [2:0] dac_write;

    always @* begin
        rdata = 0;
        if (offset[0] == 0) begin
            if (offset < 7'h30)
                rdata = channel_regs[offset[5:1]];
            else if (offset >= 7'h60 && offset <= 7'h6a)
                rdata = {12'b0, clock_regs[offset[3:1]]};
            else case (offset)
                7'h50: rdata = dac[0];
                7'h52: rdata = dac[1];
                7'h54: rdata = dac[2];
                7'h5c: rdata = {10'b0, paused};
                7'h5e: rdata = {15'b0, advanced};
                default: begin end
            endcase
        end
    end

    always @(posedge clk) begin
        if (reset) begin
            advanced <= 0;
            paused <= 0;
        end else if (write) begin
            if (offset == 7'h5e)
                advanced <= wdata[0];
            if (offset == 7'h5c && advanced)
                paused <= wdata[5:0];
        end
    end

    genvar i;
    generate for (i = 0; i < 3; i = i + 1) begin : audio_compare
        assign dac_write[i] = write && advanced && offset == (7'h50 + 7'(2*i));
        always @(posedge clk)
            if (reset)
                dac[i] <= 0;
            else if (dac_write[i])
                dac[i] <= wdata;
    end endgenerate

    wire cascade_pulse;
    generate for (i = 0; i < 6; i = i + 1) begin : timer
        if (!CHANNELS[i]) begin : absent
            assign channel_regs[4*i + 0] = 0;
            assign channel_regs[4*i + 1] = 0;
            assign channel_regs[4*i + 2] = 0;
            assign channel_regs[4*i + 3] = 0;
            assign clock_regs[i] = 0;
            assign compare_a[i] = 0;
            assign compare_b[i] = 0;
            if (i == 0)
                assign cascade_pulse = 0;
        end else begin : present
            localparam [6:0] BASE = 7'(8*i);
            localparam [6:0] CLOCK_CTL = 7'h60 + 7'(2*i);
            localparam integer DAC_INDEX = i == 0 ? 2 : (i - 1) / 2;
            reg [8:0] control;
            reg [3:0] prescale;
            reg [15:0] counter, a, b, a_buffer, b_buffer;
            reg [11:0] phase, phase_limit;
            wire [15:0] next_a = control[5] ? a_buffer : a;

            wire running = control[0] && clock_enable[i] && !(advanced && paused[i]);
            wire internal_tick = running && !control[3] && prescale[3];
            wire step = control[3] ? (i == 5 && running && cascade_pulse) :
                                     internal_tick && phase == phase_limit;
            wire [15:0] next_count = counter + 16'd1;
            wire write_control = write && offset == BASE + 7'd6;
            wire preset = write_control && wdata[1];
            wire write_clock = write && offset == CLOCK_CTL;
            wire write_a = (write && offset == BASE) || dac_write[DAC_INDEX];
            wire [15:0] a_data = !dac_write[DAC_INDEX] ? wdata :
                                 i % 2 == 1 ? {6'b0, wdata[15:6]} : {10'b0, wdata[5:0]};

            assign channel_regs[4*i + 0] = control[5] ? a_buffer : a;
            assign channel_regs[4*i + 1] = control[5] ? b_buffer : b;
            assign channel_regs[4*i + 2] = counter;
            assign channel_regs[4*i + 3] = {7'b0, control};
            assign clock_regs[i] = prescale;
            wire b_match = step && counter == b;
            wire a_match = step && (b_match ? next_a == 0 : next_count == a);
            assign compare_a[i] = a_match;
            assign compare_b[i] = b_match;
            if (i == 0)
                assign cascade_pulse = control[2] && (control[4] ? b_match : a_match);

            always @* begin
                case (prescale[2:0])
                    0: phase_limit = 12'd0;
                    1: phase_limit = 12'd1;
                    2: phase_limit = 12'd3;
                    3: phase_limit = 12'd15;
                    4: phase_limit = 12'd63;
                    5: phase_limit = 12'd255;
                    6: phase_limit = 12'd1023;
                    7: phase_limit = 12'd4095;
                endcase
            end

            always @(posedge clk) begin
                if (reset) begin
                    control <= 0;
                    prescale <= 0;
                    counter <= 0;
                    phase <= 0;
                    a <= 0;
                    b <= 0;
                    a_buffer <= 0;
                    b_buffer <= 0;
                end else begin
                    if (write_control)
                        control <= (wdata[8:0] & 9'h07d) | {advanced ? wdata[8] : control[8], 8'b0};
                    if (write_clock)
                        prescale <= wdata[3:0];
                    if (write_clock || preset)
                        phase <= 0;
                    else if (internal_tick)
                        phase <= step ? 12'b0 : phase + 12'd1;

                    if (preset || b_match)
                        counter <= 0;
                    else if (write && advanced && offset == BASE + 7'd4)
                        counter <= wdata;
                    else if (step)
                        counter <= next_count;

                    if ((preset && wdata[5]) || (b_match && control[5])) begin
                        a <= a_buffer;
                        b <= b_buffer;
                    end
                    if (write_a) begin
                        if (control[5]) a_buffer <= a_data;
                        else a <= a_data;
                    end
                    if (write && offset == BASE + 7'd2) begin
                        if (control[5]) b_buffer <= wdata;
                        else b <= wdata;
                    end
                end
            end
        end
    end endgenerate
endmodule

// The timers' clock enable: high on TIMER_HZ of every CLOCK_HZ clocks, from
// a fractional divider counted in kHz, and always high when the two match.
module wikireader_timer_tick #(
    parameter integer CLOCK_HZ = 60000000,
    parameter integer TIMER_HZ = CLOCK_HZ
) (
    input  wire clk, reset,
    output wire tick
);
    localparam integer TIMER_KHZ = TIMER_HZ / 1000, CLOCK_KHZ = CLOCK_HZ / 1000;
    generate if (TIMER_HZ == CLOCK_HZ) begin : timer_at_clock
        assign tick = 1;
    end else begin : timer_divided
        reg [31:0] timer_phase;
        reg divided;
        always @(posedge clk) begin
            if (reset) begin
                timer_phase <= 0;
                divided <= 0;
            end else if (timer_phase + TIMER_KHZ >= CLOCK_KHZ) begin
                timer_phase <= timer_phase + TIMER_KHZ - CLOCK_KHZ;
                divided <= 1;
            end else begin
                timer_phase <= timer_phase + TIMER_KHZ;
                divided <= 0;
            end
        end
        assign tick = divided;
    end endgenerate
endmodule
