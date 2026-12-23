// The S1C33E07 register blocks of the C33 Linux machine, at their offsets
// from 0x00300000: serial channel 0, the 16-bit timers, the interrupt
// controller, the clock management unit and the watchdog.
//
// The clock registers start at the values the ARM loader leaves: the PLL
// multiplies OSC3's 48 MHz by ten and divides by eight, for the 60 MHz MCLK
// the kernel derives the other clocks from. The timers count at TIMER_HZ, the
// guest's MCLK, when the fabric clock runs faster. The watchdog's registers
// read as zero and ignore writes. The console connects the serial
// registers directly to the ARM byte queues.
module kv260_linux_io #(
    parameter integer CLOCK_HZ = 140000000,
    parameter integer TIMER_HZ = 60000000,
    // Timers 0 and 5 form the clocksource. Linux uses 2 for clock
    // events and 3 for wakeup. The KV260 has neither PWM nor audio
    // wired to channels 1 and 4.
    parameter [5:0] TIMER_CHANNELS = 6'b101101
) (
    input  wire        clk, reset,
    input  wire        access, write,
    input  wire [15:0] addr,
    input  wire [1:0]  size,
    input  wire [31:0] wdata,
    output reg  [31:0] rdata,
    input  wire        console_push, console_pop,
    input  wire [7:0]  console_wdata,
    output wire [7:0]  console_rdata,
    output wire        console_full, console_valid, console_overflow,
    // Port inputs 0-3 and key input 1: cause flags set on a rising edge.
    input  wire [4:0]  input_events,
    output wire        irq_valid, wake,
    output wire [7:0]  irq_vector,
    output wire [3:0]  irq_level
);
    wire uart_selected = addr[15:4] == 12'h0b0;
    wire timer_selected = addr[15:7] == 9'h00f;
    wire itc_selected = addr >= 16'h0260 && addr < 16'h02a0;
    wire clock_selected = addr[15:5] == 11'h0d8 && addr[4:2] <= 3'd5 && addr[1:0] == 0;

    // ------------------------------------------------------------------
    // Clock management unit
    // ------------------------------------------------------------------
    reg [7:0] protect;
    reg [31:0] clock_regs [0:5];
    wire [31:0] gatedclk1 = clock_regs[1];
    // CLKCNTL MCLKDIV, OSC3DIV and OSCSEL, which select MCLK.
    wire [5:0] clock_setting = {clock_regs[2][12], clock_regs[2][10:8], clock_regs[2][3:2]};
    always @(posedge clk) begin
        if (reset) begin
            protect <= 0;
            clock_regs[0] <= 32'h00000008;
            clock_regs[1] <= 32'h3f0fffff;
            clock_regs[2] <= (32'd7 << 20) | (32'd3 << 2) | (32'd1 << 1);
            clock_regs[3] <= ((32'd10 - 32'd1) << 4) | 32'd1;
            clock_regs[4] <= 32'h0000f000;
            clock_regs[5] <= 0;
        end else if (access && write) begin
            if (addr == 16'h1b24)
                protect <= wdata[7:0];
            else if (clock_selected && protect == 8'h96)
                clock_regs[addr[4:2]] <= wdata;
        end
    end

    wire timer_tick;
    wikireader_timer_tick #(.CLOCK_HZ(CLOCK_HZ), .TIMER_HZ(TIMER_HZ)) timer_divider (
        .clk(clk), .reset(reset), .clock_setting(clock_setting), .tick(timer_tick)
    );

    // ------------------------------------------------------------------
    // Serial channel 0, timers and interrupt controller
    // ------------------------------------------------------------------
    wire [7:0] uart_data;
    wire [15:0] timer_data;
    wire [31:0] itc_data;
    wire [2:0] console_events;
    wire [5:0] timer_a, timer_b;
    kv260_linux_console console (
        .clk(clk), .reset(reset), .enable(gatedclk1[25] && gatedclk1[5]),
        .access(access && uart_selected), .write(write), .addr(addr[3:0]), .wdata(wdata[7:0]),
        .rdata(uart_data), .events(console_events),
        .host_push(console_push), .host_pop(console_pop), .host_wdata(console_wdata),
        .host_rdata(console_rdata), .host_full(console_full), .host_valid(console_valid),
        .overflow(console_overflow)
    );
    wikireader_timer16 #(.CHANNELS(TIMER_CHANNELS)) timers (
        .clk(clk), .reset(reset), .write(access && write && timer_selected),
        .clock_enable(gatedclk1[18:13] & {6{timer_tick}}), .offset(addr[6:0]), .wdata(wdata[15:0]),
        .rdata(timer_data), .compare_a(timer_a), .compare_b(timer_b)
    );
    wikireader_itc itc (
        .clk(clk), .reset(reset), .write(access && write && itc_selected),
        .offset(addr[5:0] ^ 6'h20), .size(size), .wdata(wdata), .rdata(itc_data),
        .timer_a(timer_a), .timer_b(timer_b), .serial_flags({3'b0, console_events}),
        .key_event(1'b0), .input_events(input_events),
        .irq_valid(irq_valid), .wake(wake), .irq_vector(irq_vector), .irq_level(irq_level)
    );

    always @* begin
        if (uart_selected) rdata = {24'b0, uart_data};
        else if (timer_selected) rdata = {16'b0, timer_data};
        else if (itc_selected) rdata = itc_data;
        else if (clock_selected) rdata = clock_regs[addr[4:2]];
        else if (addr == 16'h1b24) rdata = {24'b0, protect};
        else rdata = 0;
    end
endmodule
