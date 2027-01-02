module primer_runtime_test;
    reg clk = 0;
    always #5 clk = !clk;
    reg reset = 1;
    reg timer_write = 0, itc_write = 0, uart_write = 0;
    reg gpio_write = 0;
    reg [6:0] timer_addr = 0;
    reg [5:0] itc_addr = 0;
    reg [3:0] uart_addr = 0;
    reg [6:0] gpio_addr = 0;
    reg [15:0] data = 0;
    reg uart_rx = 1;
    reg [2:0] buttons = 0;
    wire [15:0] timer_read;
    wire [31:0] itc_read, gpio_read;
    wire [7:0] uart_read, vector;
    wire [2:0] uart_events;
    wire [5:0] a, b;
    wire irq, wake;
    wire key_event;
    wire [3:0] level;

    wikireader_timer16 timer (
        .clk(clk), .reset(reset), .write(timer_write), .clock_enable(6'h3f),
        .offset(timer_addr), .wdata(data), .rdata(timer_read), .compare_a(a), .compare_b(b)
    );
    wikireader_itc itc (
        .clk(clk), .reset(reset), .write(itc_write), .offset(itc_addr),
        .size(2'd0), .wdata({16'b0, data}), .rdata(itc_read), .timer_a(a), .timer_b(b),
        .serial_flags({3'b0, uart_events}), .key_event(key_event), .irq_valid(irq), .wake(wake),
        .irq_vector(vector), .irq_level(level),
        .input_events(5'b0)
    );
    wikireader_console #(.CLOCK_HZ(80), .BAUD(10)) console (
        .clk(clk), .reset(reset), .enable(1'b1), .access(uart_write), .write(uart_write),
        .addr(uart_addr), .wdata(data[7:0]), .rdata(uart_read), .rx(uart_rx), .tx(), .events(uart_events)
    );
    wikireader_gpio #(.BUTTON_SAMPLE_BITS(2)) gpio (
        .clk(clk), .reset(reset), .write(gpio_write), .addr(gpio_addr),
        .size(2'b0), .wdata({16'b0, data}), .rdata(gpio_read), .buttons(buttons),
        .flash_cs_n(), .sd_cs_n(), .sd_buffer(), .key_event(key_event)
    );

    task automatic write_timer(input [6:0] addr, input [15:0] value);
        @(negedge clk);
        timer_addr = addr;
        data = value;
        timer_write = 1;
        @(negedge clk);
        timer_write = 0;
    endtask

    task automatic expect_timer(input [6:0] addr, input [15:0] expected);
        timer_addr = addr;
        #1;
        if (timer_read !== expected)
            $fatal(1, "Timer offset %02x read %04x, expected %04x", addr, timer_read, expected);
    endtask

    task automatic write_gpio(input [6:0] addr, input [7:0] value);
        @(negedge clk);
        gpio_addr = addr;
        data = {8'b0, value};
        gpio_write = 1;
        @(negedge clk);
        gpio_write = 0;
    endtask

    task automatic write_itc(input [5:0] addr, input [7:0] value);
        @(negedge clk);
        itc_addr = addr;
        data = {8'b0, value};
        itc_write = 1;
        @(negedge clk);
        itc_write = 0;
    endtask

    // The controller registers its winning request, so a write shows on
    // the interrupt outputs one clock after it lands.
    task automatic expect_irq(input [7:0] expected_vector, input [3:0] expected_level);
        @(negedge clk);
        if (!irq || !wake || vector !== expected_vector || level !== expected_level)
            $fatal(1, "Expected IRQ vector %0d at level %0d, got %0d at level %0d",
                   expected_vector, expected_level, vector, level);
    endtask

    task automatic send_uart(input [7:0] data_byte);
        reg [9:0] frame;
        integer bit_offset;
        frame = {1'b1, data_byte, 1'b0};
        for (bit_offset = 0; bit_offset < 10; bit_offset = bit_offset + 1) begin
            uart_rx = frame[bit_offset];
            repeat (8) @(negedge clk);
        end
    endtask

    initial begin
        repeat (3) @(negedge clk);
        reset = 0;
        write_timer(7'h5e, 1);          // advanced mode
        write_timer(7'h5c, 6'h21);      // pause timers 0 and 5 during setup
        write_timer(7'h00, 1);          // timer 0 compare A
        write_timer(7'h02, 3);          // timer 0 overflow on the fourth tick
        write_timer(7'h06, 16'h0017);   // invert, output, preset, run
        write_timer(7'h60, 16'h0009);   // MCLK / 2
        write_timer(7'h2a, 16'hffff);   // timer 5 high word
        write_timer(7'h2e, 16'h000b);   // external clock, preset, run
        write_itc(6'h06, 8'h03);        // timer 0 priority
        write_itc(6'h12, 8'h0c);        // timer 0 A and B enable
        write_itc(6'h09, 8'h30);        // tie UART0 with timer 0
        write_itc(6'h16, 8'h02);        // UART0 RX enable
        @(negedge clk);
        if (irq || wake)
            $fatal(1, "Paused timer raised an interrupt");
        write_timer(7'h5c, 0);
        repeat (24) @(negedge clk);
        timer_addr = 7'h2c;
        #1;
        if (timer_read !== 3)
            $fatal(1, "Timer 5 lost a timer 0 overflow, count %0d", timer_read);
        expect_irq(8'd30, 4'd3);

        send_uart(8'h61);
        expect_irq(8'd30, 4'd3);        // the lower vector wins the tie
        write_itc(6'h09, 8'h70);
        expect_irq(8'd57, 4'd7);
        uart_addr = 1;
        #1;
        if (uart_read !== 8'h61)
            $fatal(1, "UART received byte %02x", uart_read);
        write_itc(6'h26, 8'h02);
        expect_irq(8'd30, 4'd3);

        write_timer(7'h5c, 6'h21);
        write_itc(6'h22, 8'h04);        // clear B without clearing A
        expect_irq(8'd31, 4'd3);
        write_itc(6'h06, 0);            // enabled flag can wake HALT at priority 0
        @(negedge clk);
        if (irq || !wake || vector !== 0)
            $fatal(1, "Enabled priority-zero cause didn't wake HALT");
        write_itc(6'h22, 8'h08);
        @(negedge clk);
        if (irq || wake)
            $fatal(1, "Timer cause still pending after clear");

        // Linux programs timer 3's B compare to wake from suspend.
        write_itc(6'h07, 8'h50);
        write_itc(6'h13, 8'h40);
        write_timer(7'h66, 8);          // MCLK
        write_timer(7'h1a, 3);
        write_timer(7'h1e, 2);          // preset
        write_timer(7'h1e, 1);          // run
        repeat (4) @(negedge clk);
        expect_irq(8'd42, 4'd5);
        write_timer(7'h1e, 0);
        write_itc(6'h23, 8'h40);
        @(negedge clk);
        if (irq || wake)
            $fatal(1, "Timer 3 wake still pending after clear");

        write_itc(6'h02, 8'h66);
        write_itc(6'h10, 8'h10);
        write_gpio(7'h54, 8'h07);
        write_gpio(7'h50, 8'h04);
        buttons = 3'b010;
        repeat (12) @(negedge clk);
        expect_irq(8'd20, 4'd6);
        gpio_addr = 7'h0c;
        #1;
        if (gpio_read[2:0] !== 3'b010)
            $fatal(1, "Search button didn't appear on P61");
        write_itc(6'h20, 8'h10);
        write_gpio(7'h52, 8'h02);
        buttons = 0;
        repeat (12) @(negedge clk);
        expect_irq(8'd20, 4'd6);

        // DAC 0 splits its sample between timers 1 and 2. Timer 1's
        // buffered value reaches the active compare register on preset.
        write_timer(7'h0e, 16'h0020);
        write_timer(7'h50, 16'habb9);
        expect_timer(7'h50, 16'habb9);
        expect_timer(7'h51, 0);
        expect_timer(7'h08, 16'h02ae);
        expect_timer(7'h10, 16'h0039);
        write_timer(7'h0e, 0);
        expect_timer(7'h08, 0);
        write_timer(7'h0e, 16'h0022);
        write_timer(7'h0e, 0);
        expect_timer(7'h08, 16'h02ae);
        write_timer(7'h52, 16'habc1);
        expect_timer(7'h18, 16'h02af);
        expect_timer(7'h20, 16'h0001);
        expect_timer(7'h60, 9);
        expect_timer(7'h5c, 16'h0021);
        expect_timer(7'h5e, 1);

        // Timer 4 wraps every clock with B = 0. Its active A is 1 from
        // DAC 1, but the buffered A still holds the reset value of zero.
        write_timer(7'h68, 8);
        write_timer(7'h26, 3);
        if ({a[4], b[4]} !== 2'b01) $fatal(1, "Unexpected A match at wrap");
        write_timer(7'h26, 'h21);
        if ({a[4], b[4]} !== 2'b11) $fatal(1, "Missed buffered zero at wrap");
        write_timer(7'h20, 7);
        if ({a[4], b[4]} !== 2'b01) $fatal(1, "Stale buffered zero at wrap");
        write_timer(7'h26, 1);
        if ({a[4], b[4]} !== 2'b01) $fatal(1, "Stale active zero at wrap");
        write_timer(7'h26, 0);

        // Channel 2 divides by four for several periods. Switching to
        // divide-by-16 must discard the old phase's high bits.
        write_timer(7'h12, 16'hffff);
        write_timer(7'h64, 10);
        write_timer(7'h16, 3);
        repeat (23) @(negedge clk);
        expect_timer(7'h14, 5);
        write_timer(7'h64, 11);        // one more /4 tick before the write
        repeat (15) @(negedge clk);
        expect_timer(7'h14, 6);
        @(negedge clk);
        expect_timer(7'h14, 7);
        $display("Timer cascade, wake, DAC, UART RX, button edges, and interrupt routing passed");
        $finish;
    end

    initial begin
        #10000;
        $fatal(1, "Runtime peripheral test timed out");
    end
endmodule
