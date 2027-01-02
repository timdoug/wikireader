`timescale 1ns/1ps
module primer_sd_dma_test #(parameter integer RAM_BITS = 25);
    localparam [31:0] BASE = RAM_BITS == 27 ? 32'h17ff0000 : 32'h10000000;
    localparam [31:0] SOURCE = RAM_BITS == 27 ? 32'h17ff_fffc : 32'h0008_4254;
    reg clk = 0, reset = 1, write = 0;
    always #5 clk = !clk;
    reg [15:0] addr;
    reg [1:0] size = 1;
    reg [31:0] wdata;
    wire selected;
    wire [31:0] rdata;
    reg spi_tx_request = 0, spi_tx_ready = 0, spi_rx_valid = 0;
    reg [31:0] spi_rx_data;
    wire spi_tx_valid, spi_rx_ready;
    wire [31:0] spi_tx_data;
    wire mem_valid, mem_write;
    wire [31:0] mem_addr, mem_wdata;
    wire [1:0] mem_size;
    reg [31:0] mem_rdata;
    reg [31:0] descriptor_count = 1;
    reg descriptor_word = 0;
    reg [31:0] words [0:1];
    reg [7:0] bytes [0:1];
    integer cycle = 0, tx_count = 0;
    wire mem_ready = cycle % 4 == 3;

    wikireader_sd_dma #(.RAM_BITS(RAM_BITS)) dut (.*);

    always @* begin
        case (mem_addr)
            32'h0008_4240: mem_rdata = descriptor_word ? 32'h0002_0000 : 0;
            32'h0008_4244: mem_rdata = descriptor_count;
            32'h0008_4248: mem_rdata = descriptor_word ? SOURCE : 32'h0008_4250;
            32'h0008_424c: mem_rdata = 32'h0030_1704;
            32'h0008_4250: mem_rdata = 32'h0000_005a;
            SOURCE: mem_rdata = 32'h8765_4321;
            32'h1000_ffff: mem_rdata = 32'hcd;
            default: mem_rdata = 0;
        endcase
    end

    always @(posedge clk) begin
        cycle <= cycle + 1;
        if (cycle == 1200)
            $fatal(1, "Timed out waiting for SD DMA");
        if (spi_tx_valid && spi_tx_ready)
            tx_count <= tx_count + 1;
        if (mem_valid && !mem_write && mem_addr == SOURCE && mem_size != 2)
            $fatal(1, "Expected word load");
        if (mem_valid && !mem_write && mem_addr == 32'h1000_ffff && mem_size != 0)
            $fatal(1, "Expected byte load");
        if (mem_valid && mem_ready && mem_write) begin
            case (mem_addr)
                32'h0008_4244: descriptor_count <= mem_wdata;
                BASE + 'h100, BASE + 'h104: begin
                    if (mem_size != 2) $fatal(1, "Expected word write");
                    words[mem_addr[2]] <= mem_wdata;
                end
                BASE + 'h200, BASE + 'h201: begin
                    if (mem_size != 0) $fatal(1, "Expected byte write");
                    bytes[mem_addr[0]] <= mem_wdata[7:0];
                end
                default: $fatal(1, "Unexpected DMA write at %h", mem_addr);
            endcase
        end
    end

    task automatic set_reg(input [15:0] address, input [31:0] value);
        @(negedge clk);
        addr = address;
        wdata = value;
        write = 1;
        @(negedge clk);
        write = 0;
    endtask

    task automatic check_reg(input [15:0] address, input [31:0] value);
        @(negedge clk);
        addr = address;
        #1;
        if (!selected || rdata !== value)
            $fatal(1, "DMA register %h reads %h, expected %h", addr, rdata, value);
    endtask

    task automatic receive(input [31:0] value);
        @(negedge clk);
        spi_rx_data = value;
        spi_rx_valid = 1;
        do @(posedge clk); while (!spi_rx_ready);
        @(negedge clk);
        spi_rx_valid = 0;
    endtask

    task automatic check_transmit(input [31:0] value);
        wait (spi_tx_valid);
        repeat (3) begin
            @(negedge clk);
            if (!spi_tx_valid || spi_tx_data !== value)
                $fatal(1, "DMA lost transmit data under backpressure");
        end
        spi_tx_ready = 1;
        @(negedge clk);
        spi_tx_ready = 0;
    endtask

    initial begin
        repeat (2) @(negedge clk);
        reset = 0;
        set_reg(16'h119c, 1);
        set_reg(16'h0299, 'h99);
        set_reg(16'h1142, 'h8000);
        set_reg(16'h1140, 1);
        set_reg(16'h1146, 'h2000);
        set_reg(16'h1182, 1);
        set_reg(16'h1184, SOURCE[15:0]);
        set_reg(16'h1186, SOURCE[31:16]);
        set_reg(16'h1188, 'h1704);
        set_reg(16'h118a, 'h30);
        set_reg(16'h114c, 1);
        repeat (8) @(negedge clk);
        if (mem_valid || spi_tx_valid) $fatal(1, "TX DMA ran before the first SPI request");
        spi_tx_request = 1;
        @(negedge clk);
        spi_tx_request = 0;
        check_transmit(32'h8765_4321);
        check_reg(16'h1140, 0);
        check_reg(16'h0281, 4);
        set_reg(16'h0281, 4);
        size = 2;
        check_reg(16'h1184, SOURCE + 4);
        // A stalled byte send must increment once and carry into the high half.
        set_reg(16'h1184, 32'h1000_ffff);
        set_reg(16'h1182, 0);
        set_reg(16'h1140, 1);
        set_reg(16'h114c, 1);
        spi_tx_request = 1;
        @(negedge clk);
        spi_tx_request = 0;
        check_transmit(32'hcd);
        check_reg(16'h1184, 32'h1001_0000);
        set_reg(16'h0281, 4);
        size = 1;

        set_reg(16'h1152, 'h8000);
        set_reg(16'h115a, 'h2000);
        set_reg(16'h1194, 'h1700);
        set_reg(16'h1196, 'h30);
        set_reg(16'h1198, 'h0100);
        set_reg(16'h119a, BASE[31:16]);
        set_reg(16'h1192, 1);
        set_reg(16'h1150, 2);
        set_reg(16'h115c, 1);
        receive(32'h1122_3344);
        receive(32'hf0e1_d2c3);
        wait (words[1] === 32'hf0e1_d2c3);
        if (words[0] !== 32'h1122_3344) $fatal(1, "Wrong first word in receive buffer");
        check_reg(16'h1150, 0);
        check_reg(16'h0281, 8);
        set_reg(16'h0281, 8);
        check_reg(16'h0281, 0);

        set_reg(16'h0299, 'h90);
        set_reg(16'h1100, 'h4000);
        set_reg(16'h1102, 8);
        set_reg(16'h029b, 'h10);
        set_reg(16'h029c, 'h10);
        set_reg(16'h1105, 1);
        set_reg(16'h1192, 0);
        set_reg(16'h1198, 'h0200);
        set_reg(16'h1150, 2);
        set_reg(16'h115c, 1);
        receive(32'h89);
        check_transmit(32'h5a);
        wait (descriptor_count == 0);
        receive(32'hab);
        wait (bytes[1] === 8'hab);
        check_reg(16'h029c, 0);
        check_reg(16'h0281, 8);
        if (bytes[0] !== 8'h89 || tx_count != 3)
            $fatal(1, "Incorrect SPI IDMA byte sequence");
        // The descriptor count must survive the source and payload reads,
        // including a borrow across the low half, and leave IDMA armed.
        descriptor_count = 32'h0100_0000;
        descriptor_word = 1;
        set_reg(16'h029c, 'h10);
        set_reg(16'h1198, 'h0200);
        set_reg(16'h1150, 1);
        set_reg(16'h115c, 1);
        receive(32'h67);
        check_transmit(32'h8765_4321);
        wait (descriptor_count == 32'h00ff_ffff);
        check_reg(16'h029c, 'h10);
        if (bytes[0] !== 8'h67) $fatal(1, "Lost RX byte before IDMA word");
        // A 32-bit write sets both halves of an address register, and the
        // control register's low byte extends the count.
        size = 2;
        set_reg(16'h1198, 32'h1234_5678);
        check_reg(16'h1184, 32'h1001_0000);
        check_reg(16'h1188, 32'h0030_1704);
        check_reg(16'h1194, 32'h0030_1700);
        check_reg(16'h1198, 32'h1234_5678);
        size = 1;
        check_reg(16'h1186, 'h1001);
        check_reg(16'h1188, 'h1704);
        check_reg(16'h1194, 'h1700);
        check_reg(16'h119a, 'h1234);
        set_reg(16'h1152, 'h8001);
        set_reg(16'h1150, 'h0002);
        check_reg(16'h1152, 'h8001);
        check_reg(16'h1150, 'h0002);
        $display("SD DMA passed byte and word TX/RX and IDMA with stalled memory and wide registers");
        $finish;
    end
endmodule
