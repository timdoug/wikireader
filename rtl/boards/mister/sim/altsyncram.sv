// Simulation model of the altsyncram configuration that MiSTer's
// sys/sd_card.sv instantiates: a true dual-port RAM with a clock a port,
// registered addresses and write inputs, unregistered outputs, both ports
// the same width, and new data on a read of the address being written.
module altsyncram #(
    parameter integer numwords_a = 2048,
    parameter integer widthad_a = 11,
    parameter integer width_a = 8,
    parameter integer numwords_b = 2048,
    parameter integer widthad_b = 11,
    parameter integer width_b = 8,
    parameter address_reg_b = "CLOCK1",
    parameter clock_enable_input_a = "BYPASS",
    parameter clock_enable_input_b = "BYPASS",
    parameter clock_enable_output_a = "BYPASS",
    parameter clock_enable_output_b = "BYPASS",
    parameter indata_reg_b = "CLOCK1",
    parameter intended_device_family = "Cyclone V",
    parameter lpm_type = "altsyncram",
    parameter operation_mode = "BIDIR_DUAL_PORT",
    parameter outdata_aclr_a = "NONE",
    parameter outdata_aclr_b = "NONE",
    parameter outdata_reg_a = "UNREGISTERED",
    parameter outdata_reg_b = "UNREGISTERED",
    parameter power_up_uninitialized = "FALSE",
    parameter read_during_write_mode_port_a = "NEW_DATA_NO_NBE_READ",
    parameter read_during_write_mode_port_b = "NEW_DATA_NO_NBE_READ",
    parameter integer width_byteena_a = 1,
    parameter integer width_byteena_b = 1,
    parameter wrcontrol_wraddress_reg_b = "CLOCK1"
) (
    input  wire                 clock0, clock1,
    input  wire [widthad_a-1:0] address_a,
    input  wire [widthad_b-1:0] address_b,
    input  wire [width_a-1:0]   data_a,
    input  wire [width_b-1:0]   data_b,
    input  wire                 wren_a, wren_b,
    output wire [width_a-1:0]   q_a,
    output wire [width_b-1:0]   q_b,
    input  wire                 aclr0, aclr1, addressstall_a, addressstall_b,
    input  wire                 byteena_a, byteena_b,
    input  wire                 clocken0, clocken1, clocken2, clocken3,
    output wire                 eccstatus,
    input  wire                 rden_a, rden_b
);
    initial begin
        if (width_a != width_b || numwords_a != numwords_b)
            $error("altsyncram model: mixed port widths are not modelled");
    end

    reg [width_a-1:0] cells [0:numwords_a-1];
    reg [widthad_a-1:0] address_a_q;
    reg [widthad_b-1:0] address_b_q;

    always @(posedge clock0) begin
        if (wren_a)
            cells[address_a] <= data_a;
        address_a_q <= address_a;
    end
    always @(posedge clock1) begin
        if (wren_b)
            cells[address_b] <= data_b;
        address_b_q <= address_b;
    end
    assign q_a = cells[address_a_q];
    assign q_b = cells[address_b_q];
    assign eccstatus = 0;
endmodule
