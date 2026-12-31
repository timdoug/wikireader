// SPDX-License-Identifier: GPL-2.0-only
// Check independent I and D reads against a byte-addressed reference as
// four CPUs and the ARM window update a working set larger than each L1.
// A CPU store is applied to the reference on admission and a window
// store on the grant. The lines drained from the store queue are applied
// to the memory behind the shared port. Both must agree once the queue
// is empty.
module smp_stress #(parameter integer CYCLES = 20000);
    localparam [31:0] BASE = 32'h10000000;
    reg clk = 0, reset = 1;
    always #5 clk = !clk;

    function automatic [31:0] advance(input [31:0] x);
        x = x ^ (x << 13);
        x = x ^ (x >> 17);
        advance = x ^ (x << 5);
    endfunction

    reg [31:0] seed;
    reg [127:0] mem [0:63], model [0:63];
    initial begin
        if (!$value$plusargs("seed=%h", seed))
            seed = 0;
        $display("SMP reference memory: %0d clocks, seed %08h", CYCLES, seed);
        for (integer i = 0; i < 64; i = i+1) begin
            mem[i] = {~i, i*32'h87654321, i, i*32'hdf115def};
            model[i] = {~i, i*32'h87654321, i, i*32'hdf115def};
        end
        repeat (3) @(negedge clk);
        reset = 0;
    end

    wire [3:0] req, wr, busy, ready, fetched, snoop, fetching;
    wire [3:0] twice;
    wire [3:0][31:0] addr, value, upper, data, pc;
    wire [3:0][1:0] size;
    wire [3:0][15:0] lo, hi;
    wire d_req, write, settling, drained;
    wire [31:0] d_addr;
    wire [127:0] drain_data;
    wire [15:0] drain_lanes;

    reg [31:0] random;
    reg pending = 0, stop = 0;
    reg [2:0] delay_left = 0;
    reg [127:0] result, update_data;
    reg [15:0] lanes;
    wire reply = pending && delay_left == 0;
    wire free = !pending;
    // The window request stays up until the queue has drained. A read
    // fill uses the tag RAM port and excludes a simultaneous window store.
    reg dma_want = 0;
    reg landing = 0;
    reg [5:0] landing_index;
    // The window goes ahead of the cluster on the port.
    wire dma_hold = !reset && dma_want && drained;
    wire dma = dma_hold && !settling && free && !landing;
    // A store is taken behind an outstanding read.
    wire port_busy = dma_hold || (!write && !free) || random[6:4] == 0 || (!write && random[15:14] == 0);
    wire issue = d_req && !port_busy;
    wire [5:0] dma_index = random[12:7];
    wire [15:0] dma_mask = random[28:13];
    wire [127:0] dma_bytes = {random, ~random, random, ~random};

    // A drained line reaches memory the clock after the drain is issued.
    function automatic [127:0] behind(input [5:0] index);
        behind = mem[index];
        if (landing && landing_index == index)
            for (integer k = 0; k < 16; k = k+1)
                if (drain_lanes[k])
                    behind[k*8+:8] = drain_data[k*8+:8];
    endfunction

    wire [3:0] admitted;
    kv260_smp #(.N(4), .IB(4), .DB(4), .QB(3)) dut (
        .clk(clk), .reset(reset), .enabled(4'hf),
        .ci_req(fetching), .ci_ext(4'hf), .ci_addr(pc),
        .ci_ready(fetched), .ci_data(lo), .ci_upper(hi),
        .cd_req(req), .cd_ext(4'hf), .cd_write(wr), .cd_copy(4'b0), .cd_double(twice), .cd_upper(upper),
        .cd_vector(4'b0), .cd_line_out(512'b0), .cd_lanes(64'b0), .cd_line_offset(16'b0), .cd_line_in(),
        .store_soon('0), .store_hint(req & wr), .cd_addr(addr), .cd_wdata(value), .cd_size(size),
        .cd_busy(busy), .cd_ready(ready), .cd_data(data),
        .i_req(), .i_addr(), .i_ready(1'b0), .i_data(16'b0), .i_upper(16'b0),
        .d_req(d_req), .d_write(write), .d_copy(), .d_behind(), .d_read_line(), .d_addr(d_addr),
        .d_wdata(), .d_size(), .copy_data(drain_data), .copy_lanes(drain_lanes),
        .d_busy(port_busy), .d_ready(reply), .d_io_ready(1'b0),
        .d_data(32'b0), .result(result), .dma_store(dma_want), .check(dma), .io_slot(1'b0),
        .check_line({BASE[31:10], dma_index}), .lanes(lanes), .update_data(update_data),
        .head_data(), .head_lanes(), .settling(settling), .drained(drained), .snoop(snoop), .snoop_line()
    );

    integer cycles = 0, writes = 0, dma_writes = 0, drains = 0, ahead_i = 0, ahead_d = 0, behind_read = 0;
    always @(posedge clk) if (reset)
        random <= 32'h9ad061ed ^ seed;
    else begin
        cycles <= cycles + 1;
        random <= advance(random);
        if (!dma_want)
            dma_want <= !stop && random[3:0] == 0;
        else if (dma)
            dma_want <= 0;
        if (issue && !write) begin
            if (pending)
                $fatal(1, "replaced outstanding transaction");
            pending <= 1;
            result <= behind(d_addr[9:4]);
            delay_left <= random[31:29];
            ahead_d <= ahead_d + 32'(dut.spec);
            ahead_i <= ahead_i + 32'(dut.fetch && !dut.imiss[dut.cpu]);
        end else if (reply)
            pending <= 0;
        else if (pending)
            delay_left <= delay_left - 1'b1;
        if (issue && write) begin
            drains <= drains + 1;
            behind_read <= behind_read + 32'(pending);
        end
        landing <= issue && write;
        landing_index <= d_addr[9:4];
        if (landing)
            mem[landing_index] <= behind(landing_index);
        if (dma) begin
            if (landing || (issue && write))
                $fatal(1, "window store passed a queued store");
            lanes <= dma_mask;
            update_data <= dma_bytes;
            for (integer k = 0; k < 16; k = k+1)
                if (dma_mask[k]) begin
                    mem[dma_index][k*8+:8] <= dma_bytes[k*8+:8];
                    model[dma_index][k*8+:8] <= dma_bytes[k*8+:8];
                end
            dma_writes <= dma_writes + 1;
        end
        if (!$onehot0(admitted))
            $fatal(1, "two stores admitted on one clock");
        if (dma && |admitted)
            $fatal(1, "CPU and window stores on one clock");
        writes <= writes + |admitted;
    end

    for (genvar p = 0; p < 4; p = p+1) begin : cpu
        reg [31:0] insn, op;
        reg [31:0] expect_i, address;
        // Every value the word held while the load was outstanding.
        reg [31:0] allowed [0:15];
        integer seen;
        reg valid = 0, waiting = 0, was_store;
        integer loads = 0, fetches = 0;
        // A quarter of the accesses go to the line after the last one and
        // a quarter stay on it, so runs of lines are read ahead while
        // stores and loads follow closely.
        reg [5:0] last_line;
        wire [5:0] line = op[20] ? last_line + 6'(op[19]) :
                          op[5] ? op[11:6] : {3'b0, op[8:6]};
        wire [1:0] n = wr[p] && !op[3] ? {1'b0, op[1]} : 2'd2;
        // Half of the halfwords and words are at any address in the line.
        wire [3:0] last = n == 0 ? 4'd15 : n == 1 ? 4'd14 : 4'd12;
        wire [3:0] offset = twice[p] ? op[15:12] & 4'h8 : !op[16] ? op[15:12] & last :
                            op[15:12] > last ? last : op[15:12];
        wire [31:0] ip = pc[p];
        // Fetches run on from word to word three times in four. In every
        // other phase of 512 clocks two CPUs run alone, with one fetch in
        // sixteen clocks and spaced data accesses, so the port has free
        // clocks for the reads ahead.
        reg [7:0] word;
        reg [3:0] gap;
        wire calm = cycles[11];
        wire [1:0] pair = cycles[10:9] - 2'(p);
        wire awake = !calm || pair[1] == 0;
        assign pc[p] = {BASE[31:10], word, 2'b0};
        assign fetching[p] = awake && (!calm || cycles[3:0] == 4'(p));
        assign req[p] = !reset && !stop && gap == 0 && awake;
        assign wr[p] = op[0];
        assign addr[p] = {BASE[31:10], line, offset};
        assign value[p] = {op[16:0], op[31:17]};
        assign size[p] = n;
        // Half of the word stores have eight bytes.
        assign twice[p] = wr[p] && op[3] && op[2];
        assign upper[p] = ~{op[8:0], op[31:9]};
        wire take = req[p] && (!waiting || ready[p]) && !busy[p];
        assign admitted[p] = take && wr[p];
        wire [15:0] mask = (twice[p] ? 16'hff : n == 0 ? 16'h1 : n == 1 ? 16'h3 : 16'hf) << offset;
        wire [127:0] bytes = twice[p] ? {2{upper[p], value[p]}} : 128'(value[p]) << {offset, 3'b0};
        wire [31:0] current = 32'(model[address[9:4]] >> {address[3:0], 3'b0});
        reg matched;

        always @(posedge clk) if (reset) begin
            insn <= (32'hb648493a + p) ^ seed;
            last_line <= 0;
            word <= 8'(p);
            gap <= 0;
            op <= 32'hab92100d + p + seed;
        end else begin
            valid <= 1;
            expect_i <= 32'(model[ip[9:4]] >> {ip[3:2], 5'b0});
            if (valid && fetched[p]) begin
                if ({hi[p],lo[p]} !== expect_i)
                    $fatal(1, "CPU%0d stale instruction at cycle %0d", p, cycles);
                insn <= advance(insn);
                word <= insn[9:8] == 0 ? insn[7:0] : word + 1'b1;
                fetches <= fetches + 1;
            end
            if (gap != 0)
                gap <= gap - 1'b1;
            if (waiting && !was_store && seen < 16 && allowed[seen-1] !== current) begin
                allowed[seen] <= current;
                seen <= seen + 1;
            end
            if (ready[p]) begin
                if (!waiting)
                    $fatal(1, "CPU%0d unsolicited reply", p);
                matched = was_store || data[p] === current;
                for (integer k = 0; k < seen; k = k+1)
                    if (data[p] === allowed[k])
                        matched = 1;
                if (!matched)
                    $fatal(1, "CPU%0d load %h returned %h, now %h, cycle %0d",
                           p, address, data[p], current, cycles);
                waiting <= 0;
            end
            if (take) begin
                waiting <= 1;
                was_store <= wr[p];
                address <= addr[p];
                last_line <= line;
                gap <= calm && op[25] ? op[24:21] : 4'd0;
                op <= advance(op);
                allowed[0] <= 32'(model[line] >> {offset, 3'b0});
                seen <= 1;
                loads <= loads + !wr[p];
                if (wr[p])
                    for (integer k = 0; k < 16; k = k+1)
                        if (mask[k])
                            model[line][k*8+:8] <= bytes[k*8+:8];
            end
            if (take && wr[p] && snoop[p] === 1'bx)
                $fatal(1, "CPU%0d undefined snoop", p);
            if (cycles == CYCLES && (fetches < CYCLES/100 || loads < CYCLES/100))
                $fatal(1, "CPU%0d insufficient progress (%0d fetches, %0d loads)",
                       p, fetches, loads);
        end
    end

    initial begin
        wait (cycles == CYCLES+1);
        stop = 1;
        repeat (200) @(negedge clk);
        // Fetches continue, so a read may be outstanding here.
        if (!drained || landing)
            $fatal(1, "store queue didn't drain");
        for (integer i = 0; i < 64; i = i+1)
            if (mem[i] !== model[i])
                $fatal(1, "memory line %0d holds %h, reference %h", i, mem[i], model[i]);
        if (writes < CYCLES/20 || dma_writes < CYCLES/100 || drains < CYCLES/100)
            $fatal(1, "insufficient write coverage");
        if (ahead_i < CYCLES/1000 || ahead_d < CYCLES/1000)
            $fatal(1, "insufficient read ahead coverage (%0d instruction, %0d data lines)",
                   ahead_i, ahead_d);
        if (behind_read < CYCLES/1000)
            $fatal(1, "only %0d stores were issued behind a read", behind_read);
        $display("SMP reference memory passed with %0d CPU stores in %0d lines (%0d behind a read), %0d DMA writes and %0d lines read ahead",
                 writes, drains, behind_read, dma_writes, ahead_i + ahead_d);
        $finish;
    end
endmodule
