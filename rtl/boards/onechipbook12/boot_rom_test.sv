// Check the shared fetch RAM against the original 1 KiB boot image.
module boot_rom_test;
    reg clk = 0;
    always #5 clk = !clk;
    wire reset;
    reg [31:0] image [0:255];
    reg [31:0] fetch_address, data_address;
    reg data_req;
    wikireader_sdram_system #(
        .SHARED_REG_RAM(1), .FETCH_BOOT_ROM(1), .COMPACT_SDRAM(1),
        .DOUBLE_RATE(1), .READ_LATENCY(2), .FETCH_LINE_BITS(4)
    ) dut (
        .clk(clk), .reset_n(1'b1), .reset(reset),
        .buttons(3'b0), .uart_rx(1'b1), .touch_rx(1'b1), .sd_miso(1'b1),
        .scan_fetch(1'b0), .scan_load(1'b0), .scan_row_start(1'b0)
    );
    integer n;
    reg [31:0] pattern;
    reg [2:0] beat;
    initial begin
        $readmemh("build/primer-stock/boot.hex", image);
        force dut.fabric.c_i_req = 1;
        force dut.fabric.c_i_addr = fetch_address;
        force dut.fabric.c_d_req = data_req;
        force dut.fabric.c_d_addr = data_address;
        force dut.fabric.c_d_write = 0;
        force dut.fabric.c_d_size = 2;
        // Model cache hits and inject fills at the RAM interface.
        force dut.sdram.fill_we = 0;
        force dut.sdram.ram_hit = 1;
        force dut.sdram.beat_hit = 0;
        force dut.sdram.prev1_hit = 0;
        force dut.sdram.prev2_hit = 0;
        force dut.sdram.op_addr = fetch_address;
        force dut.sdram.fill_waddr = beat;
        force dut.sdram.beat_data = pattern;
        data_req = 0;
        fetch_address = 'hc00400;
        wait (!reset);
        repeat (64) @(negedge clk);
        force dut.sdram.fill_we = 1;
        for (n = 0; n < 64; n = n + 1) begin
            fetch_address = 'h10000000 + 4*n;
            pattern = 32'h0123_4500 + n;
            beat = 2*n;
            @(negedge clk);
        end
        force dut.sdram.fill_we = 0;
        // Fetch each ROM word, then read it via the data port while
        // fetching from SDRAM. The next clock must return both replies.
        for (n = 0; n < 256; n = n + 1) begin
            fetch_address = 'hc00400 + 4*n;
            @(negedge clk);
            if (dut.fabric.c_i_ready !== 1 ||
                {dut.fabric.c_i_upper, dut.fabric.c_i_rdata} !== image[n])
                $fatal(1, "ROM fetch failed at %h", fetch_address);
            data_address = fetch_address;
            fetch_address = 'h10000000 + 4*(n%64);
            data_req = 1;
            @(negedge clk);
            if (dut.fabric.c_i_ready !== 0)
                $fatal(1, "Competing fetch wasn't stalled");
            data_req = 0;
            @(negedge clk);
            if (dut.fabric.c_d_ready !== 1 || dut.fabric.d_rdata !== image[n])
                $fatal(1, "ROM data read failed at %h", data_address);
            if (dut.fabric.c_i_ready !== 1 || dut.fabric.c_i_rdata !== (16'h4500 + n%64))
                $fatal(1, "Fetch retry failed at %h", fetch_address);
        end
        $display("Boot ROM, fetch fills and simultaneous ROM reads passed");
        $finish;
    end
endmodule
