`timescale 1ns/1ps
module primer_ddr3_test;
    reg clk = 0, app_clk = 0, reset_n = 1;
    always #19 clk = !clk;
    always #5 app_clk = !app_clk;
    reg valid = 0, write = 0;
    reg [24:0] addr = 0;
    reg [1:0] size = 0;
    reg [31:0] wdata = 0;
    wire ready;
    wire [31:0] rdata;

    reg calibrated = 0, rd_valid = 0;
    integer tick = 0, writes = 0, reads = 0, read_delay = 0;
    wire cmd_ready = tick % 4 == 0 || tick % 4 == 2;
    wire wr_ready = tick % 5 == 2;
    wire cmd_en, wr_en;
    wire [2:0] cmd;
    wire [27:0] app_addr;
    wire [127:0] app_wdata;
    wire [15:0] app_mask;
    reg [127:0] app_rdata;
    reg [127:0] lines [0:3];
    integer i;
    wire [1:0] line = {app_addr[24], app_addr[3]};

    primer_ddr3_bridge dut (
        .reset_n(reset_n), .cpu_clk(clk),
        .cpu_valid(valid), .cpu_write(write), .cpu_addr(addr), .cpu_size(size),
        .cpu_wdata(wdata), .cpu_ready(ready), .cpu_rdata(rdata),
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
            if (!calibrated || !cmd_ready || app_addr[27:24] !== {3'b0, addr[24]} ||
                app_addr[23] !== 1'b0 || app_addr[22:0] !== {addr[23:4], 3'b0})
                $fatal(1, "Incorrect DDR3 command address or timing at %h", addr);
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
        @(posedge clk);
        while (!ready) @(posedge clk);
        if (!store && rdata !== value)
            $fatal(1, "Read %h at %h, expected %h", rdata, a, value);
        @(negedge clk);
        valid = 0;
    endtask

    initial begin
        lines[0] = '1;
        lines[2] = '1;
        lines[3] = '1;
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
        if (writes != 5 || reads != 6)
            $fatal(1, "DDR3 bridge duplicated or dropped a transfer");
        $display("C33 DDR3 bridge passed bank separation, byte masks, and stalled transfers across two clocks");
        $finish;
    end

    initial begin
        #10000;
        $fatal(1, "Timed out waiting for the DDR3 bridge");
    end
endmodule
