// Use the same CPU and LCD address generator as the board with host memory and I/O.
module wikireader_sim (
    input  wire        clk,
    input  wire        reset,
    output wire        mem_valid,
    input  wire        mem_ready,
    output wire        mem_fetch,
    output wire        mem_write,
    output wire [31:0] mem_addr,
    output wire [1:0]  mem_size,
    output wire [31:0] mem_wdata,
    input  wire [31:0] mem_rdata,
    output wire        lcd_selected,
    output wire [31:0] lcd_rdata,

    input  wire        irq_valid,
    input  wire [7:0]  irq_vector,
    input  wire [3:0]  irq_level,
    output wire        irq_ack,
    input  wire        nmi,
    input  wire        wake,
    output wire        sleeping,
    output wire        fault,
    output wire        retire_valid,
    output wire [31:0] retire_pc,
    output wire [15:0] retire_insn,

    input  wire [7:0]  pixel_x,
    input  wire [7:0]  pixel_y,
    output wire        pixel_valid,
    output wire [31:0] pixel_address,
    output wire [2:0]  pixel_bit
);
    c33_core core (
        .clk, .reset, .mem_valid, .mem_ready, .mem_fetch, .mem_data_access(), .mem_write, .mem_addr, .mem_size,
        .mem_wdata, .mem_rdata, .mem_peek(), .mem_peek_addr(), .mem_peek_ready(1'b0), .mem_peek_data(16'b0),
        .mem_peek_advance(),
        .mem_early_valid(), .mem_early_addr(), .mem_early_write(), .mem_early_size(), .mem_early_wdata(),
        .irq_valid, .irq_vector, .irq_level, .irq_ack, .nmi, .wake,
        .sleeping, .fault, .retire_valid, .retire_pc, .retire_insn
    );
    assign lcd_selected = mem_addr[31:8] == 24'h00301a;
    wire lcd_write = mem_valid && mem_ready && mem_write && lcd_selected;
    wikireader_lcdc lcd (
        .clk, .reset, .write(lcd_write), .offset(mem_addr[7:0]), .size(mem_size),
        .wdata(mem_wdata), .rdata(lcd_rdata), .x(pixel_x), .y(pixel_y),
        .pixel_valid, .pixel_address, .pixel_bit, .ivram_area0()
    );
endmodule
