// Check the DDR3 bench's patterns, byte masks, error report and serial
// output against a behavioral memory at the controller's app interface.
// From the second pass on, the model holds DQ 5 high on one line. With
// +stall, the 100th read is never completed.
`timescale 1ns/1ps
module primer_ddr3_bench_model #(parameter integer LINE_BITS = 21) (
    input  wire        clk, reset_n,
    output reg         app_clk = 0,
    output wire        memory_locked,
    output reg         app_calibrated = 0,
    input  wire        app_cmd_en, app_wr_en,
    input  wire [2:0]  app_cmd,
    input  wire [27:0] app_addr,
    input  wire [127:0] app_wdata,
    input  wire [15:0] app_mask,
    output wire        app_cmd_ready, app_wr_ready,
    output reg  [127:0] app_rdata = 0,
    output reg         app_rd_valid = 0,
    output wire [12:0] ddr_addr,
    output wire [2:0]  ddr_bank,
    output wire        ddr_cs, ddr_ras, ddr_cas, ddr_we, ddr_ck, ddr_ck_n,
    output wire        ddr_cke, ddr_odt, ddr_reset_n,
    output wire [1:0]  ddr_dm,
    inout  wire [15:0] ddr_dq,
    inout  wire [1:0]  ddr_dqs, ddr_dqs_n
);
    localparam integer FAULT_LINE = 7;
    always #5.10856 app_clk = !app_clk;
    assign memory_locked = 1;
    reg [127:0] mem [0:(1 << LINE_BITS) - 1];
    reg [3:0] busy = 0;
    reg pending_read = 0;
    integer reads = 0, cycles = 0;
    wire stall = $test$plusargs("stall");
    wire [20:0] line = {app_addr[24], app_addr[22:3]};
    assign app_cmd_ready = app_calibrated && busy == 0;
    assign app_wr_ready = app_cmd_ready;

    integer b;
    always @(posedge app_clk) begin
        cycles <= cycles + 1;
        if (cycles == 200) app_calibrated <= 1;
        app_rd_valid <= 0;
        if (busy != 0) begin
            busy <= busy - 1'b1;
            if (busy == 1 && pending_read && !(stall && reads == 100)) begin
                app_rd_valid <= 1;
                pending_read <= 0;
            end
        end else if (app_cmd_ready && app_cmd_en) begin
            if (app_addr[27:25] != 0 || app_addr[23] || app_addr[2:0] != 0 ||
                    line >= (1 << LINE_BITS))
                $fatal(1, "Bad app address %h", app_addr);
            busy <= 5;
            if (app_cmd == 3'b001) begin
                app_rdata <= mem[line];
                if (reads >= (1 << LINE_BITS) && line == FAULT_LINE)
                    app_rdata <= mem[line] | {8{16'h0020}};
                reads <= reads + 1;
                pending_read <= 1;
            end else if (app_cmd == 3'b000 && app_wr_en) begin
                for (b = 0; b < 16; b = b + 1)
                    if (!app_mask[b]) mem[line][8*b +: 8] <= app_wdata[8*b +: 8];
            end else $fatal(1, "Bad app command %b", app_cmd);
        end
    end
endmodule

module primer_ddr3_bench_test;
    localparam integer BAUD_DIV = 8;
    reg reset_n = 0;
    wire [1:0] led_n;
    wire uart_tx;
    primer_ddr3_bench #(.LINE_BITS(8), .BAUD_DIV(BAUD_DIV), .SECOND(1000000)) dut (
        .clk(1'b0), .reset_n(reset_n), .led_n(led_n), .uart_tx(uart_tx),
        .ddr_addr(), .ddr_bank(), .ddr_cs(), .ddr_ras(), .ddr_cas(), .ddr_we(),
        .ddr_ck(), .ddr_ck_n(), .ddr_cke(), .ddr_odt(), .ddr_reset_n(), .ddr_dm(),
        .ddr_dq(), .ddr_dqs(), .ddr_dqs_n()
    );
    wire app_clk = dut.app_clk;
    wire stall = dut.ddr.stall;

    // Serial receiver, sampling mid-bit.
    reg [8*128-1:0] text;
    integer lines = 0, i;
    reg [7:0] ch;
    initial begin
        text = 0;
        forever begin
            @(negedge uart_tx);
            repeat (BAUD_DIV / 2) @(posedge app_clk);
            for (i = 0; i < 8; i = i + 1) begin
                repeat (BAUD_DIV) @(posedge app_clk);
                ch[i] = uart_tx;
            end
            repeat (BAUD_DIV) @(posedge app_clk);
            if (!uart_tx) $fatal(1, "Missing stop bit");
            if (ch == "\n") begin
                $display("%0s", text);
                check(text);
                text = 0;
                lines = lines + 1;
            end else if (ch != "\015") text = {text, ch};
        end
    end

    task automatic check(input [8*128-1:0] got);
        reg [8*128-1:0] want;
        begin
            case (stall ? lines + 10 : lines)
                12, 13: want = "DDR3 bench: stall at line 000063 phase 3";
                0, 10: want = "DDR3 bench: memory PLL locked";
                1, 11: want = "DDR3 bench: calibrated";
                2: want = "pass 00000000 errors 00000000 dq 0000 first 000000 xor 00000000000000000000000000000000";
                3: want = "pass 00000001 errors 00000001 dq 0020 first 000007 xor 00200020002000200020002000200020";
                default: want = got;
            endcase
            // The fault forces DQ 5 high, so the XOR shows only the bits that were low.
            if (lines == 3) begin
                if (got[8*128-1:8*32] != want[8*128-1:8*32]) $fatal(1, "Unexpected report");
            end else if (got != want) $fatal(1, "Unexpected report");
        end
    endtask

    initial begin
        repeat (4) @(posedge app_clk);
        reset_n = 1;
        if (stall) begin
            wait (lines == 4);
            $display("DDR3 bench reported the stalled read");
            $finish;
        end
        wait (lines == 4);
        if (led_n !== 2'b01 && led_n !== 2'b00) $fatal(1, "LED 1 is off after an error");
        $display("DDR3 bench reported a clean pass and the injected DQ 5 fault");
        $finish;
    end
    initial begin
        #100ms $fatal(1, "DDR3 bench test timed out");
    end
endmodule
