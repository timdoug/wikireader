// Check the real scheduler, initialization and DFI datapath, including the
// addresses and individual byte enables that a guest boot rarely exercises.
`timescale 1ns/1ps
module primer_open_ddr3_test #(parameter FAST = 0);
    reg app_clk = 0, reset = 1;
    always #(FAST ? 5.10856 : 6.17284) app_clk = !app_clk;
    reg app_cmd_en = 0, app_wr_en = 0;
    reg [2:0] app_cmd = 0;
    reg [27:0] app_addr = 0;
    reg [127:0] app_wdata = 0;
    reg [15:0] app_mask = 0;
    wire app_cmd_ready, app_wr_ready, app_calibrated, app_rd_valid;
    wire [127:0] app_rdata;
    wire rst_n, cke, cs_n, ras_n, cas_n, we_n, odt, align, wstb, wren, rden;
    wire [2:0] bank;
    wire [12:0] addr;
    wire [3:0] enables;
    wire [31:0] wdata;
    reg [1:0] read_pipe = 0;
    wire valid = read_pipe[1];
    reg [1:0] read_beat = 0;
    wire last = valid && read_beat == 3;
    integer training = 0, refreshes = 0, bursts = 0, written = 0, returned = 0;
    wire calibrated = training >= 8;
    reg [12:0] row;
    reg [2:0] active_bank;
    reg active;
    reg [20:0] expected_line;
    reg [15:0] expected_mask;
    reg [127:0] expected_write;
    localparam [127:0] READ_PATTERN = 128'hfe43_12ca_d702_b136_9120_3824_abcd_5678;
    wire [31:0] rdata = READ_PATTERN[32*read_beat +: 32];

    primer_open_ddr3_controller #(.REFRESH_CYCLES(FAST ? 760 : 628)) dut (.*);

    always @(posedge app_clk) begin
        read_pipe <= {read_pipe[0], rden};
        if (valid) read_beat <= read_beat + 1'b1;
        if (reset) begin
            read_pipe <= 0;
            read_beat <= 0;
            active <= 0;
            training <= 0;
        end else if (cke && !cs_n) begin
            case ({ras_n, cas_n, we_n})
                3'b001: begin
                    if (active) $fatal(1, "REF during an active burst");
                    if (app_calibrated) refreshes <= refreshes + 1;
                end
                3'b011: begin
                    if (active) $fatal(1, "ACT before auto-precharge");
                    active <= 1;
                    active_bank <= bank;
                    row <= addr;
                end
                3'b100, 3'b101: begin
                    if (!active || active_bank !== bank || !addr[10])
                        $fatal(1, "Expected ACT followed by auto-precharged CAS");
                    active <= 0;
                    if (align) training <= training + 1;
                    else begin
                        if ({row, bank, addr[9:0]} !== {2'b0, expected_line, 3'b0})
                            $fatal(1, "Incorrect physical row/bank/column for line %h", expected_line);
                        if (we_n !== app_cmd[0]) $fatal(1, "Incorrect CAS direction");
                        bursts <= bursts + 1;
                    end
                end
            endcase
        end
        if (wren) begin
            if (enables !== ~expected_mask[4*(written%4) +: 4] ||
                    wdata !== expected_write[32*(written%4) +: 32])
                $fatal(1, "Incorrect write data or byte enables on beat %0d", written);
            written <= written + 1;
        end
        if (app_rd_valid) begin
            if (app_rdata !== READ_PATTERN) $fatal(1, "Incorrect read line %h", app_rdata);
            returned <= returned + 1;
        end
    end

    task automatic transact(input [20:0] line, input [15:0] mask, input read_cmd);
        begin
            @(negedge app_clk);
            while (!app_cmd_ready) @(negedge app_clk);
            expected_line = line;
            expected_mask = mask;
            expected_write = {32'h1357_9bdf, 32'h89ab_cdef, 11'h305, line, 11'h012, ~line};
            app_cmd = {2'b0, read_cmd};
            app_cmd_en = 1;
            app_wr_en = !read_cmd;
            app_addr = {3'b0, line[20], 1'b0, line[19:0], 3'b0};
            app_wdata = expected_write;
            app_mask = mask;
            @(negedge app_clk);
            app_cmd_en = 0;
            app_wr_en = 0;
            // The cache can reuse its mailbox immediately after acceptance.
            app_addr = 'x;
            app_wdata = 'x;
            app_mask = 'x;
        end
    endtask

    integer i;
    initial begin
        repeat (4) @(negedge app_clk);
        reset = 0;
        for (i = 0; i < 256; i = i + 1) begin
            // Exercise all bank bits and both sides of the 16 MiB boundary.
            transact(i[0] ? 21'h1fffff - i*127 : i*129, ~(16'h1 << (i % 16)), 0);
            transact(i[0] ? 21'h100000 : 21'h0fffff, 16'h0, 1);
        end
        wait (returned == 256);
        if (written != 1024 || bursts != 512 || refreshes < 5)
            $fatal(1, "Burst/refresh counts %0d %0d %0d", written, bursts, refreshes);
        $display("Open DDR3 matched 512 bursts, all byte enables, high addresses and %0d runtime refreshes", refreshes);
        $finish;
    end
    initial begin
        repeat (150000) @(posedge app_clk);
        $fatal(1, "DDR3 controller timed out");
    end
endmodule
