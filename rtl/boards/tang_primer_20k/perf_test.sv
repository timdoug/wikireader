`timescale 1ps/1ps
module primer_perf_test #(
    parameter PIPELINED = 0, parameter integer CACHE_LINES = 0, parameter DECODE_AFTER_FETCH = 0
);
    localparam [31:0] DDR_BASE = 32'h10000000, IVRAM_BASE = 32'h00080000;
    localparam [31:0] DDR_DATA = 32'h10c00000, DDR_COPY = DDR_DATA + 32'h80000;
    localparam integer PASSES = 64;
    reg clk = 0, app_clk = 0, reset = 1;
    integer half_period, ddr_read_clocks;
    initial begin
        if (!$value$plusargs("half_period=%d", half_period))
            half_period = 18519;
        if (!$value$plusargs("ddr_read_clocks=%d", ddr_read_clocks))
            ddr_read_clocks = 5;
        forever #half_period clk = !clk;
    end
    always #5022 app_clk = !app_clk;

    wire valid, fetch, cpu_data_access, peek, peek_advance, write, ddr_ready, peek_ready, retire_valid, fault;
    wire [31:0] addr, peek_addr, wdata, ddr_data, retire_pc;
    wire [15:0] ddr_peek_data;
    wire [1:0] size;
    wire ddr = addr[31:25] == DDR_BASE[31:25];
    wire peek_ddr = peek_addr[31:25] == DDR_BASE[31:25];
    reg internal_ready = 0;
    reg [31:0] ivram_data;
    wire local_peek = peek && !peek_ddr && (!cpu_data_access || ddr);
    wire [31:0] ram_addr = local_peek ? peek_addr : addr;
    wire ivram = ram_addr[31:12] == IVRAM_BASE[31:12];
    wire ivram_instruction = ivram && (fetch || local_peek);
    wire ivram_hit;
    wire ivram_advance;
    wire [12:0] ivram_word;
    wire lookahead = local_peek && peek_addr[1] && peek_advance;
    wire internal_start = valid && !ddr && !internal_ready && !(fetch && ivram_hit);
    wire ivram_access = (internal_start && ivram) || (local_peek && ivram && !ivram_hit) || ivram_advance;
    reg [31:0] entry, loop_branch;
    reg [127:0] image [0:255];
    reg [127:0] memory [0:511];

    wire cmd_en, wr_en;
    wire [2:0] cmd;
    wire [27:0] app_addr;
    wire [127:0] app_wdata;
    wire [15:0] app_mask;
    wire [31:0] byte_addr = DDR_BASE | {7'b0, app_addr[24], app_addr[22:3], 4'b0};
    wire code_access = byte_addr[31:12] == DDR_BASE[31:12];
    wire data_access = byte_addr[31:11] == DDR_DATA[31:11];
    wire copy_access = byte_addr[31:11] == DDR_COPY[31:11];
    wire [8:0] block = code_access ? {1'b0, byte_addr[11:4]} : {1'b1, copy_access, byte_addr[10:4]};
    reg rd_valid = 0;
    reg [127:0] app_rdata;
    integer read_delay = 0, lane;

    c33_core #(.PIPELINED(PIPELINED), .DECODE_AFTER_FETCH(DECODE_AFTER_FETCH)) core (
        .clk(clk), .reset(reset), .mem_valid(valid),
        .mem_ready(ddr ? ddr_ready : internal_ready || (fetch && ivram_hit)),
        .mem_fetch(fetch), .mem_data_access(cpu_data_access),
        .mem_early_valid(), .mem_early_addr(), .mem_early_write(), .mem_early_size(), .mem_early_wdata(),
        .mem_peek(peek), .mem_peek_addr(peek_addr), .mem_peek_advance(peek_advance),
        .mem_peek_ready(peek_ddr ? peek_ready : local_peek && ivram_hit),
        .mem_peek_data(peek_ddr ? ddr_peek_data : peek_addr[1] ? ivram_data[31:16] : ivram_data[15:0]),
        .mem_write(write), .mem_addr(addr), .mem_size(size), .mem_wdata(wdata),
        .mem_rdata(ddr ? ddr_data : ivram_data >> {addr[1:0], 3'b0}),
        .irq_valid(1'b0), .irq_vector(8'b0),
        .irq_level(4'b0), .irq_ack(), .nmi(1'b0), .wake(1'b0), .sleeping(), .fault(fault),
        .retire_valid(retire_valid), .retire_pc(retire_pc), .retire_insn()
    );

    primer_ddr3_bridge #(.CACHE_LINES(CACHE_LINES)) bridge (
        .reset_n(!reset), .cpu_clk(clk), .cpu_valid(valid && ddr), .cpu_fetch(fetch),
        .cpu_write(write), .cpu_addr(addr[24:0]), .cpu_size(size),
        .cpu_wdata(wdata), .cpu_ready(ddr_ready), .cpu_rdata(ddr_data),
        .cpu_peek(peek && peek_ddr), .cpu_peek_addr(peek_addr[24:0]),
        .cpu_peek_ready(peek_ready), .cpu_peek_data(ddr_peek_data),
        .app_clk(app_clk), .app_calibrated(1'b1), .app_cmd_ready(1'b1), .app_wr_ready(1'b1),
        .app_cmd_en(cmd_en), .app_wr_en(wr_en), .app_cmd(cmd), .app_addr(app_addr),
        .app_wdata(app_wdata), .app_mask(app_mask), .app_rd_valid(rd_valid), .app_rdata(app_rdata)
    );

    primer_ram_fetch ram_fetch (
        .clk(clk), .reset(reset), .access(ivram_access), .instruction(ivram_instruction),
        .word_address({3'b0, ram_addr[11:2]}), .hit(ivram_hit), .lookahead(lookahead),
        .advance(ivram_advance), .read_address(ivram_word)
    );

    // Mirror the board's registered internal RAM and model the DDR3 app port.
    always @(posedge clk) begin
        internal_ready <= internal_start;
        if (ivram_access)
            ivram_data <= image[ivram_word[9:2]][{ivram_word[1:0], 5'b0} +: 32];
        if (internal_start && !ivram) begin
            if (addr == 32'h00c00000)
                ivram_data <= entry;
            else
                $fatal(1, "Unexpected internal access at %h", addr);
        end
    end

    always @(posedge app_clk) begin
        rd_valid <= read_delay == 1;
        if (read_delay != 0)
            read_delay <= read_delay - 1;
        if (cmd_en) begin
            if (!code_access && !data_access && !copy_access)
                $fatal(1, "Unexpected DDR3 address %h", app_addr);
            case (cmd)
                3'b000: for (lane = 0; lane < 16; lane = lane + 1)
                    if (wr_en && !app_mask[lane])
                        memory[block][lane*8 +: 8] <= app_wdata[lane*8 +: 8];
                3'b001: begin
                    app_rdata <= memory[block];
                    read_delay <= ddr_read_clocks;
                end
                default: $fatal(1, "Unexpected DDR3 command %h", cmd);
            endcase
        end
    end

    string path;
    integer length, i;
    initial begin
        if (!$value$plusargs("image=%s", path) || !$value$plusargs("length=%d", length))
            $fatal(1, "Expected the benchmark image and function length");
        $readmemh(path, image);
        for (i = 0; i < 256; i = i + 1)
            memory[i] = image[i];
        for (i = 256; i < 512; i = i + 1)
            memory[i] = 0;
        entry = $test$plusargs("ivram") ? IVRAM_BASE : DDR_BASE;
        loop_branch = entry + length - 4;
        repeat (4) @(negedge clk);
        core.gpr[6] = PASSES;
        core.gpr[7] = DDR_DATA;
        reset = 0;
    end

    integer cycles = 0, passes = 0, first_pass;
    always @(posedge clk) if (!reset) begin
        cycles = cycles + 1;
        if (fault || cycles > 1000000)
            $fatal(1, "Benchmark stopped at %h", core.pc);
        if (retire_valid && retire_pc == loop_branch) begin
            passes = passes + 1;
            // Time the middle passes, excluding the cold fill and final exit.
            if (passes == 1)
                first_pass = cycles;
            if (passes == PASSES - 1) begin
                if (core.gpr[6] !== 32'd1)
                    $fatal(1, "Benchmark loop counter disagrees with retirement trace");
                $display("%0d cycles in %0d passes", cycles - first_pass, passes - 1);
                $finish;
            end
        end
    end
endmodule
