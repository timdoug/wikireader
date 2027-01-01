// The OneChipBook-12's WikiReader boot flash: the guest's EN25F05 commands
// carried to the 64 KB at offset 0x70000 of the EPCS4 configuration flash,
// through the Cyclone's active serial pins.
//
// READ (03) and FAST READ (0B) pass to the EPCS with the top address byte's
// low three bits forced to one, and the EPCS answers them. READ STATUS (05)
// and READ ID (9F) are answered here, with the EN25F05's status and ID. The
// EPCS sees the first seven bits of every command, and its chip select rises
// before the eighth bit of any command other than 03 or 0B, so the EPCS
// discards that command. A guest's erase or program commands leave the EPCS
// untouched.
//
// The guest's SPI master changes MOSI on the falling clock edge and holds
// each clock level for at least two clocks, so the decisions made one clock
// after a falling edge reach the EPCS before its next rising edge.
module wikireader_flash (
    input wire clk, reset, cs_n, sck, mosi,
    output wire miso
);
    localparam [2:0] COMMAND = 0, ADDRESS = 1, PASS = 2, STATUS = 3, JEDEC = 4, IGNORE = 5;
    reg [2:0] phase, bit_index;
    reg [1:0] address_byte, id_byte;
    reg [7:0] shift;
    reg last_sck, wait_fall, epcs_off, force_ones;
    wire [7:0] received = {shift[6:0], mosi};
    wire [7:0] ident = id_byte == 0 ? 8'h1c : id_byte == 1 ? 8'h31 :
                       id_byte == 2 ? 8'h10 : 8'hff;
    wire epcs_data;

    cyclone_asmiblock epcs (
        .dclkin(sck && !cs_n && !epcs_off),
        .scein(cs_n || epcs_off),
        .sdoin(mosi || force_ones),
        .oe(1'b0),
        .data0out(epcs_data)
    );

    assign miso = cs_n ? 1'b1 :
                  phase == PASS ? epcs_data :
                  phase == STATUS ? 1'b0 :
                  phase == JEDEC ? ident[~bit_index] : 1'b1;

    always @(posedge clk) begin
        last_sck <= sck;
        if (reset || cs_n) begin
            phase <= COMMAND;
            bit_index <= 0;
            address_byte <= 0;
            id_byte <= 0;
            shift <= 0;
            wait_fall <= 0;
            epcs_off <= 0;
            force_ones <= 0;
        end else if (sck && !last_sck) begin
            shift <= received;
            wait_fall <= 1;
            if (bit_index == 7) begin
                case (phase)
                    COMMAND: case (received)
                        8'h03, 8'h0b: phase <= ADDRESS;
                        8'h05: phase <= STATUS;
                        8'h9f: phase <= JEDEC;
                        default: phase <= IGNORE;
                    endcase
                    ADDRESS: begin
                        address_byte <= address_byte + 1'b1;
                        if (address_byte == 2)
                            phase <= PASS;
                    end
                    JEDEC: if (id_byte != 3) id_byte <= id_byte + 1'b1;
                    default: begin end
                endcase
            end
        end else if (!sck && last_sck && wait_fall) begin
            wait_fall <= 0;
            bit_index <= bit_index + 1'b1;
            // MOSI holds the command's last bit: deselect the EPCS before
            // that bit's rising edge unless the command is a read.
            if (phase == COMMAND && bit_index == 6)
                epcs_off <= received != 8'h03 && received != 8'h0b;
            // Bits 5 to 7 of the first address byte are address bits 18:16.
            force_ones <= phase == ADDRESS && address_byte == 0 &&
                          bit_index >= 4 && bit_index != 7;
        end
    end

`ifdef VERILATOR
    // force_ones and epcs_off change one clock after a falling SCK. The EPCS
    // samples them at the next rising edge, so SCK must stay low for at least
    // two clocks. The EPCS model has no setup time and can't show the error.
    reg fell;
    always @(posedge clk) begin
        fell <= !sck && last_sck && !cs_n;
        if (!reset && !cs_n && sck && !last_sck && fell) begin
            $display("epcs_flash: SCK was low for one clock, two are needed");
            $fatal(1);
        end
    end
`endif
endmodule
