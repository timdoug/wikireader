// Use the same CPU and LCD address generator as the board with host memory and I/O.
// The host answers each request in the cycle after it is made.
module wikireader_sim (
    input  wire        clk,
    input  wire        reset,
    output wire        i_req,
    output wire [31:0] i_addr,
    input  wire        i_ready,
    input  wire [15:0] i_rdata,
    output wire        d_req,
    output wire        d_write,
    output wire [31:0] d_addr,
    output wire [1:0]  d_size,
    output wire [31:0] d_wdata,
    input  wire        d_ready,
    input  wire [31:0] d_rdata,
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
        .clk, .reset, .i_req, .i_addr, .i_ready, .i_rdata, .i_upper(16'b0),
        .d_copy(),
        .d_req, .d_write, .d_addr, .d_size, .d_wdata, .d_busy(1'b0), .d_ready, .d_rdata,
        .irq_valid, .irq_vector, .irq_level, .irq_ack, .nmi, .wake,
        .sleeping, .fault, .retire_valid, .retire_pc, .retire_pair(), .retire_prefix(),
        .retire_insn,
        // The extended personality is off: kv260/MMU.md.
        .i_user(), .i_hint(), .d_hint(), .d_soon(), .d_access(), .d_user(), .d_probe(), .d_phys(), .xlat_on(), .ptbr_value(),
        .tlb_flush(), .walk_abort(), .fault_clear(), .fetch_restart(), .double_fault(),
        .df_pc(), .df_psr(), .df_address(), .df_vector(), .df_stage(),
        .snoop(29'b0), .d_early(1'b0),
        .extended(1'b0), .i_fault(1'b0), .i_cause(4'd0), .d_fault(1'b0), .d_cause(4'd0),
        .d_xlat_ok(1'b1), .d_paddr(32'd0), .mem_idle(1'b1)
    );
    // With an answer every cycle, each request is accepted as it is made.
    assign lcd_selected = d_addr[31:8] == 24'h00301a;
    wire lcd_write = d_req && d_write && lcd_selected;
    wikireader_lcdc lcd (
        .clk, .reset, .write(lcd_write), .offset(d_addr[7:0]), .size(d_size),
        .wdata(d_wdata), .rdata(lcd_rdata), .x(pixel_x), .y(pixel_y),
        .pixel_valid, .pixel_address, .pixel_bit, .ivram_area0(),
        .storage_lanes(), .storage_wdata(), .storage_word(32'b0)
    );
endmodule
