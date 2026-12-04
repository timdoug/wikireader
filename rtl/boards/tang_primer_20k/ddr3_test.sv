`timescale 1ns/1ps
module primer_ddr3_test #(parameter integer CACHE_LINES = 0);
    reg clk = 0, app_clk = 0, reset_n = 1;
    always #19 clk = !clk;
    always #5 app_clk = !app_clk;
    reg valid = 0, fetch = 0, peek = 0, write = 0;
    reg [24:0] addr = 0, peek_addr = 0;
    reg [1:0] size = 0;
    reg [31:0] wdata = 0;
    wire ready, peek_ready;
    wire [31:0] rdata;
    wire [15:0] peek_data;
    reg expected_peek_hit;
    reg [15:0] expected_peek_data;

    reg calibrated = 0, rd_valid = 0;
    integer tick = 0, writes = 0, reads = 0, read_delay = 0, bus_cycles = 0;
    integer original_cycles, fetch_cycles, previous_reads, previous_writes, word_index;
    reg [127:0] expected_line, expected_far;
    reg block_writes = 0;
    wire cmd_ready = tick % 4 == 0 || tick % 4 == 2;
    wire wr_ready = !block_writes && tick % 5 == 2;
    wire cmd_en, wr_en;
    wire [2:0] cmd;
    wire [27:0] app_addr;
    wire [127:0] app_wdata;
    wire [15:0] app_mask;
    reg [127:0] app_rdata;
    reg [127:0] lines [0:4];
    integer i;
    wire [2:0] line = app_addr == 28'h0000010 ? 3'd4 : {1'b0, app_addr[24], app_addr[3]};

    primer_ddr3_bridge #(.CACHE_LINES(CACHE_LINES)) dut (
        .reset_n(reset_n), .cpu_clk(clk),
        .cpu_valid(valid), .cpu_fetch(fetch), .cpu_write(write), .cpu_addr(addr), .cpu_size(size),
        .cpu_wdata(wdata), .cpu_ready(ready), .cpu_rdata(rdata),
        .cpu_peek(peek), .cpu_peek_addr(peek_addr), .cpu_peek_ready(peek_ready), .cpu_peek_data(peek_data),
        .app_clk(app_clk), .app_calibrated(calibrated),
        .app_cmd_ready(cmd_ready), .app_wr_ready(wr_ready), .app_cmd_en(cmd_en),
        .app_wr_en(wr_en), .app_cmd(cmd), .app_addr(app_addr), .app_wdata(app_wdata),
        .app_mask(app_mask), .app_rd_valid(rd_valid), .app_rdata(app_rdata)
    );

    always @(posedge app_clk) begin
        tick <= tick + 1;
        rd_valid <= read_delay == 1;
        if (read_delay != 0)
            read_delay <= read_delay - 1;
        if (cmd_en) begin
            if (!calibrated || !cmd_ready ||
                (app_addr != 28'h0000000 && app_addr != 28'h0000008 && app_addr != 28'h0000010 &&
                 app_addr != 28'h1000000 && app_addr != 28'h17ffff8))
                $fatal(1, "Incorrect DDR3 command address or timing at %h", app_addr);
            case (cmd)
                3'b000: begin
                    if (!wr_en || !wr_ready)
                        $fatal(1, "DDR3 write command without data handshake");
                    for (i = 0; i < 16; i = i + 1)
                        if (!app_mask[i])
                            lines[line][8*i +: 8] <= app_wdata[8*i +: 8];
                    writes <= writes + 1;
                end
                3'b001: begin
                    if (read_delay != 0 || wr_en)
                        $fatal(1, "DDR3 read overlapped a pending transfer");
                    app_rdata <= lines[line];
                    read_delay <= 7;
                    reads <= reads + 1;
                end
                default: $fatal(1, "Unexpected DDR3 command %x", cmd);
            endcase
        end
    end

    task automatic access(input bit store, input [24:0] a, input [1:0] width,
                          input [31:0] value);
        @(negedge clk);
        valid = 1;
        write = store;
        addr = a;
        size = width;
        wdata = value;
        do begin
            @(posedge clk);
            bus_cycles = bus_cycles + 1;
            if (peek && (peek_ready !== expected_peek_hit || (expected_peek_hit && peek_data !== expected_peek_data)))
                $fatal(1, "Incorrect instruction peek at %h during data access %h", peek_addr, a);
        end while (!ready);
        if (store && !calibrated)
            $fatal(1, "Store accepted before DDR3 calibration");
        if (!store && rdata !== value)
            $fatal(1, "Read %h at %h, expected %h", rdata, a, value);
        @(negedge clk);
        valid = 0;
    endtask

    task automatic instruction(input [24:0] a, input [15:0] expected);
        fetch = 1;
        access(0, a, 1, {16'b0, expected});
        fetch = 0;
    endtask

    task automatic check_peek(input [24:0] a, input bit hit, input [15:0] expected);
        @(negedge clk);
        peek = 1;
        peek_addr = a;
        @(posedge clk);
        if (ready || peek_ready !== hit || (hit && peek_data !== expected))
            $fatal(1, "Incorrect instruction peek at %h", a);
        @(negedge clk);
        peek = 0;
    endtask

    initial begin
        lines[0] = '1;
        lines[1] = 128'hfedcba9876543210_ffeeddccbbaa9988;
        lines[2] = '1;
        lines[3] = '1;
        lines[4] = 128'h1111222233334444_5555666677778888;
        #1 reset_n = 0;
        #110 reset_n = 1;
        fork
            begin
                #530 calibrated = 1;
            end
            access(1, 25'h000000f, 0, 32'h12345678);
        join
        access(1, 25'h0000008, 2, 32'ha1b2c3d4);
        access(1, 25'h000000c, 1, 32'h56789abc);
        access(1, 25'h100000c, 2, 32'h11223344);
        access(1, 25'h1ffffff, 0, 32'h76543210);
        access(0, 25'h0000008, 2, 32'ha1b2c3d4);
        access(0, 25'h000000c, 2, 32'h78ff9abc);
        access(0, 25'h100000c, 2, 32'h11223344);
        access(0, 25'h000000e, 1, 32'h000078ff);
        access(0, 25'h000000f, 0, 32'h00000078);
        access(0, 25'h1fffffc, 2, 32'h10ffffff);
        if (writes != 3 || reads != 4)
            $fatal(1, "DDR3 bridge duplicated or dropped a transfer");
        $display("C33 DDR3 bridge passed bank separation, byte masks, and stalled transfers across two clocks");

        expected_line = lines[0];
        expected_far = lines[2];
        original_cycles = bus_cycles;
        previous_reads = reads;
        for (word_index = 0; word_index < 8; word_index = word_index + 1) begin
            if (word_index % 2 == 0)
                access(0, 25'(2 * word_index), 1, {16'b0, expected_line[16 * word_index +: 16]});
            else
                access(0, 25'h1000000 + 25'(2 * word_index), 1,
                       {16'b0, expected_far[16 * word_index +: 16]});
        end
        if (reads != previous_reads + (CACHE_LINES ? 7 : 8))
            $fatal(1, "Unexpected DDR3 reads for alternating data lines (%0d)", reads - previous_reads);
        original_cycles = bus_cycles - original_cycles;
        fetch_cycles = bus_cycles;
        previous_reads = reads;
        for (word_index = 0; word_index < 8; word_index = word_index + 1)
            instruction(25'(2 * word_index), expected_line[16 * word_index +: 16]);
        fetch_cycles = bus_cycles - fetch_cycles;
        if (reads != previous_reads + 1 || fetch_cycles >= original_cycles)
            $fatal(1, "Sequential instruction words did not share a DDR3 read");
        $display("Eight sequential instruction words: %0d uncached vs %0d buffered CPU bus cycles",
                 original_cycles, fetch_cycles);

        previous_reads = reads;
        check_peek(25'h0000008, 1, 16'hc3d4);
        check_peek(25'h0000010, 0, 0);
        instruction(25'h0000010, 16'h9988);
        instruction(25'h0000008, 16'hc3d4);
        peek_addr = 25'h000001e;
        peek = 1;
        expected_peek_hit = 1;
        expected_peek_data = 16'hfedc;
        access(0, 25'h0000008, 2, 32'ha1b2c3d4);
        access(1, 25'h1000009, 0, 32'h00000056);
        peek = 0;
        access(0, 25'h0000009, 0, 32'h000000c3);
        instruction(25'h0000008, 16'hc3d4);
        peek_addr = 25'h0000008;
        peek = 1;
        expected_peek_hit = 0;
        access(1, 25'h0000009, 0, 32'h00000012);
        peek = 0;
        access(0, 25'h0000008, 2, 32'ha1b212d4);
        check_peek(25'h0000008, 0, 0);
        instruction(25'h0000008, 16'h12d4);
        instruction(25'h000001e, 16'hfedc);
        instruction(25'h1000008, 16'h56ff);
        instruction(25'h0000008, 16'h12d4);
        if (reads != previous_reads + (CACHE_LINES ? 4 : 6) || writes != 5)
            $fatal(1, "Instruction buffer did not preserve, invalidate, or replace the expected lines (%0d reads)",
                   reads - previous_reads);

        previous_reads = reads;
        #1 reset_n = 0;
        #110 reset_n = 1;
        instruction(25'h0000010, 16'h9988);
        instruction(25'h0000008, 16'h12d4);
        access(0, 25'h0000008, 2, 32'ha1b212d4);
        if (reads != previous_reads + (CACHE_LINES ? 2 : 3))
            $fatal(1, "A DDR3 buffer survived reset");
        $display("C33 DDR3 buffers passed branch targets, overlapping stores, and reset");

        block_writes = 1;
        previous_writes = writes;
        original_cycles = bus_cycles;
        access(1, 25'h0000010, 2, 32'haabbccdd);
        access(1, 25'h0000011, 0, 32'h99);
        access(1, 25'h0000012, 1, 32'h5566);
        repeat (24) @(negedge clk);
        access(1, 25'h0000010, 0, 32'hfe);
        if (writes != previous_writes || bus_cycles - original_cycles != 4)
            $fatal(1, "Posted stores blocked on the application port");
        block_writes = 0;
        access(0, 25'h0000010, 2, 32'h556699fe);
        if (writes != previous_writes + 2 || lines[1][63:32] != 32'hffeeddcc)
            $fatal(1, "Combined stores were duplicated, reordered, or missed a byte mask");

        previous_writes = writes;
        access(1, 25'h0000013, 0, 32'h81);
        repeat (32) @(negedge clk);
        if (writes != previous_writes + 1 || lines[1][31:0] != 32'h816699fe)
            $fatal(1, "A posted store failed to drain while the CPU was idle");
        $display("C33 DDR3 writes combined bytes and drained in order under backpressure");

        #1 reset_n = 0;
        #110 reset_n = 1;
        instruction(25'h0000000, 16'hffff);
        instruction(25'h0000010, 16'h99fe);
        previous_reads = reads;
        check_peek(25'h0000012, 1, 16'h8166);
        access(0, 25'h100000c, 2, 32'h11223344);
        if (reads != previous_reads + 2)
            $fatal(1, "An unrelated data miss did not wait for the speculative read");
        original_cycles = bus_cycles;
        instruction(25'h0000000, 16'hffff);
        instruction(25'h0000020, 16'h8888);
        if (reads != previous_reads + 2 || bus_cycles - original_cycles != 2)
            $fatal(1, "Prefetch evicted a demand line or stalled at the next line");

        #1 reset_n = 0;
        #110 reset_n = 1;
        instruction(25'h0000000, 16'hffff);
        instruction(25'h0000010, 16'h99fe);
        previous_reads = reads;
        check_peek(25'h0000012, 1, 16'h8166);
        access(1, 25'h0000020, 0, 32'ha5);
        instruction(25'h0000020, 16'h88a5);
        if (reads != previous_reads + 2)
            $fatal(1, "A store did not invalidate the speculative instruction line");
        $display("Sequential instruction prefetch passed concurrent data, branch reuse, and store invalidation");

        access(0, 25'h0000010, 2, 32'h816699fe);
        access(0, 25'h0000020, 2, 32'h777788a5);
        previous_reads = reads;
        access(0, 25'h0000010, 2, 32'h816699fe);
        if (reads != previous_reads + (CACHE_LINES ? 0 : 1))
            $fatal(1, "Expected the shared cache to retain the displaced data line");
        $finish;
    end

    initial begin
        #20000;
        $fatal(1, "Timed out waiting for the DDR3 bridge");
    end
endmodule
