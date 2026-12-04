module c33_test #(parameter PIPELINED = 0, parameter DECODE_AFTER_FETCH = 0);
    localparam integer RAM_SIZE = 8192;

    reg clk = 0;
    always #5 clk = !clk;

    reg reset = 1;
    reg irq_valid = 0, nmi = 0;
    reg [7:0] irq_vector = 0;
    reg [3:0] irq_level = 0;
    wire irq_ack, sleeping, fault;

    wire mem_valid, mem_fetch, mem_write, retire_valid;
    wire mem_peek;
    wire mem_early_valid, mem_early_write;
    wire [31:0] mem_addr, mem_wdata, mem_peek_addr, retire_pc;
    wire [31:0] mem_early_addr, mem_early_wdata;
    wire [1:0] mem_size;
    wire [1:0] mem_early_size;
    wire [15:0] retire_insn;

    integer cycle = 0;
    reg no_wait, enable_peek;
    wire mem_ready = no_wait || (cycle % 7 == 3 || cycle % 7 == 5);
    wire mem_peek_ready = enable_peek && mem_peek && !mem_write && (no_wait || cycle % 4 != 2);
    reg [7:0] ram [0:RAM_SIZE-1];

    function automatic [12:0] ram_index(input [31:0] address);
        ram_index = address[12:0] + (address[31:16] == 16'h0006 ? 13'h1800 : 13'h0000);
    endfunction

    wire [7:0] byte0 = ram[ram_index(mem_addr)];
    wire [7:0] byte1 = ram[ram_index(mem_addr + 32'd1)];
    wire [7:0] byte2 = ram[ram_index(mem_addr + 32'd2)];
    wire [7:0] byte3 = ram[ram_index(mem_addr + 32'd3)];
    wire [31:0] mem_rdata = mem_size == 0 ? {24'hbadbad, byte0} :
                            mem_size == 1 ? {16'hdead, byte1, byte0} :
                            {byte3, byte2, byte1, byte0};
    wire [15:0] mem_peek_data = {ram[ram_index(mem_peek_addr + 32'd1)], ram[ram_index(mem_peek_addr)]};

    c33_core #(.PIPELINED(PIPELINED), .DECODE_AFTER_FETCH(DECODE_AFTER_FETCH)) dut (
        .clk(clk), .reset(reset),
        .mem_valid(mem_valid), .mem_ready(mem_ready), .mem_fetch(mem_fetch), .mem_data_access(),
        .mem_write(mem_write), .mem_addr(mem_addr), .mem_size(mem_size),
        .mem_wdata(mem_wdata), .mem_rdata(mem_rdata),
        .mem_early_valid(mem_early_valid), .mem_early_addr(mem_early_addr), .mem_early_write(mem_early_write),
        .mem_early_size(mem_early_size), .mem_early_wdata(mem_early_wdata),
        .mem_peek(mem_peek), .mem_peek_addr(mem_peek_addr), .mem_peek_ready(mem_peek_ready),
        .mem_peek_data(mem_peek_data), .mem_peek_advance(),
        .irq_valid(irq_valid), .irq_vector(irq_vector), .irq_level(irq_level),
        .irq_ack(irq_ack), .nmi(nmi), .wake(1'b0), .sleeping(sleeping), .fault(fault),
        .retire_valid(retire_valid), .retire_pc(retire_pc), .retire_insn(retire_insn)
    );

    integer image, trace;
    reg [7:0] event_type;
    integer retired = 0, writes = 0, stalls = 0, irq_count = 0;

    task automatic next_event;
        if ($fscanf(trace, "%s", event_type) != 1)
            $fatal(1, "unexpected end of trace after %0d words", retired);
    endtask

    string image_path, trace_path;
    initial begin
        no_wait = $test$plusargs("no_wait");
        enable_peek = $test$plusargs("peek");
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

    task automatic check_write;
        reg [31:0] address, value, mask;
        integer count, i;
        begin
            if (event_type != "W" || $fscanf(trace, "%h %h %h", address, count, value) != 3)
                $fatal(1, "unexpected write at %08x after word %0d", mem_addr, retired);
            check32("write address", mem_addr, address);
            check32("write size", 32'd1 << mem_size, count);
            mask = count == 1 ? 32'hff : count == 2 ? 32'hffff : 32'hffffffff;
            check32("write data", mem_wdata & mask, value);
            for (i = 0; i < count; i = i + 1)
                ram[ram_index(mem_addr + i)] <= mem_wdata[8*i +: 8];
            writes = writes + 1;
            next_event();
        end
    endtask

    task automatic check_retirement;
        reg [31:0] at, expected_word, pc, psr, sp, alr, ahr, ttbr, idir, asleep, value;
        integer i, expected_irqs;
        begin
            if (event_type != "R" ||
                $fscanf(trace, "%h %h %h %h %h %h %h %h %h %h",
                        at, expected_word, pc, psr, sp, alr, ahr, ttbr, idir, asleep) != 10)
                $fatal(1, "unexpected retirement at %08x after word %0d", retire_pc, retired);
            retired = retired + 1;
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
            for (i = 0; i < 16; i = i + 1) begin
                if ($fscanf(trace, "%h", value) != 1)
                    $fatal(1, "incomplete register state");
                check32($sformatf("r%0d", i), dut.gpr[i], value);
            end
            next_event();
            case (event_type)
                "I": begin
                    if ($fscanf(trace, "%h %h", irq_vector, irq_level) != 2)
                        $fatal(1, "incomplete IRQ event");
                    irq_valid = 1;
                    next_event();
                end
                "N": begin
                    nmi = 1;
                    next_event();
                end
                "E": begin
                    if ($fscanf(trace, "%d", expected_irqs) != 1)
                        $fatal(1, "missing expected IRQ count");
                    if (!sleeping || irq_count != expected_irqs || (!no_wait && stalls == 0))
                        $fatal(1, "missing sleep, interrupt acknowledgement or bus stall");
                    $display("C33 RTL matched %0d retirements and %0d writes (%0d cycles, %0d stalled)",
                             retired, writes, cycle, stalls);
                    $fclose(trace);
                    $finish;
                end
                default: begin end
            endcase
        end
    endtask

    reg stalled = 0;
    reg [67:0] last_request;
    wire [67:0] request = {mem_addr, mem_wdata, mem_size, mem_fetch, mem_write};
    reg preissued = 0;
    reg [67:0] preissued_request;
    always @(posedge clk) begin
        if (!reset) begin
            if (mem_peek && mem_valid && mem_fetch)
                $fatal(1, "instruction peek overlaps a demand fetch");
            if ((dut.take_irq || dut.take_nmi) && (mem_valid || mem_early_valid))
                $fatal(1, "interrupt entry overlaps a memory request");
            if (stalled && (!mem_valid || request !== last_request))
                $fatal(1, "request changed before acknowledgement");
            if (preissued && (!mem_valid || request !== preissued_request))
                $fatal(1, "preissued access differs from the registered request");
            preissued = mem_early_valid;
            preissued_request = {mem_early_addr, mem_early_wdata, mem_early_size, 1'b0, mem_early_write};
            stalled = mem_valid && !mem_ready;
            last_request = request;
            if (stalled)
                stalls = stalls + 1;
            if (mem_valid && mem_ready && mem_write)
                check_write();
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
            if (retire_valid)
                check_retirement();
            if (cycle == 20000)
                $fatal(1, "timeout after %0d words (PC %08x)", retired, dut.pc);
        end
    end
endmodule
