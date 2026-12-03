// Read-only Eon EN25F05/Pm25LV512 boot flash. The sparse BRAM layout drops
// erased pages and shares duplicate pages without changing guest addresses.
module wikireader_flash #(
    parameter MAP_FILE = "build/primer-stock/flash-map.hex"
) (
    input wire clk, reset, cs_n, sck, mosi,
    output wire miso
);
    reg [7:0] page_map [0:255];
    initial $readmemh(MAP_FILE, page_map);

    localparam [2:0] COMMAND = 0, ADDRESS = 1, DUMMY = 2, DATA = 3,
                     STATUS = 4, JEDEC = 5, IGNORE = 6;
    reg [2:0] phase, bit_index;
    reg [1:0] address_byte, id_byte;
    reg fast_read, last_sck, wait_fall;
    reg [7:0] shift;
    reg [15:0] address;
    wire [7:0] data;
    reg erased;
    wire [7:0] page = page_map[address[15:8]];
    wire [6:0] page_index = page[6:0] - 1'b1;
    wikireader_flash_payload payload (
        .clk(clk), .address({page_index, address[7:0]}), .data(data)
    );
    wire [7:0] received = {shift[6:0], mosi};
    wire [7:0] ident = id_byte == 0 ? 8'h1c : id_byte == 1 ? 8'h31 :
                       id_byte == 2 ? 8'h10 : 8'hff;
    wire [7:0] response = phase == STATUS ? 8'h00 :
                          phase == JEDEC ? ident :
                          phase == DATA && !erased ? data : 8'hff;
    assign miso = cs_n ? 1'b1 : response[~bit_index];

    always @(posedge clk) begin
        erased <= page == 0;
        last_sck <= sck;
        if (reset || cs_n) begin
            phase <= COMMAND;
            bit_index <= 0;
            wait_fall <= 0;
            address_byte <= 0;
            id_byte <= 0;
            fast_read <= 0;
            address <= 0;
            shift <= 0;
        end else if (sck && !last_sck) begin
            shift <= received;
            wait_fall <= 1;
            if (bit_index == 7) begin
                case (phase)
                    COMMAND: case (received)
                        8'h03, 8'h0b: begin
                            fast_read <= received == 8'h0b;
                            phase <= ADDRESS;
                        end
                        8'h05: phase <= STATUS;
                        8'h9f: phase <= JEDEC;
                        default: phase <= IGNORE;
                    endcase
                    ADDRESS: begin
                        address <= {address[7:0], received};
                        address_byte <= address_byte + 1'b1;
                        if (address_byte == 2)
                            phase <= fast_read ? DUMMY : DATA;
                    end
                    DUMMY: phase <= DATA;
                    DATA: address <= address + 1'b1;
                    JEDEC: if (id_byte != 3) id_byte <= id_byte + 1'b1;
                    default: begin end
                endcase
            end
        end else if (!sck && last_sck && wait_fall) begin
            wait_fall <= 0;
            bit_index <= bit_index + 1'b1;
        end
    end
endmodule
