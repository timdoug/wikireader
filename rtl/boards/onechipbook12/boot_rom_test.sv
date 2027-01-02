// Check the shared fetch RAM against the original 1 KiB boot image.
module boot_rom_test;
    reg clk = 0;
    always #5 clk = !clk;
    wire reset;
    reg [31:0] image [0:255];
    reg [31:0] fetch_address, data_address;
    reg data_req, data_write = 0;
    reg [1:0] data_size = 2;
    reg [31:0] write_data;

    task automatic register_access(input [15:0] addr, input wr, input [31:0] value);
        data_address = {16'h0030, addr};
        data_write = wr;
        write_data = value;
        data_req = 1;
        @(negedge clk);
        data_req = 0;
        @(negedge clk);
        if (dut.fabric.c_d_ready !== 1 || (!wr && dut.fabric.d_rdata !== value))
            $fatal(1, "Register %h expected %h got %h", addr, value, dut.fabric.d_rdata);
    endtask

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
        force dut.fabric.c_d_write = data_write;
        force dut.fabric.c_d_wdata = write_data;
        force dut.fabric.c_d_size = data_size;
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
        // LCD and clock registers share the read port with SDRAM.
        register_access('h1a18, 1, 'h87654321);
        register_access('h1b04, 0, 'h3f0fffff);
        register_access('h1608, 1, 'hffffffff);
        register_access('h1608, 0, 'h03ff0fff);
        register_access('h1608, 1, 'hff7fffff);
        register_access('h1608, 0, 'h017f0fff);
        register_access('h1a18, 0, 'h87654321);
        // Alternate RAM and LCD byte reads at different offsets. Change
        // the address during the I/O wait to check the saved byte index.
        data_address = 'h100;
        data_req = 1;
        data_write = 1;
        write_data = 'hfedcba98;
        @(negedge clk);
        data_write = 0;
        data_size = 0;
        for (n = 0; n < 4; n = n + 1) begin
            data_req = 1;
            data_address = 'h100 + n;
            @(negedge clk);
            if (dut.fabric.c_d_ready !== 1 || dut.fabric.d_rdata !== (32'hfedcba98 >> (8*n)))
                $fatal(1, "RAM byte offset %0d", n);
            data_address = 'h301a1b - n;
            @(negedge clk);
            data_req = 0;
            data_address = 'h100 + n;
            @(negedge clk);
            if (dut.fabric.c_d_ready !== 1 || dut.fabric.d_rdata !== (32'h87654321 >> (8*(3-n))))
                $fatal(1, "LCD byte offset %0d", 3-n);
        end
        // Check partial writes to each byte-lane peripheral. GPIO masks
        // bit 7 of both upper bytes at 0x384. DMA takes unshifted data.
        register_access('h1a19, 1, 'ha5);
        register_access('h0384, 1, 'h5a);
        register_access('h0263, 1, 'h78);
        data_size = 1;
        register_access('h1a1a, 1, 'hcdef);
        register_access('h0386, 1, 'hff81);
        register_access('h0260, 1, 'h1234);
        data_size = 2;
        register_access('h1a18, 0, 'hcdefa521);
        register_access('h0384, 0, 'h7f01005a);
        register_access('h0260, 0, 'h78001234);
        data_size = 0;
        register_access('h0299, 1, 'h99);
        register_access('h0299, 0, 'h99);
        $display("Boot ROM, simultaneous fetches and shared register reads passed");
        $finish;
    end
endmodule
