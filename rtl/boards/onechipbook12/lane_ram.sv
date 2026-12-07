// One byte lane of the fabric's internal RAM: 5,632 bytes, port A read
// only, port B read and write, both read through an address register.
// Quartus gets three explicit altsyncrams in eleven M4K blocks: the first
// 4,096 bytes as eight 4096x1 blocks, the next 1,024 as two 1024x4 blocks
// and the last 512 as one 512x8 block. Each port's output then passes a
// three-way multiplexer. With eleven 512x8 blocks in depth the multiplexer
// is eleven-way. Quartus 11 takes far longer to infer the RAM from an
// array.
// Simulation uses the array.
module fabric_lane_ram (
    input  wire        clk,
    input  wire [12:0] a_addr,
    output wire [7:0]  a_dout,
    input  wire        b_we,
    input  wire [12:0] b_addr,
    input  wire [7:0]  b_din,
    output wire [7:0]  b_dout
);
`ifdef VERILATOR
    reg [7:0] ram [0:5631];
    reg [7:0] a_q, b_q;
    integer i;
    initial for (i = 0; i < 5632; i = i + 1) ram[i] = 0;
    always @(posedge clk) begin
        if (b_we)
            ram[b_addr] <= b_din;
        a_q <= ram[a_addr];
        b_q <= ram[b_addr];
    end
    assign a_dout = a_q;
    assign b_dout = b_q;
`else
    // The region of an address: 0 below 4,096, 1 below 5,120, 2 above.
    function automatic [1:0] region(input [12:0] addr);
        region = !addr[12] ? 2'd0 : !addr[10] ? 2'd1 : 2'd2;
    endfunction
    wire [1:0] b_region = region(b_addr);
    reg [1:0] a_sel, b_sel;
    always @(posedge clk) begin
        a_sel <= region(a_addr);
        b_sel <= b_region;
    end
    wire [7:0] a_q [0:2], b_q [0:2];
    assign a_dout = a_q[a_sel];
    assign b_dout = b_q[b_sel];
    fabric_lane_part #(.WORDS(4096), .ADDR_BITS(12)) part0 (
        .clk(clk), .a_addr(a_addr[11:0]), .a_dout(a_q[0]),
        .b_we(b_we && b_region == 0), .b_addr(b_addr[11:0]), .b_din(b_din), .b_dout(b_q[0])
    );
    fabric_lane_part #(.WORDS(1024), .ADDR_BITS(10)) part1 (
        .clk(clk), .a_addr(a_addr[9:0]), .a_dout(a_q[1]),
        .b_we(b_we && b_region == 1), .b_addr(b_addr[9:0]), .b_din(b_din), .b_dout(b_q[1])
    );
    fabric_lane_part #(.WORDS(512), .ADDR_BITS(9)) part2 (
        .clk(clk), .a_addr(a_addr[8:0]), .a_dout(a_q[2]),
        .b_we(b_we && b_region == 2), .b_addr(b_addr[8:0]), .b_din(b_din), .b_dout(b_q[2])
    );
`endif
endmodule

`ifndef VERILATOR
// WORDS bytes in M4K blocks each as deep as the part.
module fabric_lane_part #(
    parameter integer WORDS = 512,
    parameter integer ADDR_BITS = 9
) (
    input  wire                 clk,
    input  wire [ADDR_BITS-1:0] a_addr,
    output wire [7:0]           a_dout,
    input  wire                 b_we,
    input  wire [ADDR_BITS-1:0] b_addr,
    input  wire [7:0]           b_din,
    output wire [7:0]           b_dout
);
    altsyncram #(
        .intended_device_family("Cyclone"), .lpm_type("altsyncram"),
        .operation_mode("BIDIR_DUAL_PORT"), .ram_block_type("M4K"), .maximum_depth(WORDS),
        .width_a(8), .widthad_a(ADDR_BITS), .numwords_a(WORDS),
        .width_b(8), .widthad_b(ADDR_BITS), .numwords_b(WORDS),
        .outdata_reg_a("UNREGISTERED"), .outdata_reg_b("UNREGISTERED"),
        .address_reg_b("CLOCK0"), .indata_reg_b("CLOCK0"), .wrcontrol_wraddress_reg_b("CLOCK0"),
        .read_during_write_mode_mixed_ports("DONT_CARE"),
        .power_up_uninitialized("FALSE")
    ) ram (
        .clock0(clk),
        .address_a(a_addr), .wren_a(1'b0), .data_a(8'b0), .q_a(a_dout),
        .address_b(b_addr), .wren_b(b_we), .data_b(b_din), .q_b(b_dout)
    );
endmodule
`endif
