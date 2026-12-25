// SPDX-License-Identifier: GPL-2.0-only
// Check independent I and D reads against a byte-addressed reference as
// four CPUs and the ARM window update a working set larger than each L1.
// The reference uses the public request/reply ports, not the DUT's tags.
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
    reg [127:0] mem [0:63];
    initial begin
        if (!$value$plusargs("seed=%h", seed))
            seed = 0;
        $display("SMP reference memory: %0d clocks, seed %08h", CYCLES, seed);
        for (integer i = 0; i < 64; i = i+1)
            mem[i] = {~i, i*32'h87654321, i, i*32'hdf115def};
        repeat (3) @(negedge clk);
        reset = 0;
    end

    wire [3:0] req, wr, busy, ready, fetched, source;
    wire [3:0][31:0] addr, value, data, pc;
    wire [3:0][1:0] size;
    wire [3:0][15:0] lo, hi;
    wire d_req, write;
    wire [31:0] d_addr, wdata;
    wire [1:0] d_size;

    reg [31:0] random;
    reg pending = 0, posted = 0;
    reg [2:0] delay_left = 0;
    reg [127:0] result, update_data;
    reg [15:0] lanes;
    wire reply = pending && delay_left == 0;
    // Stores can overlap the next transaction on their acknowledgement.
    // A read fill uses the tag RAM port and excludes a simultaneous DMA.
    wire dma = !reset && (!pending || (posted && reply)) && random[3:0] == 0;
    wire hold = dma || (pending && !reply) || random[6:4] == 0;
    // The shared store queue can still accept writes during a read stall.
    wire port_busy = hold || (!write && random[15:14] == 0);
    wire issue = d_req && !port_busy;
    wire store = issue && write;
    wire [5:0] index = dma ? random[12:7] : d_addr[9:4];
    wire [15:0] mask = dma ? random[28:13] :
                       (d_size == 0 ? 16'h1 : d_size == 1 ? 16'h3 : 16'hf) << d_addr[3:0];
    wire [127:0] bytes = dma ? {random, ~random, random, ~random} :
                         {4{wdata << {d_addr[1:0], 3'b0}}};

    kv260_smp #(.N(4), .IB(4), .DB(4)) dut (
        .clk(clk), .reset(reset), .enabled(4'hf),
        .ci_req(4'hf), .ci_ext(4'hf), .ci_addr(pc),
        .ci_ready(fetched), .ci_data(lo), .ci_upper(hi),
        .cd_req(req), .cd_ext(4'hf), .cd_write(wr), .cd_copy(4'b0),
        .store_hint(req & wr), .cd_addr(addr), .cd_wdata(value), .cd_size(size),
        .cd_busy(busy), .cd_ready(ready), .cd_data(data),
        .i_req(), .i_addr(), .i_ready(1'b0), .i_data(16'b0), .i_upper(16'b0),
        .d_req(d_req), .d_write(write), .d_copy(), .source(source), .d_addr(d_addr),
        .d_wdata(wdata), .d_size(d_size), .copy_data(),
        .d_busy(port_busy), .d_store_busy(hold), .d_ready(reply),
        .d_data(32'b0), .result(result), .check(store || dma),
        .check_line({BASE[31:10], index}), .lanes(lanes), .update_data(update_data)
    );

    integer cycles = 0, writes = 0, dma_writes = 0;
    always @(posedge clk) if (reset)
        random <= 32'h9ad061ed ^ seed;
    else begin
        cycles <= cycles + 1;
        random <= advance(random);
        if (issue) begin
            if (pending && (!reply || !posted))
                $fatal(1, "replaced outstanding transaction");
            pending <= 1;
            posted <= write;
            result <= mem[index];
            delay_left <= write ? 0 : random[31:29];
        end else if (reply)
            pending <= 0;
        else if (pending)
            delay_left <= delay_left - 1'b1;
        if (store || dma) begin
            lanes <= mask;
            update_data <= bytes;
            for (integer k = 0; k < 16; k = k+1)
                if (mask[k])
                    mem[index][k*8+:8] <= bytes[k*8+:8];
            writes <= writes + store;
            dma_writes <= dma_writes + dma;
        end
    end

    for (genvar p = 0; p < 4; p = p+1) begin : cpu
        reg [31:0] insn, op;
        reg [31:0] expect_i, expect_d, address;
        reg valid = 0, waiting = 0, was_store;
        integer loads = 0, fills = 0, fetches = 0;
        wire [5:0] line = op[5] ? op[11:6] : {3'b0, op[8:6]};
        wire [1:0] n = wr[p] && !op[3] ? {1'b0, op[1]} : 2'd2;
        wire [3:0] offset = op[15:12] & (n == 0 ? 4'hf : n == 1 ? 4'he : 4'hc);
        wire [31:0] ip = pc[p];
        assign pc[p] = {BASE[31:10], insn[7:0], 2'b0};
        assign req[p] = !reset;
        assign wr[p] = op[0];
        assign addr[p] = {BASE[31:10], line, offset};
        assign value[p] = {op[16:0], op[31:17]};
        assign size[p] = n;
        wire take = req[p] && (!waiting || ready[p]) && !busy[p];

        always @(posedge clk) if (reset) begin
            insn <= (32'hb648493a + p) ^ seed;
            op <= 32'hab92100d + p + seed;
        end else begin
            valid <= 1;
            expect_i <= 32'(mem[ip[9:4]] >> {ip[3:2], 5'b0});
            if (valid && fetched[p]) begin
                if ({hi[p],lo[p]} !== expect_i)
                    $fatal(1, "CPU%0d stale instruction at cycle %0d", p, cycles);
                insn <= advance(insn);
                fetches <= fetches + 1;
            end
            if (ready[p]) begin
                if (!waiting)
                    $fatal(1, "CPU%0d unsolicited reply", p);
                if (!was_store && data[p] !== expect_d)
                    $fatal(1, "CPU%0d load %h returned %h wanted %h cycle %0d",
                           p, address, data[p], expect_d, cycles);
                waiting <= 0;
            end
            if (take) begin
                waiting <= 1;
                was_store <= wr[p];
                address <= addr[p];
                op <= advance(op);
                // A hit samples the line before this edge's stores.
                expect_d <= 32'(mem[line] >> {offset, 3'b0});
                loads <= loads + !wr[p];
            end
            if ((take && wr[p]) !== (store && source[p]))
                $fatal(1, "CPU%0d mismatched store grant", p);
            if (store && source[p] &&
                (d_addr !== addr[p] || wdata !== value[p] || d_size !== size[p]))
                $fatal(1, "CPU%0d crossed store payloads", p);
            if (issue && !write && source[p]) begin
                if (!waiting || was_store || d_addr !== address)
                    $fatal(1, "CPU%0d unexpected miss at %h", p, d_addr);
                // A miss samples memory only once granted the port.
                expect_d <= 32'(mem[index] >> {address[3:0], 3'b0});
                fills <= fills + 1;
            end
            if (cycles == CYCLES &&
                (fetches < CYCLES/100 || loads < CYCLES/100 ||
                 fills < CYCLES/200 || loads - fills < CYCLES/200))
                $fatal(1, "CPU%0d insufficient progress (%0d fetches, %0d loads, %0d fills)",
                       p, fetches, loads, fills);
        end
    end

    initial begin
        wait (cycles == CYCLES+1);
        if (writes < CYCLES/20 || dma_writes < CYCLES/100)
            $fatal(1, "insufficient write coverage");
        $display("SMP reference memory passed with %0d CPU stores and %0d DMA writes", writes, dma_writes);
        $finish;
    end
endmodule
