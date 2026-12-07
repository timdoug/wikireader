// One byte lane of the fabric's internal RAM: 5,632 bytes, port A read
// only, port B read and write, both read through an address register.
// Quartus gets an explicit altsyncram of eleven 512x8 M4K blocks. Without
// maximum_depth the fitter builds it from twelve. Quartus 11 takes far
// longer to infer the same RAM from an array.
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
    altsyncram #(
        .intended_device_family("Cyclone"), .lpm_type("altsyncram"),
        .operation_mode("BIDIR_DUAL_PORT"), .ram_block_type("M4K"), .maximum_depth(512),
        .width_a(8), .widthad_a(13), .numwords_a(5632),
        .width_b(8), .widthad_b(13), .numwords_b(5632),
        .outdata_reg_a("UNREGISTERED"), .outdata_reg_b("UNREGISTERED"),
        .address_reg_b("CLOCK0"), .indata_reg_b("CLOCK0"), .wrcontrol_wraddress_reg_b("CLOCK0"),
        .read_during_write_mode_mixed_ports("DONT_CARE"),
        .power_up_uninitialized("FALSE")
    ) ram (
        .clock0(clk),
        .address_a(a_addr), .wren_a(1'b0), .data_a(8'b0), .q_a(a_dout),
        .address_b(b_addr), .wren_b(b_we), .data_b(b_din), .q_b(b_dout)
    );
`endif
endmodule
