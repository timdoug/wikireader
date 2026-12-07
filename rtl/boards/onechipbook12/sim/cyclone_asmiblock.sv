// Simulation model of the Cyclone active serial block with an EPCS4 behind
// it. It answers READ (03) and FAST READ (0B), and the simulation stops when
// any other command reaches the EPCS. The image file holds the 64 KB at
// offset 0x70000, one byte a line in hex; every other byte reads 0xff.
module cyclone_asmiblock #(
    parameter IMAGE = "build/onechipbook12/epcs-boot.hex"
) (
    input  wire dclkin, scein, sdoin, oe,
    output wire data0out
);
    reg [7:0] memory [0:524287];
    integer i;
    initial begin
        for (i = 0; i < 524288; i = i + 1)
            memory[i] = 8'hff;
        $readmemh(IMAGE, memory, 'h70000, 'h7ffff);
    end

    reg [7:0] command;
    reg [23:0] address;
    reg [31:0] count;
    reg out;
    wire [31:0] start = command == 8'h0b ? 40 : 32;
    wire [31:0] data_bit = count - start;
    always @(posedge dclkin or posedge scein) begin
        if (scein) begin
            count <= 0;
        end else begin
            count <= count + 1;
            if (count < 8)
                command <= {command[6:0], sdoin};
            else if (count < 32)
                address <= {address[22:0], sdoin};
            if (count == 7 && {command[6:0], sdoin} != 8'h03 && {command[6:0], sdoin} != 8'h0b) begin
                $display("EPCS model: command %02x reached the EPCS", {command[6:0], sdoin});
                $fatal(1);
            end
        end
    end
    always @(negedge dclkin)
        if (!scein && count >= start)
            out <= memory[19'(address + 24'(data_bit >> 3))][3'd7 - data_bit[2:0]];
    assign data0out = oe || scein ? 1'b1 : out;
endmodule
