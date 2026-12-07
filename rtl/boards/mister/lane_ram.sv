// One byte lane of the fabric's internal RAM: 5,632 bytes, port A read
// only, port B read and write, both read through an address register.
// Quartus infers a byte-wide dual-port M10K RAM from it. The fabric's
// default internal RAM writes the four lanes from separate processes,
// and Quartus doesn't merge those into one RAM with byte enables.
module fabric_lane_ram (
    input  wire        clk,
    input  wire [12:0] a_addr,
    output reg  [7:0]  a_dout,
    input  wire        b_we,
    input  wire [12:0] b_addr,
    input  wire [7:0]  b_din,
    output reg  [7:0]  b_dout
);
    reg [7:0] ram [0:5631];
`ifdef VERILATOR
    // Cyclone V block RAM without an initialization file powers up zero.
    integer i;
    initial for (i = 0; i < 5632; i = i + 1) ram[i] = 0;
`endif
    always @(posedge clk) begin
        if (b_we)
            ram[b_addr] <= b_din;
        b_dout <= ram[b_addr];
    end
    always @(posedge clk)
        a_dout <= ram[a_addr];
endmodule
