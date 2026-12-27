// Drive the CPU ports through the real address decoder, cache and DDR3
// mailbox. Keep just the final line of each 16 MiB region in the model.
// They all conflict in the cache and differ only in the three bank bits.
`timescale 1ps/1ps
module primer_ram_size_test #(parameter integer RAM_BITS = 27);
    localparam integer REGIONS = 1 << (RAM_BITS - 24);
    reg clk = 0, app_clk = 0, reset_n = 0;
    always #7716 clk = !clk;
    always #5109 app_clk = !app_clk;
    wire cmd_en;
    wire [2:0] cmd;
    wire [27:0] addr;
    wire [127:0] wdata;
    wire [15:0] mask;
    reg [127:0] rdata;
    reg valid = 0;
    wikireader_primer20k_stock_soc #(.RAM_BITS(RAM_BITS), .PANEL(0), .HDMI(1)) dut (
        .clk(clk), .pixel_clk(clk), .app_clk(app_clk), .reset_n(reset_n),
        .buttons(3'b0), .uart_rx(1'b1), .touch_rx(1'b1), .sd_miso(1'b1), .power_press(1'b0),
        .app_calibrated(1'b1), .app_cmd_ready(1'b1), .app_wr_ready(1'b1),
        .app_cmd_en(cmd_en), .app_cmd(cmd), .app_addr(addr), .app_wdata(wdata),
        .app_mask(mask), .app_rdata(rdata), .app_rd_valid(valid)
    );
    reg [31:0] words [0:REGIONS-1];
    wire [2:0] region = addr[26:24];
    always @(posedge app_clk) begin
        valid <= 0;
        if (cmd_en) begin
            if (addr[27] || addr[23] || addr[2:0] || region >= REGIONS)
                $fatal(1, "Invalid DDR3 address %h", addr);
            if (cmd == 1) begin
                // An instruction prefetch can also read the following line.
                rdata <= {&addr[22:3] ? words[region] : 32'b0, 96'b0};
                valid <= 1;
            end else begin
                if (!(&addr[22:3]) || mask !== 16'h0fff)
                    $fatal(1, "Unexpected write %h mask %h", addr, mask);
                words[region] <= wdata[127:96];
            end
        end
    end

    reg req = 0, store = 0, fetch = 0;
    reg [31:0] address, value;
    task automatic access(input [31:0] a, input wr, input [31:0] data);
        begin
            @(negedge clk);
            address = a;
            value = data;
            store = wr;
            req = 1;
            do @(posedge clk); while (dut.soc.c_d_busy);
            @(negedge clk);
            req = 0;
            do @(posedge clk); while (!dut.soc.c_d_ready);
            if (!wr && dut.soc.d_rdata !== data)
                $fatal(1, "Read %h from %h, expected %h", dut.soc.d_rdata, a, data);
        end
    endtask
    integer i;
    initial begin
        force dut.soc.c_i_req = fetch;
        force dut.soc.c_i_addr = address;
        force dut.soc.c_d_req = req;
        force dut.soc.c_d_addr = address;
        force dut.soc.c_d_wdata = value;
        force dut.soc.c_d_size = 2'd2;
        force dut.soc.c_d_write = store;
        repeat (10) @(negedge clk);
        reset_n = 1;
        wait (!dut.fabric_reset);
        access(32'h00301604, 1, 32'h00001236);
        access(32'h00301604, 0, RAM_BITS == 27 ? 32'h57511236 : 32'h00001236);
        for (i = 0; i < REGIONS; i = i + 1)
            access(32'h10fffffc + (i << 24), 1, 32'hfeed1200 + i);
        for (i = 0; i < REGIONS; i = i + 1)
            access(32'h10fffffc + (i << 24), 0, 32'hfeed1200 + i);
        for (i = 0; i < REGIONS; i = i + 1) begin
            @(negedge clk);
            address = 32'h10fffffc + (i << 24);
            fetch = 1;
            do @(posedge clk); while (!dut.soc.c_i_ready);
            if (dut.soc.c_i_rdata !== 16'h1200 + i[15:0])
                $fatal(1, "Wrong instruction %h at %h", dut.soc.c_i_rdata, address);
            @(negedge clk);
            fetch = 0;
        end
        if (dut.soc.external(32'h10000000 + (1 << RAM_BITS)))
            $fatal(1, "RAM wraps at end of window");
        access(32'h00301afc, 1, 32'h17fe8055);
        if (dut.native_base[RAM_BITS-7] !== (RAM_BITS == 27))
            $fatal(1, "Wrong framebuffer range");
        if (RAM_BITS == 27 && dut.native_base[RAM_BITS-8:0] !== 20'hffd00)
            $fatal(1, "Truncated framebuffer address");
        $display("%0d MiB: CTL, CPU data and instruction ports, RAM limit and video base passed", REGIONS*16);
        $finish;
    end
    initial #500000000 $fatal(1, "RAM test timed out at %h", address);
endmodule
