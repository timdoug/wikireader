// Firmware-facing S1C33E07 LCD registers and monochrome pixel address generation.
module wikireader_lcdc (
    input  wire        clk,
    input  wire        reset,
    input  wire        write,
    input  wire [7:0]  offset,
    input  wire [1:0]  size,
    input  wire [31:0] wdata,
    output wire [31:0] rdata,

    input  wire [7:0]  x,
    input  wire [7:0]  y,
    output wire        pixel_valid,
    output wire [31:0] pixel_address,
    output wire [2:0]  pixel_bit,
    output wire        ivram_area0
);
    localparam [5:0] PS = 6'h01, IRAM = 6'h19, MADD = 6'h1c, MLADD = 6'h1d,
                     SADD = 6'h20, SSP = 6'h22, SEP = 6'h23;
    reg [31:0] registers [0:63];
    wire [5:0] index = offset[7:2];
    wire [4:0] shift = {offset[1:0], 3'b0};
    wire [31:0] aligned_data = wdata << shift;
    wire [3:0] write_lanes = (size == 0 ? 4'b0001 : size == 1 ? 4'b0011 : 4'b1111)
                             << offset[1:0];
    assign rdata = registers[index] >> shift;
    assign ivram_area0 = registers[IRAM][0];

    wire [9:0] word_x = {7'b0, x[7:5]};
    wire [9:0] row_y = {2'b0, y};
    wire [9:0] pip_x_start = registers[SSP][9:0];
    wire [9:0] pip_y_start = registers[SSP][25:16];
    wire [9:0] pip_x_end = registers[SEP][9:0];
    wire [9:0] pip_y_end = registers[SEP][25:16];
    wire pip = registers[SSP][31] && word_x >= pip_x_start && word_x <= pip_x_end &&
               row_y >= pip_y_start && row_y <= pip_y_end;

    wire [9:0] main_stride = registers[MLADD][9:0];
    wire [10:0] stride = pip ? {1'b0, pip_x_end} - {1'b0, pip_x_start} + 11'd1 :
                         main_stride == 0 ? 11'd8 : {1'b0, main_stride};
    wire [9:0] row = pip ? row_y - pip_y_start : row_y;
    wire [9:0] word_column = pip ? word_x - pip_x_start : word_x;
    wire [20:0] word_offset = row * stride + {11'b0, word_column};
    wire [31:0] base = registers[pip ? SADD : MADD];

    assign pixel_valid = x < 8'd240 && y < 8'd208 && registers[PS][1:0] == 2'b11 && base != 0;
    assign pixel_address = base + {9'b0, word_offset, x[4:3]};
    assign pixel_bit = ~x[2:0];  // A byte's most significant bit appears first.

    // Decode byte write enables separately so updates don't read back the
    // entire dynamically addressed register before writing it.
    genvar reg_index, lane;
    generate for (reg_index = 0; reg_index < 64; reg_index = reg_index + 1) begin : register_word
        for (lane = 0; lane < 4; lane = lane + 1) begin : register_byte
            always @(posedge clk) begin
                if (reset)
                    registers[reg_index][lane*8 +: 8] <= 0;
                else if (write && index == reg_index[5:0] && write_lanes[lane])
                    registers[reg_index][lane*8 +: 8] <= aligned_data[lane*8 +: 8];
            end
        end
    end endgenerate
endmodule
