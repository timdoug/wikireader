module primer_display_test;
    localparam integer CLK_HALF_PERIOD = 5;
    reg clk = 0;
    always #CLK_HALF_PERIOD clk = !clk;
    reg reset_n = 0;

    wire [1:0] led_n;
    wire lcd_dclk, lcd_de, lcd_hs, lcd_vs, lcd_bl;
    wire [4:0] lcd_r, lcd_b;
    wire [5:0] lcd_g;

    wikireader_primer20k dut (
        .button_n(3'b111), .uart_rx(1'b1), .sd_miso(1'b1),
        .uart_tx(), .sd_clk(), .sd_mosi(), .sd_cs_n(), .*
    );

    function automatic bit expected_white(input integer h, input integer v);
        integer x, y;
        begin
            x = h - 120;
            y = v - 32;
            if (x < 0 || x >= 240 || y < 0 || y >= 208)
                expected_white = 0;
            else if (y >= 51 && y <= 58 && x >= 64 && x < 128)
                expected_white = (y - 51) % 2 == 0;
            else if (y == 0 || y == 207)
                expected_white = 0;
            else
                expected_white = !((((y / 16) ^ (x / 32)) & 1) != 0 && x % 8 < 4);
        end
    endfunction

    integer h, v;
    reg active, expected;
    time previous_pixel = 0;
    initial begin
        repeat (3) @(negedge clk);
        reset_n = 1;
        wait (led_n[0] == 0);
        @(negedge lcd_vs);
        // Sipeed's JST-4300QWA-V01 example starts each active line 43
        // pixel clocks after HSYNC falls and each active frame 12 lines
        // after VSYNC falls. Check blanking as well as the visible pixels.
        for (v = 0; v < 286; v = v + 1) begin
            for (h = 0; h < 525; h = h + 1) begin
                @(posedge lcd_dclk);
                if (previous_pixel != 0 && $time - previous_pixel != 6 * CLK_HALF_PERIOD)
                    $fatal(1, "incorrect pixel clock period at (%0d,%0d)", h, v);
                previous_pixel = $time;
                #1;
                active = h >= 43 && h < 523 && v >= 12 && v < 284;
                if (lcd_hs !== (h >= 41) || lcd_vs !== (v >= 10) || lcd_de !== active)
                    $fatal(1, "incorrect sync or data enable at (%0d,%0d)", h, v);
                if (active) begin
                    expected = expected_white(h - 43, v - 12);
                    if (lcd_bl !== 1'b1 || {lcd_r, lcd_g, lcd_b} !== {16{expected}})
                        $fatal(1, "RGB mismatch at (%0d,%0d), got %h expected white=%b",
                               h - 43, v - 12, {lcd_r, lcd_g, lcd_b}, expected);
                end
            end
        end
        @(posedge lcd_dclk);
        #1;
        if ({lcd_hs, lcd_vs, lcd_de} !== 3'b000)
            $fatal(1, "panel frame exceeds 286 lines");
        $display("C33 display test matched panel timing and all 130560 RGB pixels, including the guest PIP overlay");
        $finish;
    end

    always @(negedge led_n[1]) $fatal(1, "C33 stopped with a fault");
    initial begin
        #15000000;
        $fatal(1, "board display test timed out");
    end
endmodule
