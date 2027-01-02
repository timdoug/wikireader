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
    wire [15:0] channel_data [0:5];
    wire [3:0] clock_regs [0:5];
    wire [2:0] dac_write;

    // The offsets are mutually exclusive. Decode each once and OR the
    // selected words so the address logic is shared across all 16 bits.
    integer j;
    always @* begin
        rdata = 0;
        for (j = 0; j < 6; j = j + 1)
            rdata = rdata | channel_data[j];
        for (j = 0; j < 6; j = j + 1)
            if (offset == 7'h60 + 7'(2*j))
                rdata = rdata | {12'b0, clock_regs[j]};
        for (j = 0; j < 3; j = j + 1)
            if (offset == 7'h50 + 7'(2*j))
                rdata = rdata | dac[j];
        if (offset == 7'h5c)
            rdata = rdata | {10'b0, paused};
        if (offset == 7'h5e)
            rdata = rdata | {15'b0, advanced};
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

    // Each DAC writes one odd and one even channel. Share the two
    // data selectors, leaving just the individual write enables below.
    wire [15:0] odd_data = |dac_write ? {6'b0, wdata[15:6]} : wdata;
    wire [15:0] even_data = |dac_write ? {10'b0, wdata[5:0]} : wdata;
    // A wrap compares the newly loaded A against zero. Check the two
    // shared write buses once and keep that bit with each copy of A.
    wire odd_zero = odd_data == 0;
    wire even_zero = even_data == 0;
    wire cascade_pulse;
    generate for (i = 0; i < 6; i = i + 1) begin : timer
        if (!CHANNELS[i]) begin : absent
            assign channel_data[i] = 0;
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
            reg a_zero, a_buffer_zero;
            wire next_a_zero = control[5] ? a_buffer_zero : a_zero;

            wire running = control[0] && clock_enable[i] && !(advanced && paused[i]);
            wire internal_tick = running && !control[3] && prescale[3];
            wire step = control[3] ? (i == 5 && running && cascade_pulse) :
                                     internal_tick && (phase & phase_limit) == phase_limit;
            wire [15:0] next_count = counter + 16'd1;
            wire write_control = write && offset == BASE + 7'd6;
            wire preset = write_control && wdata[1];
            wire write_clock = write && offset == CLOCK_CTL;
            wire write_a = (write && offset == BASE) || dac_write[DAC_INDEX];
            wire [15:0] a_data = i % 2 == 1 ? odd_data : even_data;
            wire data_zero = i % 2 == 1 ? odd_zero : even_zero;

            // Decode the buffer bit with the address, so each pair of
            // active and buffered bits feeds one four-input LUT.
            wire read_a = offset == BASE;
            wire read_b = offset == BASE + 7'd2;
            assign channel_data[i] =
                ({16{read_a && !control[5]}} & a) |
                ({16{read_a &&  control[5]}} & a_buffer) |
                ({16{read_b && !control[5]}} & b) |
                ({16{read_b &&  control[5]}} & b_buffer) |
                ({16{offset == BASE + 7'd4}} & counter) |
                ({16{offset == BASE + 7'd6}} & {7'b0, control});
            assign clock_regs[i] = prescale;
            wire b_match = step && counter == b;
            wire a_match = step && (b_match ? next_a_zero : next_count == a);
            assign compare_a[i] = a_match;
            assign compare_b[i] = b_match;
            if (i == 0)
                assign cascade_pulse = control[2] && (control[4] ? b_match : a_match);

            // Every divisor is a power of two. Only its low bits matter,
            // so their natural wrap starts the next period. A change of
            // divisor restarts the phase, including the unused high bits.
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
                    a_zero <= 1;
                    a_buffer_zero <= 1;
                end else begin
                    if (write_control)
                        control <= (wdata[8:0] & 9'h07d) | {advanced ? wdata[8] : control[8], 8'b0};
                    if (write_clock)
                        prescale <= wdata[3:0];
                    if (write_clock || preset)
                        phase <= 0;
                    else if (internal_tick)
                        phase <= phase + 12'd1;

                    if (preset || b_match)
                        counter <= 0;
                    else if (write && advanced && offset == BASE + 7'd4)
                        counter <= wdata;
                    else if (step)
                        counter <= next_count;

                    if ((preset && wdata[5]) || (b_match && control[5])) begin
                        {a_zero, a} <= {a_buffer_zero, a_buffer};
                        b <= b_buffer;
                    end
                    if (write_a) begin
                        if (control[5])
                            {a_buffer_zero, a_buffer} <= {data_zero, a_data};
                        else
                            {a_zero, a} <= {data_zero, a_data};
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

// The timers' clock enable: high on the guest MCLK rate of every CLOCK_HZ
// clocks, from a fractional divider counted in kHz. TIMER_HZ is MCLK with
// the PLL selected. clock_setting holds the CLKCNTL fields that pick MCLK:
// {MCLKDIV, OSC3DIV, OSCSEL}. OSC3 is the 48 MHz crystal, a fifth slower
// than the 60 MHz PLL, and OSC1 the 32.768 kHz one. Grifo runs from OSC3
// divided by 32 while it suspends, so the suspend timeout counts 40 times
// slower than the PLL clock.
module wikireader_timer_tick #(
    parameter integer CLOCK_HZ = 60000000,
    parameter integer TIMER_HZ = CLOCK_HZ
) (
    input  wire       clk, reset,
    input  wire [5:0] clock_setting,
    output reg        tick
);
    localparam integer TIMER_KHZ = TIMER_HZ / 1000, CLOCK_KHZ = CLOCK_HZ / 1000;
    localparam integer OSC3_KHZ = TIMER_KHZ * 4 / 5;
    localparam integer OSC1_KHZ = (TIMER_KHZ * 32768 + 30000000) / 60000000;
    localparam integer W = $clog2(2 * CLOCK_KHZ + 1);
    wire [1:0] source = clock_setting[1:0];
    wire [2:0] divide = clock_setting[4:2];
    wire [W-1:0] osc3 = W'(OSC3_KHZ) >> (divide <= 3'd5 ? divide : 3'd0);
    wire [W-1:0] mclk = source == 2'd3 ? W'(TIMER_KHZ) : source == 2'd1 ? W'(OSC1_KHZ) : osc3;
    wire [W-1:0] rate = clock_setting[5] ? mclk >> 1 : mclk;
    reg [W-1:0] phase;
    wire [W-1:0] next_phase = phase + rate;
    always @(posedge clk) begin
        if (reset) begin
            phase <= 0;
            tick <= 0;
        end else if (next_phase >= W'(CLOCK_KHZ)) begin
            phase <= next_phase - W'(CLOCK_KHZ);
            tick <= 1;
        end else begin
            phase <= next_phase;
            tick <= 0;
        end
    end
endmodule
