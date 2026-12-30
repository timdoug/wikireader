// The extended core and the translation unit, with the memory ports and the
// interrupt lines left to the host: mmu_lockstep.cpp compares this against
// the C model, and the kv260 co-simulation runs it in the wremu-kv260
// machine. The personality is sampled at reset.
module c33_mmu_sim #(
    parameter WIDE_FETCH = 0,
    parameter [15:0] LINE_STORE_BANKS = 0,
    parameter DOUBLE_STORE = 0
) (
    input  wire        clk,
    input  wire        reset,
    input  wire        extended,

    input  wire        irq_valid,
    input  wire [7:0]  irq_vector,
    input  wire [3:0]  irq_level,
    output wire        irq_ack,
    input  wire        nmi,
    input  wire        wake,

    output wire        m_i_req,
    output wire [31:0] m_i_addr,
    input  wire        m_i_ready,
    input  wire [15:0] m_i_rdata, m_i_upper,

    output wire        m_d_req,
    output wire        m_d_write, m_d_copy,
    output wire [31:0] m_d_addr,
    output wire [1:0]  m_d_size,
    output wire [31:0] m_d_wdata,
    output wire        m_d_wide,
    output wire [31:0] m_d_upper,
    output wire        m_d_vector,
    output wire [127:0] m_d_line_out,
    output wire [15:0] m_d_lanes,
    input  wire [127:0] m_d_line_in,
    input  wire        m_d_busy,
    input  wire        m_d_ready,
    input  wire [31:0] m_d_rdata,

    output wire        retire_valid,
    output wire [31:0] retire_pc,
    output wire [15:0] retire_insn,
    output wire        fault,
    output wire        double_fault,
    output wire [31:0] df_pc,
    output wire [31:0] df_psr,
    output wire [31:0] df_address,
    output wire [7:0]  df_vector,
    output wire [1:0]  df_stage,
    output wire        sleeping
);
    wire i_req, i_ready, i_fault, i_user;
    wire [31:0] i_addr;
    wire [3:0] i_hint;
    wire [15:0] i_rdata, i_upper;
    wire [3:0] i_cause;
    wire d_req, d_write, d_busy, d_ready, d_user, d_probe, d_phys, d_fault, d_xlat_ok;
    wire [31:0] d_addr, d_wdata, d_rdata, d_paddr;
    wire [1:0] d_size, d_access;
    wire [3:0] d_cause;
    wire [5:0] d_hint;
    wire xlat_on, tlb_flush, walk_abort, fault_clear, fetch_restart;
    wire [31:0] ptbr;

    // Exercise the KV260 predictor in the wide model and static
    // prediction in the single-halfword model.
    c33_core #(.WIDE_FETCH(WIDE_FETCH), .BRANCH_HISTORY(WIDE_FETCH), .EARLY_TARGET(WIDE_FETCH),
               .PAIR_COMPARE(WIDE_FETCH), .PAIR_BRANCH(WIDE_FETCH), .PAIR_MOVE(WIDE_FETCH),
               .DUAL_ALU(WIDE_FETCH),
               .FAST_MULTIPLY(WIDE_FETCH), .CHAIN_COPY(WIDE_FETCH),
               .RESET_TTBR(32'h0), .LINE_STORE_BANKS(LINE_STORE_BANKS), .DOUBLE_STORE(DOUBLE_STORE), .VECTOR(LINE_STORE_BANKS != 0)) core (
        .clk, .reset,
        .i_req, .i_addr, .i_ready, .i_rdata, .i_upper,
        .d_req, .d_write, .d_copy(m_d_copy), .d_addr, .d_size, .d_wdata, .d_busy, .d_ready, .d_rdata,
        .d_wide(m_d_wide), .d_upper(m_d_upper),
        .d_vector(m_d_vector), .d_line_out(m_d_line_out), .d_lanes(m_d_lanes), .d_line_in(m_d_line_in),
        .irq_valid, .irq_vector, .irq_level, .irq_ack, .nmi, .wake,
        .sleeping, .fault, .retire_valid, .retire_pc, .retire_pair(), .retire_prefix(),
        .retire_insn,
        .extended, .i_fault, .i_cause, .i_user, .i_hint, .d_access, .d_hint, .d_user, .d_probe, .d_phys,
        .d_fault, .d_cause, .d_xlat_ok, .d_paddr, .mem_idle(1'b1),
        .xlat_on, .ptbr_value(ptbr), .tlb_flush, .walk_abort, .fault_clear, .fetch_restart,
        .double_fault, .df_pc, .df_psr, .df_address, .df_vector, .df_stage,
        .snoop(29'b0), .d_soon(), .d_early(1'b0)
    );

    c33_mmu mmu (
        .clk, .reset,
        .xlat_on, .ptbr, .tlb_flush, .walk_abort, .fault_clear, .fetch_restart,
        .i_req, .i_addr, .i_user, .i_hint, .i_ready, .i_rdata, .i_upper, .i_fault, .i_cause,
        .d_req, .d_write, .d_addr, .d_size, .d_wdata, .d_access, .d_hint, .d_user, .d_probe, .d_phys,
        .d_busy, .d_ready, .d_rdata, .d_fault, .d_cause, .d_xlat_ok, .d_paddr,
        .m_i_req, .m_i_addr, .m_i_ready, .m_i_rdata, .m_i_upper,
        .m_d_req, .m_d_write, .m_d_addr, .m_d_size, .m_d_wdata, .m_d_busy, .m_d_ready, .m_d_rdata
    );
endmodule
