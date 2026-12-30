// Compare the core with the emulator's trace, one retired word at a time.
module c33_test #(parameter WIDE_FETCH = 0);
    localparam integer RAM_SIZE = 8192;

    reg clk = 0;
    always #5 clk = !clk;

    reg reset = 1;
    reg irq_valid = 0, nmi = 0;
    reg [7:0] irq_vector = 0;
    reg [3:0] irq_level = 0;
    wire irq_ack, sleeping, fault;

    wire i_req, d_req, d_write, retire_valid;
    wire [31:0] i_addr, d_addr, d_wdata, retire_pc;
    wire [1:0] d_size;
    wire [15:0] retire_insn;

    integer cycle = 0;
    reg no_wait;
    reg [7:0] ram [0:RAM_SIZE-1];

    function automatic [12:0] ram_index(input [31:0] address);
        ram_index = address[12:0] + (address[31:16] == 16'h0006 ? 13'h1800 : 13'h0000);
    endfunction

    // Both ports register a request and answer in a later cycle. The wait
    // patterns have different periods, so the stalls drift against each other.
    reg i_pending = 0, d_pending = 0, d_pending_write = 0;
    reg [31:0] i_address = 0, d_address = 0;
    reg [1:0] d_pending_size = 0;
    wire i_ready = i_pending && (no_wait || cycle % 5 != 3);
    wire [15:0] i_rdata = i_ready ? {ram[ram_index(i_address + 32'd1)], ram[ram_index(i_address)]} : 16'hdead;
    wire d_ready = d_pending && (no_wait || cycle % 7 == 3 || cycle % 7 == 5 || cycle % 7 == 6);
    // Some reads show their data with d_early in a cycle before d_ready.
    wire d_early = d_pending && !d_pending_write && !d_ready && cycle % 3 != 0;
    wire d_busy = !no_wait && cycle % 11 == 4;
    wire [7:0] byte0 = ram[ram_index(d_address)];
    wire [7:0] byte1 = ram[ram_index(d_address + 32'd1)];
    wire [7:0] byte2 = ram[ram_index(d_address + 32'd2)];
    wire [7:0] byte3 = ram[ram_index(d_address + 32'd3)];
    wire [31:0] d_rdata = !(d_ready || d_early) || d_pending_write ? 32'hbadbadba :
                          d_pending_size == 0 ? {24'hbadbad, byte0} :
                          d_pending_size == 1 ? {16'hdead, byte1, byte0} :
                          {byte3, byte2, byte1, byte0};
    wire d_accept = d_req && !d_busy && (!d_pending || d_ready);

    c33_core #(.WIDE_FETCH(WIDE_FETCH)) dut (
        .clk(clk), .reset(reset),
        .i_req(i_req), .i_addr(i_addr), .i_ready(i_ready), .i_rdata(i_rdata),
        .i_upper({ram[ram_index(i_address | 3)], ram[ram_index(i_address | 2)]}),
        .d_copy(), .d_wide(), .d_upper(), .i_hint(),
        .d_req(d_req), .d_write(d_write), .d_addr(d_addr), .d_size(d_size), .d_wdata(d_wdata),
        .d_busy(d_busy), .d_ready(d_ready), .snoop(29'b0), .d_early(d_early), .d_rdata(d_rdata),
        .irq_valid(irq_valid), .irq_vector(irq_vector), .irq_level(irq_level),
        .irq_ack(irq_ack), .nmi(nmi), .wake(1'b0), .sleeping(sleeping), .fault(fault),
        .retire_valid(retire_valid), .retire_pc(retire_pc), .retire_insn(retire_insn),
        // A PE: the extended personality's inputs at their idle values.
        .extended(1'b0), .i_fault(1'b0), .i_cause(4'd0), .d_fault(1'b0), .d_cause(4'd0),
        .d_xlat_ok(1'b1), .d_paddr(32'd0), .mem_idle(1'b1)
    );

    integer image, trace;
    reg [7:0] event_type;
    integer retired = 0, writes = 0, stalls = 0, irq_count = 0, pairs = 0;
    integer cross_pairs = 0;

    task automatic next_event;
        if ($fscanf(trace, "%s", event_type) != 1)
            $fatal(1, "unexpected end of trace after %0d words", retired);
    endtask

    string image_path, trace_path;
    initial begin
        no_wait = $test$plusargs("no_wait");
        if (!$value$plusargs("image=%s", image_path))
            image_path = "build/ram.bin";
        if (!$value$plusargs("trace=%s", trace_path))
            trace_path = "build/trace.txt";
        image = $fopen(image_path, "rb");
        if (image == 0)
            $fatal(1, "cannot open test image");
        if ($fread(ram, image) != RAM_SIZE)
            $fatal(1, "incomplete test image");
        $fclose(image);
        trace = $fopen(trace_path, "r");
        if (trace == 0)
            $fatal(1, "cannot open reference trace");
        next_event();
        repeat (3) @(negedge clk);
        reset = 0;
    end

    task automatic check32(input string name, input [31:0] actual, input [31:0] expected);
        if (actual !== expected)
            $fatal(1, "%s after word %0d (PC %08x): got %08x, expected %08x",
                   name, retired, retire_pc, actual, expected);
    endtask

    reg store_issued, store_pair;
    reg [31:0] store_address, store_value;
    reg [1:0] store_size;
    task automatic check_write;
        reg [31:0] address, value, mask;
        integer count, i;
        begin
            if (event_type != "W" || $fscanf(trace, "%h %h %h", address, count, value) != 3)
                $fatal(1, "unexpected write at %08x after word %0d", store_address, retired);
            check32("write address", store_address, address);
            check32("write size", 32'd1 << store_size, count);
            mask = count == 1 ? 32'hff : count == 2 ? 32'hffff : 32'hffffffff;
            check32("write data", store_value & mask, value);
            for (i = 0; i < count; i = i + 1)
                ram[ram_index(store_address + i)] <= store_value[8*i +: 8];
            writes = writes + 1;
            next_event();
        end
    endtask

    // The register file as of the last retired word. Execute results arrive
    // with the retirement and a load result one or more cycles later.
    reg [31:0] shadow [0:15];
    reg [31:0] awaited_value;
    reg [3:0] awaited_reg;
    reg awaited = 0, load_issued;
    reg [3:0] load_reg;
    integer r;
    initial for (r = 0; r < 16; r = r + 1) shadow[r] = 0;

    // A paired store issues before the edge that reports its retirement.
    // The trace records the prefix first, then the write and the consumer.
    reg prefix_seen = 0;
    reg [31:0] pair_pc;
    reg [12:0] pair_prefix;
    task automatic check_retirement(input bit prefix, input [31:0] consumer_pc,
                                    input [12:0] prefix_bits);
        reg [31:0] at, expected_word, pc, psr, sp, alr, ahr, ttbr, idir, asleep, value;
        integer i, expected_irqs;
        begin
            if (event_type != "R" ||
                $fscanf(trace, "%h %h %h %h %h %h %h %h %h %h",
                        at, expected_word, pc, psr, sp, alr, ahr, ttbr, idir, asleep) != 10)
                $fatal(1, "unexpected retirement at %08x after word %0d", retire_pc, retired);
            retired = retired + 1;
            if (prefix) begin
                pairs = pairs + 1;
                if (!consumer_pc[1])
                    cross_pairs = cross_pairs + 1;
                check32("paired prefix PC", consumer_pc - 2, at);
                check32("paired prefix", {16'b0, 3'b110, prefix_bits}, expected_word);
                check32("prefix successor", consumer_pc, pc);
                // The consumer's record checks the registers after both
                // words, including exception entry for a faulting pair.
                for (i = 0; i < 16; i = i + 1)
                    if ($fscanf(trace, "%h", value) != 1)
                        $fatal(1, "incomplete prefix register state");
            end else begin
                check32("retired PC", retire_pc, at);
                check32("instruction", {16'b0, retire_insn}, expected_word);
                check32("next PC", dut.pc, pc);
                check32("PSR", dut.psr, psr);
                check32("SP", dut.sp, sp);
                check32("ALR", dut.alr, alr);
                check32("AHR", dut.ahr, ahr);
                check32("TTBR", dut.ttbr, ttbr);
                check32("IDIR", dut.idir, idir);
                check32("sleeping", {31'b0, sleeping}, asleep);
                // Instructions that retire while a load is in flight leave its
                // register alone, so the trace still shows the loaded value.
                for (i = 0; i < 16; i = i + 1) begin
                    if ($fscanf(trace, "%h", value) != 1)
                        $fatal(1, "incomplete register state");
                    if (load_issued && load_reg == i[3:0]) begin
                        awaited = 1;
                        awaited_reg = i[3:0];
                        awaited_value = value;
                    end else if (awaited && awaited_reg == i[3:0]) begin
                        check32($sformatf("awaited r%0d", i), awaited_value, value);
                    end else begin
                        check32($sformatf("r%0d", i), shadow[i], value);
                    end
                end
            end
            next_event();
            case (event_type)
                "I": begin
                    if ($fscanf(trace, "%h %h", irq_vector, irq_level) != 2)
                        $fatal(1, "incomplete IRQ event");
                    irq_valid = 1;
                    // The trace raises the request between two words. Load
                    // the core's request stage as if it had arrived a
                    // cycle earlier.
                    dut.irq_above = irq_level > dut.psr[11:8];
                    dut.irq_vector_q = irq_vector;
                    dut.irq_level_q = irq_level;
                    dut.irq_hold = 0;
                    next_event();
                end
                "N": begin
                    nmi = 1;
                    next_event();
                end
                "E": begin
                    if (!sleeping || irq_count != expected_irqs_at_end() || (!no_wait && stalls == 0))
                        $fatal(1, "missing sleep, interrupt acknowledgement or bus stall");
                    if (WIDE_FETCH && image_path == "build/ram.bin" &&
                            (cross_pairs == 0 || pairs == cross_pairs))
                        $fatal(1, "directed fixture must cover aligned and cross-fetch pairs");
                    $display("C33 RTL matched %0d retirements and %0d writes (%0d cycles, %0d stalled, %0d pairs, %0d crossing)",
                             retired, writes, cycle, stalls, pairs, cross_pairs);
                    $fclose(trace);
                    $finish;
                end
                default: begin end
            endcase
        end
    endtask

    function automatic integer expected_irqs_at_end;
        integer count;
        begin
            if ($fscanf(trace, "%d", count) != 1)
                $fatal(1, "missing expected IRQ count");
            expected_irqs_at_end = count;
        end
    endfunction

    always @(posedge clk) begin
        if (!reset) begin
            // Sample this cycle's requests and register writes before the edge.
            if (dut.w2_en) begin
                shadow[dut.w2_idx] = dut.m_data;
                if (awaited && awaited_reg == dut.w2_idx) begin
                    check32($sformatf("loaded r%0d", awaited_reg), dut.m_data, awaited_value);
                    awaited = 0;
                end
            end
            if (dut.w1_en)
                shadow[dut.w1_idx] = dut.w1_data;
            load_issued = dut.issue && !d_write && dut.req_dest == 3'd1;
            load_reg = dut.req_idx;
            if (load_issued && awaited && awaited_reg == load_reg)
                awaited = 0;  // A later load replaces the register before the first arrives.
            if (d_accept !== dut.issue)
                $fatal(1, "core and memory disagree on an accepted request");
            if (d_pending && !d_ready)
                stalls = stalls + 1;
            store_issued = d_accept && d_write;
            store_pair = dut.x_valid && dut.x_pair;
            store_address = d_addr;
            store_value = d_wdata;
            store_size = d_size;
            if (store_issued && store_pair && !prefix_seen) begin
                pair_pc = dut.x_pc;
                pair_prefix = dut.x_prefix;
            end
            if (d_ready || !d_pending)
                d_pending <= d_accept;
            if (d_accept) begin
                d_address <= d_addr;
                d_pending_size <= d_size;
                d_pending_write <= d_write;
            end
            i_pending <= i_req;
            i_address <= i_addr;
            cycle <= cycle + 1;
            nmi <= 0;

            #1;
            if (fault)
                $fatal(1, "RTL fault at %08x after word %0d", dut.pc, retired);
            if (irq_ack) begin
                if (!irq_valid)
                    $fatal(1, "IRQ acknowledged without a request");
                irq_valid = 0;
                irq_count = irq_count + 1;
            end
            if (store_issued) begin
                if (store_pair && !prefix_seen) begin
                    check_retirement(1, pair_pc, pair_prefix);
                    prefix_seen = 1;
                end
                check_write();
            end
            if (retire_valid) begin
                if (prefix_seen) begin
                    if (!dut.retire_pair || retire_pc !== pair_pc || dut.retire_prefix !== pair_prefix)
                        $fatal(1, "missing paired retirement after store at %08x", pair_pc);
                    prefix_seen = 0;
                end else if (dut.retire_pair)
                    check_retirement(1, retire_pc, dut.retire_prefix);
                check_retirement(0, 0, 0);
            end
            if (cycle == 2000000)
                $fatal(1, "timeout after %0d words (PC %08x)", retired, dut.pc);
        end
    end
endmodule
