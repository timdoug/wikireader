// One-bit SPI characters with DMA keeping the next character queued.
module wikireader_spi_test;
    reg clk = 0, reset = 1, slow = 0, write = 0;
    reg [2:0] addr;
    reg [31:0] data;
    wire sck, launch;
    always #5 clk = !clk;

    wikireader_spi #(.FAST_SCK(1)) dut (
        .clk(clk), .reset(reset), .clock_enable(1'b1), .slow(slow),
        .access(write), .write(write), .word_addr(addr), .wdata(data),
        .dma_tx_request(launch), .dma_tx_valid(1'b1), .dma_tx_data(32'b1),
        .dma_rx_ready(1'b1), .sck(sck), .miso(1'b1)
    );

    task automatic check(input integer divider, input slow_mode, input integer gap);
        integer period, elapsed, duration;
        begin
            reset = 1;
            @(negedge clk);
            reset = 0;
            slow = slow_mode;
            write = 1;
            addr = 4;
            data = gap;
            @(negedge clk);
            addr = 2;
            data = (divider << 4) | 3;
            @(negedge clk);
            write = 0;
            @(negedge clk);
            if (launch !== 1) $fatal(1, "Missing first SPI launch");
            @(negedge clk);
            // The divider is latched for the character and its delay.
            slow = !slow_mode;
            period = (slow_mode ? 2 : 1) << divider;
            duration = (2 + 2 * (gap + 1)) * period;
            for (elapsed = 1; elapsed <= duration; elapsed = elapsed + 1) begin
                @(negedge clk);
                if (sck !== (elapsed >= period && elapsed < 2*period) ||
                    launch !== (elapsed == duration))
                    $fatal(1, "SPI period %0d gap %0d failed at clock %0d", period, gap, elapsed);
            end
        end
    endtask

    integer i;
    initial begin
        for (i = 0; i < 8; i = i + 1) begin
            check(i, 0, 0);
            check(i, 1, 3);
        end
        check(0, 0, 65535);
        $display("SPI dividers and inter-character delays passed");
        $finish;
    end
endmodule
