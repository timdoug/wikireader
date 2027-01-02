// Firmware-facing S1C33E07 LCD registers and monochrome pixel address generation.
//
// With REGISTERED set, pixel_valid and pixel_address follow x and y by three
// clocks.
module wikireader_lcdc #(
    parameter REGISTERED = 0,
    // Read registers back from a RAM outside the controller: storage_word
    // holds the accessed word in the cycle of a write, and storage_lanes
    // and storage_wdata carry the write.
    parameter SHARED_STORAGE = 0,
    // The fabric can align the read with its other byte-addressed words.
    parameter WORD_READ = 0,
    // The fabric already shifted wdata into the addressed byte lanes.
    parameter WORD_WRITE = 0
) (
    input  wire        clk,
    input  wire        reset,
    input  wire        write,
    input  wire [7:0]  offset,
    input  wire [1:0]  size,
    input  wire [31:0] wdata,
    output wire [31:0] rdata,
    output wire [3:0]  storage_lanes,
    output wire [31:0] storage_wdata,
    input  wire [31:0] storage_word,

    input  wire [7:0]  x,
    input  wire [7:0]  y,
    output wire        pixel_valid,
    output wire [31:0] pixel_address,
    output wire [2:0]  pixel_bit,
    output wire        ivram_area0
);
    localparam [5:0] PS = 6'h01, IRAM = 6'h19, MADD = 6'h1c, MLADD = 6'h1d,
                     SADD = 6'h20, SSP = 6'h22, SEP = 6'h23;
    wire [5:0] index = offset[7:2];
    wire [4:0] shift = {offset[1:0], 3'b0};
    wire [31:0] aligned_data = WORD_WRITE ? wdata : wdata << shift;
    wire [3:0] write_lanes = (size == 0 ? 4'b0001 : size == 1 ? 4'b0011 : 4'b1111)
                             << offset[1:0];

    // Every register reads back from distributed RAM. The seven registers
    // that steer the display are also kept in flip-flops.
    reg [31:0] ps /* verilator public_flat_rd */, iram /* verilator public_flat_rd */,
               madd /* verilator public_flat_rd */, mladd /* verilator public_flat_rd */,
               sadd /* verilator public_flat_rd */, ssp /* verilator public_flat_rd */,
               sep /* verilator public_flat_rd */;
    wire [31:0] word;
    assign rdata = WORD_READ ? word : word >> shift;
    assign ivram_area0 = iram[0];

    assign storage_lanes = SHARED_STORAGE && write ? write_lanes : 4'b0;
    assign storage_wdata = aligned_data;

    genvar lane;
    generate for (lane = 0; lane < 4; lane = lane + 1) begin : register_byte
        if (SHARED_STORAGE) begin : shared
            assign word[lane*8 +: 8] = storage_word[lane*8 +: 8];
        end else begin : local_ram
            reg [7:0] readback [0:63];
            integer i;
            initial for (i = 0; i < 64; i = i + 1) readback[i] = 0;
            assign word[lane*8 +: 8] = readback[index];
            always @(posedge clk)
                if (write && write_lanes[lane])
                    readback[index] <= aligned_data[lane*8 +: 8];
        end
        always @(posedge clk) begin
            if (reset) begin
                ps[lane*8 +: 8] <= 0;
                iram[lane*8 +: 8] <= 0;
                madd[lane*8 +: 8] <= 0;
                mladd[lane*8 +: 8] <= 0;
                sadd[lane*8 +: 8] <= 0;
                ssp[lane*8 +: 8] <= 0;
                sep[lane*8 +: 8] <= 0;
            end else if (write && write_lanes[lane]) begin
                case (index)
                    PS: ps[lane*8 +: 8] <= aligned_data[lane*8 +: 8];
                    IRAM: iram[lane*8 +: 8] <= aligned_data[lane*8 +: 8];
                    MADD: madd[lane*8 +: 8] <= aligned_data[lane*8 +: 8];
                    MLADD: mladd[lane*8 +: 8] <= aligned_data[lane*8 +: 8];
                    SADD: sadd[lane*8 +: 8] <= aligned_data[lane*8 +: 8];
                    SSP: ssp[lane*8 +: 8] <= aligned_data[lane*8 +: 8];
                    SEP: sep[lane*8 +: 8] <= aligned_data[lane*8 +: 8];
                    default: begin end
                endcase
            end
        end
    end endgenerate

    wire [9:0] word_x = {7'b0, x[7:5]};
    wire [9:0] row_y = {2'b0, y};
    wire [9:0] pip_x_start = ssp[9:0];
    wire [9:0] pip_y_start = ssp[25:16];
    wire [9:0] pip_x_end = sep[9:0];
    wire [9:0] pip_y_end = sep[25:16];
    // The subtractions yield both the PIP coordinates and the lower
    // bound tests. Keep all ten origin bits for the borrow checks.
    wire [10:0] pip_column = {1'b0, word_x} - {1'b0, pip_x_start};
    wire [10:0] pip_row = {1'b0, row_y} - {1'b0, pip_y_start};
    wire pip = ssp[31] && !pip_column[10] && word_x <= pip_x_end &&
               !pip_row[10] && row_y <= pip_y_end;

    wire [9:0] main_stride = mladd[9:0];
    wire [10:0] stride = pip ? {1'b0, pip_x_end} - {1'b0, pip_x_start} + 11'd1 :
                         main_stride == 0 ? 11'd8 : {1'b0, main_stride};
    // A selected origin fits the scan coordinates. Even with a 1,024
    // word stride, the largest word offset is 255 * 1,024 + 7.
    wire [7:0] row = pip ? pip_row[7:0] : y;
    wire [2:0] word_column = pip ? pip_column[2:0] : x[7:5];
    wire [31:0] base = pip ? sadd : madd;
    wire visible = x < 8'd240 && y < 8'd208 && ps[1:0] == 2'b11 && base != 0;
    assign pixel_bit = ~x[2:0];  // A byte's most significant bit appears first.

    generate if (REGISTERED) begin : pipeline
        reg [10:0] stride_q;
        reg [7:0] row_q;
        reg [2:0] column_q;
        reg [31:0] base_q, base_qq, address_q;
        reg [17:0] offset_q;
        reg [1:0] byte_q, byte_qq;
        reg [2:0] visible_q;
        always @(posedge clk) begin
            stride_q <= stride;
            row_q <= row;
            column_q <= word_column;
            base_q <= base;
            byte_q <= x[4:3];
            offset_q <= row_q * stride_q + {15'b0, column_q};
            base_qq <= base_q;
            byte_qq <= byte_q;
            address_q <= base_qq + {12'b0, offset_q, byte_qq};
            visible_q <= {visible_q[1:0], visible};
        end
        assign pixel_valid = visible_q[2];
        assign pixel_address = address_q;
    end else begin : direct
        wire [17:0] word_offset = row * stride + {15'b0, word_column};
        assign pixel_valid = visible;
        assign pixel_address = base + {12'b0, word_offset, x[4:3]};
    end endgenerate
endmodule
