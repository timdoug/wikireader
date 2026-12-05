// The S1C33E07 register blocks of the C33 Linux machine, at their offsets
// from 0x00300000: serial channel 0, the 16-bit timers, the interrupt
// controller, the clock management unit and the watchdog.
//
// The clock registers start at the values the ARM loader leaves: the PLL
// multiplies OSC3's 48 MHz by ten and divides by eight, for the 60 MHz MCLK
// the kernel derives the other clocks from. The timers count at TIMER_HZ, the
// guest's MCLK, when the fabric clock runs faster. The watchdog's registers
// read as zero and ignore writes. The serial line runs at BAUD whatever the
// guest programs, because both ends are in the fabric.
module kv260_linux_io #(
    parameter integer CLOCK_HZ = 140000000,
    parameter integer TIMER_HZ = 60000000,
    parameter integer BAUD = 115200
) (
    input  wire        clk, reset,
    input  wire        access, write,
    input  wire [15:0] addr,
    input  wire [1:0]  size,
    input  wire [31:0] wdata,
    output reg  [31:0] rdata,
    input  wire        console_rx,
    output wire        console_tx,
    // The serial channel holds a byte the guest hasn't read, or is
    // receiving one: the console line's flow control.
    output wire        console_hold,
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

    // A fractional divider enables the timers on TIMER_HZ of every
    // CLOCK_HZ clocks, counted in kHz.
    localparam integer TIMER_KHZ = TIMER_HZ / 1000, CLOCK_KHZ = CLOCK_HZ / 1000;
    wire timer_tick;
    generate if (TIMER_HZ == CLOCK_HZ) begin : timer_at_clock
        assign timer_tick = 1;
    end else begin : timer_divided
        reg [31:0] timer_phase;
        reg tick;
        always @(posedge clk) begin
            if (reset) begin
                timer_phase <= 0;
                tick <= 0;
            end else if (timer_phase + TIMER_KHZ >= CLOCK_KHZ) begin
                timer_phase <= timer_phase + TIMER_KHZ - CLOCK_KHZ;
                tick <= 1;
            end else begin
                timer_phase <= timer_phase + TIMER_KHZ;
                tick <= 0;
            end
        end
        assign timer_tick = tick;
    end endgenerate

    // ------------------------------------------------------------------
    // Serial channel 0, timers and interrupt controller
    // ------------------------------------------------------------------
    wire [7:0] uart_data;
    wire [15:0] timer_data;
    wire [31:0] itc_data;
    wire [2:0] console_events;
    wire [5:0] timer_a, timer_b;
    wikireader_console #(.CLOCK_HZ(CLOCK_HZ), .BAUD(BAUD)) console (
        .clk(clk), .reset(reset), .enable(gatedclk1[25] && gatedclk1[5]),
        .access(access && uart_selected), .write(write), .addr(addr[3:0]), .wdata(wdata[7:0]),
        .rdata(uart_data), .rx(console_rx), .tx(console_tx), .events(console_events),
        .rx_busy(console_hold)
    );
    wikireader_timer16 timers (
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
