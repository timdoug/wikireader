`timescale 1ps/1ps
module primer_perf_test #(parameter WIDE_FETCH = 0);
    localparam [31:0] DDR_BASE = 32'h10000000, IVRAM_BASE = 32'h00080000;
    localparam [31:0] DDR_DATA = 32'h10c00000, DDR_COPY = DDR_DATA + 32'h80000;
    localparam integer PASSES = 64;
    reg clk = 0, app_clk = 0, reset = 1;
    integer half_period, ddr_read_clocks;
    initial begin
        if (!$value$plusargs("half_period=%d", half_period))
            half_period = 8333;
        if (!$value$plusargs("ddr_read_clocks=%d", ddr_read_clocks))
            ddr_read_clocks = 5;
        forever #half_period clk = !clk;
    end
    always #5022 app_clk = !app_clk;

    wire i_req, d_req, d_write, retire_valid, fault;
    wire [31:0] i_addr, d_addr, d_wdata, retire_pc;
    wire [1:0] d_size;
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

    // Internal RAM and the reset vector answer in the cycle after a
    // request, the way the board's block RAM does.
    wire ext_i_ready, ext_d_busy, ext_d_store_busy, ext_d_ready;
    wire [15:0] ext_i_rdata, ext_i_upper;
    wire [31:0] ext_d_rdata;
    reg i_local, d_local, pend;
    reg [31:0] i_addr_q, d_addr_q;
    wire i_ddr = i_addr[31:25] == DDR_BASE[31:25];
    wire d_ddr = d_addr[31:25] == DDR_BASE[31:25];
    wire d_ready = d_local || ext_d_ready;
    wire d_busy = d_write ? ext_d_store_busy : ext_d_busy;
    wire d_accept = d_req && !d_busy && (!pend || d_ready);
    wire [31:0] local_word = image[d_addr_q[11:4]][{d_addr_q[3:2], 5'b0} +: 32];
    wire [31:0] local_data = d_addr_q == 32'h00c00000 ? entry : local_word >> {d_addr_q[1:0], 3'b0};
    always @(posedge clk) begin
        i_local <= i_req && !i_ddr && !reset;
        i_addr_q <= i_addr;
        d_local <= d_accept && !d_ddr;
        d_addr_q <= d_addr;
        if (reset) begin
            pend <= 0;
        end else begin
            if (d_ready)
                pend <= 0;
            if (d_accept)
                pend <= 1;
            if (d_accept && !d_ddr && (d_write || (d_addr != 32'h00c00000 &&
                                                   d_addr[31:12] != IVRAM_BASE[31:12])))
                $fatal(1, "Unexpected internal access at %h", d_addr);
        end
    end

    c33_core #(.WIDE_FETCH(WIDE_FETCH)) core (
        .clk(clk), .reset(reset),
        .i_req(i_req), .i_addr(i_addr), .i_hint(), .i_ready(i_local || ext_i_ready),
        .i_rdata(i_local ? image[i_addr_q[11:4]][{i_addr_q[3:1], 4'b0} +: 16] : ext_i_rdata),
        .i_upper(i_local ? image[i_addr_q[11:4]][{i_addr_q[3:2], 5'b10000} +: 16] : ext_i_upper),
        .d_copy(),
        .d_req(d_req), .d_write(d_write), .d_addr(d_addr), .d_size(d_size), .d_wdata(d_wdata),
        .d_busy(d_busy), .d_ready(d_ready), .snoop(29'b0), .d_early(1'b0),
        .d_rdata(d_local ? local_data : ext_d_rdata),
        .irq_valid(1'b0), .irq_vector(8'b0),
        .irq_level(4'b0), .irq_ack(), .nmi(1'b0), .wake(1'b0), .sleeping(), .fault(fault),
        .retire_valid(retire_valid), .retire_pc(retire_pc), .retire_insn(),
        .extended(1'b0), .i_fault(1'b0), .i_cause(4'd0), .d_fault(1'b0), .d_cause(4'd0),
        .d_xlat_ok(1'b1), .d_paddr(32'd0), .mem_idle(1'b1)
    );

    primer_ddr3_cache cache (
        .reset_n(!reset), .cpu_clk(clk),
        .i_req(i_req && i_ddr), .i_addr(i_addr[24:0]), .i_ready(ext_i_ready), .i_rdata(ext_i_rdata), .i_upper(ext_i_upper),
        .d_window(1'b0), .window_data(128'b0), .window_lanes(16'b0), .window_result(),
        .d_copy(1'b0), .d_store_ready(),
        .d_valid(d_accept && d_ddr), .d_write(d_write), .d_addr(d_addr[24:0]), .d_size(d_size),
        .d_wdata(d_wdata), .d_busy(ext_d_busy), .d_store_busy(ext_d_store_busy),
        .d_ready(ext_d_ready), .d_rdata(ext_d_rdata),
        .v_req(1'b0), .v_line(21'b0), .v_base(), .v_valid(), .v_index(3'b0), .v_word(),
        .stream_line(), .stream_hit(1'b0), .stream_data(128'b0), .stream_taken(),
        .app_clk(app_clk), .app_calibrated(1'b1), .app_cmd_ready(1'b1), .app_wr_ready(1'b1),
        .app_cmd_en(cmd_en), .app_wr_en(wr_en), .app_cmd(cmd), .app_addr(app_addr),
        .app_wdata(app_wdata), .app_mask(app_mask), .app_rd_valid(rd_valid), .app_rdata(app_rdata)
    );

    always @(posedge app_clk) begin
        rd_valid <= read_delay == 1;
        if (read_delay != 0)
            read_delay <= read_delay - 1;
        if (cmd_en) begin
            // A read ahead of the fetch port can reach past the code.
            if (!code_access && !data_access && !copy_access && cmd != 3'b001)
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
        core.regfile.bank_x[6] = PASSES;
        core.regfile.bank_x[7] = DDR_DATA;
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
                if ((core.regfile.newest_m[6] ? core.regfile.bank_m[6] : core.regfile.bank_x[6]) !== 32'd1)
                    $fatal(1, "Benchmark loop counter disagrees with retirement trace");
                $display("%0d cycles in %0d passes", cycles - first_pass, passes - 1);
                $finish;
            end
        end
    end
endmodule
