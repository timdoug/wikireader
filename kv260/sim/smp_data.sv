// SPDX-License-Identifier: GPL-2.0-only
// Directed checks of the store queue with two CPUs. A run of stores to
// one line reaches memory as a single line store. A load miss returns
// the bytes of a store still in the queue. A store by one CPU and a
// store through the ARM window update the resident copy of the other
// CPU, so the loads that follow hit without a memory read. Misses on
// two lines in a row start a read ahead of the lines after them.
module smp_data;
    localparam [31:0] BASE = 32'h10000000;
    reg clk = 0, reset = 1;
    always #5 clk = !clk;

    reg [1:0] req = 0, wr = 0;
    reg [1:0][31:0] addr = 0, value = 0;
    reg [1:0][1:0] size = 0;
    reg [1:0] vector = 0, merge = 0;
    wire [1:0][127:0] line_in;
    reg [1:0][127:0] line_out = 0;
    reg [1:0][3:0] line_offset = 0;
    reg [1:0][15:0] line_lanes = 0;
    wire [1:0] busy, ready;
    wire [1:0][31:0] data;
    wire d_req, write, settling, drained;
    wire [31:0] d_addr;
    wire [127:0] drain_data;
    wire [15:0] drain_lanes;

    reg [127:0] mem [0:15];
    reg pending = 0, posted = 0, landing = 0, dma_want = 0;
    reg [3:0] landing_index;
    reg [127:0] result, update_data;
    reg [15:0] lanes, last_lanes;
    wire reply = pending;
    wire port_busy = pending && !posted;
    wire issue = d_req && !port_busy;
    wire dma = dma_want && drained && !settling && !pending && !landing;
    integer reads = 0, drains = 0;

    function automatic [127:0] behind(input [3:0] index);
        behind = mem[index];
        if (landing && landing_index == index)
            for (integer k = 0; k < 16; k = k+1)
                if (drain_lanes[k])
                    behind[k*8+:8] = drain_data[k*8+:8];
    endfunction

    kv260_smp #(.N(2), .IB(4), .DB(4), .QB(3)) dut (
        .clk(clk), .reset(reset), .enabled(2'b11),
        .ci_req(2'b0), .ci_ext(2'b0), .ci_addr(64'b0),
        .ci_ready(), .ci_data(), .ci_upper(),
        .cd_req(req), .cd_ext(2'b11), .cd_write(wr), .cd_copy(merge), .cd_double(2'b0), .cd_upper(64'b0),
        .cd_vector(vector), .cd_line_out(line_out), .cd_line_offset(line_offset),
        .cd_lanes(line_lanes), .cd_line_in(line_in),
        .store_soon('0), .store_hint(req & wr), .cd_addr(addr), .cd_wdata(value), .cd_size(size),
        .cd_busy(busy), .cd_ready(ready), .cd_data(data),
        .i_req(), .i_addr(), .i_ready(1'b0), .i_data(16'b0), .i_upper(16'b0),
        .d_req(d_req), .d_write(write), .d_copy(), .d_addr(d_addr),
        .d_wdata(), .d_size(), .copy_data(drain_data), .copy_lanes(drain_lanes),
        .d_busy(port_busy), .d_ready(reply && !posted), .d_io_ready(1'b0),
        .d_data(32'b0), .result(result), .dma_store(dma_want), .check(dma), .io_slot(1'b0),
        .check_line({BASE[31:8], 4'd2}), .lanes(lanes), .update_data(update_data),
        .head_data(), .head_lanes(), .settling(settling), .drained(drained), .snoop(), .snoop_line()
    );

    reg [1:0] taken = 0;
    always @(posedge clk) begin
        taken <= req & ~busy;
        pending <= issue;
        if (issue) begin
            posted <= write;
            result <= behind(d_addr[7:4]);
            reads <= reads + !write;
            drains <= drains + write;
        end
        landing <= issue && write;
        landing_index <= d_addr[7:4];
        if (landing) begin
            mem[landing_index] <= behind(landing_index);
            last_lanes <= drain_lanes;
        end
        if (dma) begin
            dma_want <= 0;
            lanes <= 16'h00c0;
            update_data <= {16{8'h5a}};
            mem[2][63:48] <= 16'h5a5a;
        end
    end

    task automatic store(input integer cpu, input [31:0] a, input [1:0] n, input [31:0] v);
        begin
            req[cpu] = 1;
            wr[cpu] = 1;
            addr[cpu] = a;
            size[cpu] = n;
            value[cpu] = v;
            do @(negedge clk); while (!taken[cpu]);
            req[cpu] = 0;
        end
    endtask

    task automatic load(input integer cpu, input [31:0] a, input [31:0] want);
        begin
            req[cpu] = 1;
            wr[cpu] = 0;
            addr[cpu] = a;
            size[cpu] = 2;
            do @(negedge clk); while (!taken[cpu]);
            req[cpu] = 0;
            while (!ready[cpu]) @(negedge clk);
            if (data[cpu] !== want)
                $fatal(1, "CPU%0d load %h returned %h instead of %h", cpu, a, data[cpu], want);
            @(negedge clk);
        end
    endtask

    task automatic settle;
        begin
            while (!drained || pending || landing) @(negedge clk);
            repeat (4) @(negedge clk);
        end
    endtask

    // Supply the same register for both halves of a split store. Check
    // the byte stream across the boundary independently of the rotator.
    task automatic vector_store(input integer cpu, off, bytes);
        reg [255:0] expected;
        reg [127:0] payload;
        reg [31:0] mask;
        begin
            expected = {mem[3], mem[2]};
            payload = 128'hffeeddccbbaa99887766554433221100 ^ {16{8'(off + bytes)}};
            for (integer i = 0; i < bytes; i = i+1)
                expected[8*(i+off)+:8] = payload[8*i+:8];
            mask = ((32'd1 << bytes) - 1) << off;
            vector[cpu] = 1;
            line_out[cpu] = payload;
            line_offset[cpu] = off[3:0];
            line_lanes[cpu] = mask[15:0];
            store(cpu, BASE + 32'h20 + off, 3, 0);
            if (|mask[31:16]) begin
                line_lanes[cpu] = mask[31:16];
                store(cpu, BASE + 32'h30, 3, 0);
            end
            vector[cpu] = 0;
            settle();
            if ({mem[3], mem[2]} !== expected)
                $fatal(1, "CPU%0d vector store of %0d bytes at offset %0d", cpu, bytes, off);
            load(1-cpu, BASE + 32'h2c, expected[127:96]);
        end
    endtask

    task automatic read_line(input integer cpu, input [31:0] a, input bit tail);
        begin
            req[cpu] = 1;
            wr[cpu] = 0;
            addr[cpu] = a;
            size[cpu] = 3;
            merge[cpu] = tail;
            do @(negedge clk); while (!taken[cpu]);
            req[cpu] = 0;
            while (!ready[cpu]) @(negedge clk);
            @(negedge clk);
            merge[cpu] = 0;
        end
    endtask

    task automatic vector_load(input integer cpu, off, bytes);
        reg [127:0] expected, actual;
        begin
            expected = 128'({mem[3], mem[2]} >> (8*off));
            vector[cpu] = 1;
            read_line(cpu, BASE + 32'h20 + off, 0);
            if (off + bytes > 16)
                read_line(cpu, BASE + 32'h30, 1);
            vector[cpu] = 0;
            actual = line_in[cpu];
            for (integer i = 0; i < bytes; i = i+1)
                if (actual[8*i+:8] !== expected[8*i+:8])
                    $fatal(1, "CPU%0d vector load of %0d bytes at offset %0d, byte %0d", cpu, bytes, off, i);
        end
    endtask

    initial #40000 $fatal(1, "SMP store queue test timed out");
    initial begin
        for (integer i = 0; i < 16; i = i+1)
            mem[i] = {4{32'h01010101 * i}};
        repeat (3) @(negedge clk);
        reset = 0;
        repeat (4) @(negedge clk);

        // Four consecutive word stores leave the queue as one line.
        for (integer i = 0; i < 4; i = i+1)
            store(0, BASE + 32'h20 + 4*i, 2, 32'hc0de0000 + i);
        settle();
        if (drains != 1 || last_lanes !== 16'hffff)
            $fatal(1, "four stores to a line drained as %0d stores, lanes %h", drains, last_lanes);
        if (mem[2] !== {32'hc0de0003, 32'hc0de0002, 32'hc0de0001, 32'hc0de0000})
            $fatal(1, "memory holds %h after the gathered store", mem[2]);

        // The other CPU misses once, then hits.
        load(1, BASE + 32'h24, 32'hc0de0001);
        load(1, BASE + 32'h28, 32'hc0de0002);
        if (reads != 1)
            $fatal(1, "expected one read for the cold line, counted %0d", reads);

        // A byte store updates the resident copy of the other CPU.
        store(0, BASE + 32'h25, 0, 32'h000000ee);
        load(1, BASE + 32'h24, 32'hc0deee01);
        if (reads != 1)
            $fatal(1, "a load after a broadcast store read memory");

        // A load miss returns a store that is still in the queue.
        store(0, BASE + 32'h54, 2, 32'h600dcafe);
        load(1, BASE + 32'h54, 32'h600dcafe);
        load(1, BASE + 32'h50, 32'h05050505);
        if (reads != 2)
            $fatal(1, "expected one read for the stored line, counted %0d", reads);
        settle();

        // The window changes two bytes of the warm line.
        dma_want = 1;
        while (dma_want) @(negedge clk);
        repeat (3) @(negedge clk);
        load(1, BASE + 32'h24, 32'h5a5aee01);
        load(0, BASE + 32'h24, 32'h5a5aee01);
        if (reads != 3)
            $fatal(1, "expected one read for the first load of CPU0, counted %0d", reads);
        settle();
        if (mem[2][63:32] !== 32'h5a5aee01)
            $fatal(1, "memory holds %h after the window store", mem[2]);

        // A second miss in a row reads the following line ahead, and
        // a load from that line queues the one after it.
        load(1, BASE + 32'h60, 32'h06060606);
        repeat (8) @(negedge clk);
        if (reads != 5)
            $fatal(1, "expected a miss and a read ahead, counted %0d reads", reads);
        load(1, BASE + 32'h7c, 32'h07070707);
        repeat (8) @(negedge clk);
        if (reads != 6)
            $fatal(1, "expected one more read ahead, counted %0d reads", reads);
        load(1, BASE + 32'h84, 32'h08080808);
        settle();
        for (integer bytes = 4; bytes <= 16; bytes = bytes*2)
            for (integer off = 0; off < 16; off = off+1) begin
                vector_store(off % 2, off, bytes);
                vector_load(1 - off % 2, off, bytes);
            end
        // copyu probes the last byte instead of the base of line two.
        read_line(0, BASE + 32'h27, 0);
        read_line(0, BASE + 32'h36, 1);
        if (line_in[0] !== {mem[3][55:0], mem[2][127:56]})
            $fatal(1, "copyu lost the first offset");
        $display("SMP vector loads and stores passed at every offset for 4, 8 and 16 bytes");
        $display("SMP gathered stores, queued store reads, broadcast and window updates and read ahead passed");
        $finish;
    end
endmodule
