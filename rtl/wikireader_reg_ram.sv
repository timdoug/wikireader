// Readable register storage in distributed RAM: 2**ADDR_BITS words of four
// byte lanes. While reset is asserted the words are rewritten with their
// reset values, one a clock, so a reset lasts at least 2**ADDR_BITS clocks.
module wikireader_reg_ram #(
    parameter integer ADDR_BITS = 4,
    parameter [(32 << ADDR_BITS)-1:0] INITIAL = 0
) (
    input wire clk, reset,
    input wire [3:0] lanes,
    input wire [ADDR_BITS-1:0] waddr, raddr,
    input wire [31:0] wdata,
    output wire [31:0] rdata
);
    reg [ADDR_BITS-1:0] sweep = 0;
    wire [ADDR_BITS-1:0] address = reset ? sweep : waddr;
    wire [31:0] data = reset ? INITIAL[{sweep, 5'b0} +: 32] : wdata;
    always @(posedge clk)
        sweep <= reset ? sweep + 1'b1 : {ADDR_BITS{1'b0}};

    genvar lane;
    generate for (lane = 0; lane < 4; lane = lane + 1) begin : byte_lane
        reg [7:0] store [0:(1 << ADDR_BITS)-1];
        integer n;
        initial
            for (n = 0; n < (1 << ADDR_BITS); n = n + 1)
                store[n] = INITIAL[32*n + 8*lane +: 8];
        always @(posedge clk)
            if (reset || lanes[lane])
                store[address] <= data[8*lane +: 8];
        assign rdata[8*lane +: 8] = store[raddr];
    end endgenerate
endmodule
