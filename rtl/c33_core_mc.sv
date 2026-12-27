// Multi-cycle implementation of the Epson C33 PE integer core, for FPGAs
// with little logic. It has the ports, parameters, architectural state and
// retirement trace of the pipelined c33_core.sv, and the module name too, so
// a build lists one file or the other.
//
// One instruction executes at a time, in one or more steps. A fetch unit
// keeps up to three halfwords queued ahead of it, and an instruction that
// continues in sequence takes the next one from the queue into execute on
// its last step. Decode happens on that step, from the queue's head into
// registers. One 32-bit adder computes arithmetic results, addresses, branch
// targets and exception return addresses. The register file is two block
// RAMs with registered read addresses, and a write bypass covers a read
// registered on the edge of a write to the same register. A memory access
// addressed by its base register alone, or by SP and an offset added in
// decode, is requested in its execute step, and one with another offset in
// the step after. A load retires when it issues, and the instructions behind
// it execute while it is in flight unless they name its register. Its data
// then waits in a pending write until a step leaves the register file's
// write port free. Multiplies take four multiplier bits a clock (9 clocks),
// and a barrel shifter shifts in one step.
module c33_core #(
    parameter [31:0] RESET_TTBR = 32'h00c0_0000,
    // Accepted for compatibility with the pipelined core. Shifts take one
    // step, multiplies iterate and fetch reads one halfword here.
    parameter SHIFT_REGISTERED = 0,
    parameter WIDE_FETCH = 0,
    parameter ITERATIVE_MULTIPLY = 0,
    // Accepted for compatibility: this core implements the PE alone.
    parameter EXTENDED = 0
) (
    input  wire        clk,
    input  wire        reset,

    // Instruction port: see c33_core.sv.
    output wire        i_req,
    output wire [31:0] i_addr,
    input  wire        i_ready,
    input  wire [15:0] i_rdata,
    input  wire [15:0] i_upper,

    // Data port: see c33_core.sv.
    output wire        d_req,
    output wire        d_write, d_copy,
    output wire [31:0] d_addr,
    output wire [1:0]  d_size,
    output wire [31:0] d_wdata,
    input  wire        d_busy,
    input  wire        d_ready,
    input  wire        d_early,
    input  wire [28:0] snoop,
    input  wire [31:0] d_rdata,

    input  wire        irq_valid,
    input  wire [7:0]  irq_vector,
    input  wire [3:0]  irq_level,
    output reg         irq_ack,
    input  wire        nmi,
    input  wire        wake,
    output reg         sleeping,
    output reg         fault,

    output reg         retire_valid,
    output reg  [31:0] retire_pc,
    // One instruction retires at a time, so an EXT prefix is never paired
    // with the next word.
    output wire        retire_pair,
    output wire [12:0] retire_prefix,
    output reg  [15:0] retire_insn,

    // The pipelined core's extended-personality ports. This core is a PE
    // only: the inputs are unused and the outputs are zero.
    input  wire        extended,
    input  wire        i_fault,
    input  wire [3:0]  i_cause,
    output wire        i_user,
    output wire [3:0]  i_hint,
    output wire [5:0]  d_hint,
    output wire        d_soon,
    output wire [1:0]  d_access,
    output wire        d_user,
    output wire        d_probe,
    output wire        d_phys,
    input  wire        d_fault,
    input  wire [3:0]  d_cause,
    input  wire        d_xlat_ok,
    input  wire [31:0] d_paddr,
    input  wire        mem_idle,
    output wire        xlat_on,
    output wire [31:0] ptbr_value,
    output wire        tlb_flush,
    output wire        walk_abort,
    output wire        fault_clear,
    output wire        fetch_restart,
    output wire        double_fault,
    output wire [31:0] df_pc,
    output wire [31:0] df_psr,
    output wire [31:0] df_address,
    output wire [7:0]  df_vector,
    output wire [1:0]  df_stage
);

    assign retire_pair = 0;
    assign retire_prefix = 0;
    assign {i_user, i_hint, d_hint, d_soon, d_access, d_user, d_probe, d_phys} = 0;
    assign {xlat_on, ptbr_value, tlb_flush, walk_abort, fault_clear, fetch_restart} = 0;
    assign {double_fault, df_pc, df_psr, df_address, df_vector, df_stage} = 0;

    localparam [1:0] BYTE = 0, HALF = 1, WORD = 2;
    localparam [31:0] PSR_MASK = 32'h0000_0f1f, DBBR = 32'h0006_0000;
    localparam integer N = 0, Z = 1, V = 2, C = 3, IE = 4;

    `include "c33_decode.svh"

    localparam [3:0] C_SIMPLE = 0, C_MEM = 1, C_BRANCH = 2, C_JPR = 3, C_CALL = 4, C_RET = 5,
                     C_STACK = 6, C_BIT = 7, C_MUL = 8, C_SHIFT = 9, C_RETI = 10, C_BRK = 11,
                     C_RETD = 12, C_HALT = 13, C_EXC = 14, C_FAULT = 15;
    localparam [2:0] R_ARITH = 0, R_LOGIC = 1, R_IMM = 2, R_EXTEND = 3, R_SPECIAL = 4, R_SWAP = 5;
    localparam [1:0] FL_NONE = 0, FL_ARITH = 1, FL_LOGIC = 2;
    localparam [1:0] E_INVALID = 1, E_PREFIX = 2, E_INT = 3;

    localparam [4:0] S_WAITI = 0, S_EXEC = 2, S_MEM = 3, S_LDWAIT = 4,
                     S_CALL1 = 5, S_CALL2 = 6, S_RET = 7, S_JUMP = 8, S_PUSH = 9, S_POP = 10,
                     S_BIT1 = 11, S_BIT2 = 12, S_MUL = 13, S_RETI1 = 15,
                     S_RETI2 = 16, S_RETI3 = 17, S_BRK1 = 18, S_BRK2 = 19, S_BRK3 = 20,
                     S_RETD1 = 21, S_RETD2 = 22, S_EXC1 = 23, S_EXC2 = 24, S_EXC3 = 25,
                     S_EXC4 = 26, S_EXC5 = 27, S_RESET = 28, S_STOP = 29;
    // Destinations of load data.
    localparam [2:0] M_NONE = 0, M_GPR = 1, M_ALR = 2, M_AHR = 3, M_T = 4, M_PSR = 5;
    // Adder operands.
    localparam [2:0] L_A = 0, L_B = 1, L_SP = 2, L_PC = 3, L_MAR = 4, L_ZERO = 5;
    localparam [1:0] RS_B = 0, RS_A = 1, RS_IMM = 2;
    localparam [1:0] I_K = 0, I_DECODE = 1;
    // Next PC sources at retirement.
    localparam [1:0] P_PLUS = 0, P_TARGET = 1, P_T = 2;
    // Register file write data.
    localparam [2:0] W_ALU = 0, W_EXT = 1, W_SPECIAL = 2, W_SWAP = 3, W_T = 4;

    function automatic [31:0] extend_load(
        input [31:0] value, input [1:0] size, input sign_extend
    );
        case (size)
            BYTE: extend_load = {{24{sign_extend && value[7]}}, value[7:0]};
            HALF: extend_load = {{16{sign_extend && value[15]}}, value[15:0]};
            default: extend_load = value;
        endcase
    endfunction

    // Architectural state, with the names and access of c33_core.sv.
    reg [31:0] psr /* verilator public_flat_rd */;
    reg [31:0] sp /* verilator public_flat_rw */;
    reg [31:0] alr /* verilator public_flat_rd */;
    reg [31:0] ahr /* verilator public_flat_rd */;
    reg [31:0] ttbr /* verilator public_flat_rd */;
    reg [31:0] idir /* verilator public_flat_rd */;
    reg sp_initialized /* verilator public_flat_rw */;
    reg debug_mode /* verilator public_flat_rd */;
    reg nmi_active /* verilator public_flat_rd */;
    reg nmi_previous, nmi_pending;
    // The address of the instruction executing, and from its retirement on,
    // the next one in program order.
    reg [31:0] pc /* verilator public_flat_rd */;
    reg delay_pending /* verilator public_flat_rd */;
    reg [31:0] delay_target /* verilator public_flat_rd */;
    // Prefixes ahead of the next instruction.
    reg [1:0] ext_count /* verilator public_flat_rd */;
    reg [25:0] ext_bits;
    // The next instruction sits in a delay slot.
    reg slot;
    // The pending delay target is the next instruction in sequence.
    reg delay_seq;
    // The fetch stream switched to the pending delay target when its slot
    // entered execute.
    reg delay_switched;

    // Fetch unit. fpc is the address of the request in flight while
    // fa_valid is set, and otherwise of the next request. The queue holds
    // the halfwords after the executing instruction, oldest in q0. Every
    // response enters the queue, so decode starts from a register.
    reg fetch_on, fa_valid;
    // The pending delay target came from a direct branch.
    reg delay_direct;
    reg [31:0] fpc;
    reg [15:0] q0, q1, q2;
    reg [1:0] q_count;

    reg [4:0] state /* verilator public_flat_rd */;
    reg [15:0] ir;
    // MAR addresses every data transfer.
    reg [31:0] mar;
    // T holds jump targets, loaded bytes and exception return addresses.
    reg [31:0] t;
    reg [4:0] count;
    reg [3:0] stack_reg;
    reg in_exception, exc_retire, exc_irq;
    reg [1:0] exc_return;
    reg [7:0] exc_vector;
    reg [3:0] exc_level;

    // ------------------------------------------------------------------
    // Decode, as in c33_core.sv, of the next instruction with the prefix
    // state that applies to it. Execute reads the results from registers.
    // ------------------------------------------------------------------
    wire fetch_ok = fa_valid && i_ready;
    wire fetch_failed = fa_valid && !i_ready;
    wire avail = q_count != 0;
    // The queue head flag under the name in c33_core.sv, which the board
    // stall profiles read.
    wire [0:0] q_valid /* verilator public_flat_rd */ = avail;
    wire [15:0] n_insn = q0;
    // On its last step, the executing instruction's prefix state is applied
    // here ahead of the registers.
    reg [OP_BITS-1:0] d_op;
    wire after_ext = state != S_WAITI && d_op == OP_EXT;
    // A prefix in a taken delayed branch's slot extends the slot to its
    // consumer: the delay stays pending and the consumer follows in
    // sequence, then the target. Outside the manual (slot instructions
    // take no prefix); the reference model and c33_core.sv do this. A
    // not-taken branch's target is the consumer, so its delay ends here.
    wire keep_delay = after_ext && delay_pending && (!delay_seq || delay_switched);
    wire [1:0] n_ext_count = state == S_WAITI ? ext_count : after_ext ? ext_count + 2'd1 : 2'd0;
    wire [25:0] n_ext_bits = after_ext ? {ext_count == 0 ? 13'b0 : ext_bits[12:0], ir[12:0]} : ext_bits;
    reg d_delayed_transfer;
    wire n_slot = state == S_WAITI ? slot : d_delayed_transfer;
    wire [OP_BITS-1:0] n_op;
    wire [FORM_BITS-1:0] n_form;
    assign {n_op, n_form} = decode_instruction(n_insn);

    wire [31:0] n_ext_offset = n_ext_count == 0 ? 32'b0 : {6'b0, n_ext_bits};
    wire [31:0] n_imm6_unsigned = {n_ext_offset[25:0], n_insn[9:4]};
    reg [31:0] n_imm6_signed, n_branch_offset;
    always @* begin
        case (n_ext_count)
            0: n_imm6_signed = {{26{n_insn[9]}}, n_insn[9:4]};
            1: n_imm6_signed = {{13{n_ext_bits[12]}}, n_ext_bits[12:0], n_insn[9:4]};
            default: n_imm6_signed = n_imm6_unsigned;
        endcase
        case (n_ext_count)
            0: n_branch_offset = {{23{n_insn[7]}}, n_insn[7:0], 1'b0};
            1: n_branch_offset = {{10{n_ext_bits[12]}}, n_ext_bits[12:0], n_insn[7:0], 1'b0};
            default: n_branch_offset = {n_ext_bits[25:16], n_ext_bits[12:0], n_insn[7:0], 1'b0};
        endcase
    end

    // The next instruction's address, and its direct branch target.
    wire [31:0] n_pc = state == S_WAITI ? pc : delay_pending && !keep_delay ? delay_target : pc + 32'd2;
    wire [31:0] n_target = n_pc + n_branch_offset;

    wire n_direct = n_insn[15:13] == 3'b000 && n_insn[12:11] != 2'b00;
    wire n_delayed = n_insn[8];
    wire n_delayed_transfer = (n_direct && n_delayed) || n_op == OP_JPR_D || n_op == OP_RET_D ||
                              ((n_op == OP_JP_D || n_op == OP_CALL_D) && n_form == F_R);

    reg [3:0] n_cls;
    reg [2:0] n_res;
    reg [1:0] n_flag, n_logic, n_width, n_exc;
    reg n_wr1, n_rhs_imm, n_lhs_b, n_sub, n_carry, n_store, n_postinc, n_sprel, n_signed;
    reg [31:0] n_imm;
    wire n_extended_register = n_form == F_R_R && n_ext_count != 0;
    always @* begin
        n_cls = C_SIMPLE;
        n_res = R_ARITH;
        n_flag = FL_NONE;
        n_logic = 0;
        n_exc = 0;
        n_wr1 = 0;
        n_rhs_imm = 0;
        n_lhs_b = 0;
        n_sub = 0;
        n_carry = 0;
        n_store = 0;
        n_postinc = 0;
        n_sprel = 0;
        n_signed = n_op == OP_LD_B || n_op == OP_LD_H;
        n_width = n_op == OP_LD_W ? WORD : n_op == OP_LD_H || n_op == OP_LD_UH ? HALF : BYTE;
        n_imm = n_ext_offset;
        case (n_op)
            OP_NOP: begin end
            OP_EXT: if (n_ext_count == 2) begin
                n_cls = C_EXC;
                n_exc = E_PREFIX;
            end
            OP_HALT, OP_SLP: n_cls = C_HALT;
            OP_LD_B, OP_LD_UB, OP_LD_H, OP_LD_UH, OP_LD_W: begin
                case (n_form)
                    F_R_I: begin
                        n_res = R_IMM;
                        n_wr1 = 1;
                        n_imm = n_imm6_signed;
                    end
                    F_R_R: begin
                        n_res = R_EXTEND;
                        n_wr1 = 1;
                    end
                    F_TO_SPECIAL: begin end
                    F_FROM_SPECIAL: begin
                        n_res = R_SPECIAL;
                        case (n_insn[7:4])
                            0, 1, 2, 3, 8, 10, 11: n_wr1 = 1;
                            // The silicon returns a stale PC outside a delay slot.
                            15: if (n_slot) n_wr1 = 1; else n_cls = C_FAULT;
                            default: begin end
                        endcase
                    end
                    default: begin
                        n_cls = C_MEM;
                        n_store = n_form == F_LRB_R || n_form == F_LRBP_R || n_form == F_LSPPIB_R;
                        n_postinc = n_form == F_R_LRBP || n_form == F_LRBP_R;
                        n_sprel = n_form == F_R_LSPPIB || n_form == F_LSPPIB_R;
                        if (n_sprel)
                            n_imm = n_ext_count == 0 ? n_imm6_unsigned << n_width : n_imm6_unsigned;
                        else if (n_postinc)
                            n_imm = 0;
                    end
                endcase
            end
            OP_ADD, OP_SUB, OP_ADC, OP_SBC, OP_CMP: begin
                if (n_form == F_SP_I) begin
                    n_imm = {20'b0, n_insn[9:0], 2'b0};
                end else begin
                    n_wr1 = n_op != OP_CMP;
                    n_flag = FL_ARITH;
                    n_sub = n_op == OP_SUB || n_op == OP_SBC || n_op == OP_CMP;
                    n_carry = n_op == OP_ADC || n_op == OP_SBC;
                    if (n_form == F_R_I) begin
                        n_rhs_imm = 1;
                        n_imm = n_op == OP_CMP ? n_imm6_signed : n_imm6_unsigned;
                    end else if (n_extended_register && !n_carry) begin
                        n_rhs_imm = 1;
                        n_lhs_b = 1;
                    end
                end
            end
            OP_AND, OP_OR, OP_XOR, OP_NOT: begin
                n_res = R_LOGIC;
                n_wr1 = 1;
                n_flag = FL_LOGIC;
                n_logic = n_op == OP_AND ? 2'd0 : n_op == OP_OR ? 2'd1 : n_op == OP_XOR ? 2'd2 : 2'd3;
                if (n_form == F_R_I) begin
                    n_rhs_imm = 1;
                    n_imm = n_imm6_signed;
                end else if (n_extended_register && n_op != OP_NOT) begin
                    n_rhs_imm = 1;
                    n_lhs_b = 1;
                end
            end
            OP_SLL, OP_SLA, OP_SRL, OP_SRA, OP_RL, OP_RR: n_cls = C_SHIFT;
            OP_MLT_W, OP_MLTU_W, OP_MLT_H, OP_MLTU_H: n_cls = C_MUL;
            OP_SWAP, OP_SWAPH: begin
                n_res = R_SWAP;
                n_wr1 = 1;
            end
            OP_JP, OP_JP_D,
            OP_JREQ, OP_JREQ_D, OP_JRNE, OP_JRNE_D, OP_JRGT, OP_JRGT_D,
            OP_JRGE, OP_JRGE_D, OP_JRLT, OP_JRLT_D, OP_JRLE, OP_JRLE_D,
            OP_JRUGT, OP_JRUGT_D, OP_JRUGE, OP_JRUGE_D,
            OP_JRULT, OP_JRULT_D, OP_JRULE, OP_JRULE_D: begin
                n_cls = C_BRANCH;
                if (n_form != F_R)
                    n_imm = n_branch_offset;
            end
            OP_JPR, OP_JPR_D: n_cls = C_JPR;
            OP_CALL, OP_CALL_D: begin
                n_cls = C_CALL;
                if (n_form != F_R)
                    n_imm = n_branch_offset;
            end
            OP_RET, OP_RET_D: n_cls = C_RET;
            OP_PUSH, OP_POP, OP_PUSHN, OP_POPN, OP_PUSHS, OP_POPS: n_cls = C_STACK;
            OP_BTST, OP_BSET, OP_BCLR, OP_BNOT: n_cls = C_BIT;
            OP_PSRSET, OP_PSRCLR: begin end
            OP_INT: begin
                n_cls = C_EXC;
                n_exc = E_INT;
            end
            OP_RETI: n_cls = C_RETI;
            OP_BRK: n_cls = C_BRK;
            OP_RETD: n_cls = C_RETD;
            OP_INVALID: begin
                n_cls = C_EXC;
                n_exc = E_INVALID;
            end
            // The PE decodes coprocessor instructions. This core has no coprocessor port.
            default: n_cls = C_FAULT;
        endcase
    end

    reg [FORM_BITS-1:0] d_form;
    reg [3:0] d_cls;
    reg [2:0] d_res;
    reg [1:0] d_flag, d_logic, d_width, d_exc;
    reg d_wr1, d_rhs_imm, d_lhs_b, d_sub, d_carry, d_store, d_postinc, d_sprel, d_signed;
    // A memory access whose address is its base register's value, and one
    // relative to SP whose address d_sp_addr holds.
    reg d_reg_addr, d_sp_early;
    reg [31:0] d_sp_addr;
    reg [31:0] d_imm, d_target;
    wire d_delayed = ir[8];
    // SP plus an SP-relative offset is added in decode, from SP as it
    // stands. It holds the access's address unless the instruction that
    // finishes in that clock writes SP.
    wire [31:0] n_sp_offset = n_ext_count == 0 ? n_imm6_unsigned << n_width : n_imm6_unsigned;
    wire sp_settled = state == S_WAITI ||
                      (d_cls == C_SIMPLE && d_form != F_SP_I && d_form != F_TO_SPECIAL) ||
                      d_cls == C_SHIFT || d_cls == C_BRANCH || d_cls == C_JPR || d_cls == C_MEM ||
                      d_cls == C_BIT || d_cls == C_MUL || d_cls == C_HALT;
    // Loaded on the edge that takes the next instruction into execute.
    reg consume;
    always @(posedge clk) begin
        if (consume) begin
            d_op <= n_op;
            d_form <= n_form;
            d_cls <= n_cls;
            d_res <= n_res;
            d_flag <= n_flag;
            d_logic <= n_logic;
            d_width <= n_width;
            d_exc <= n_exc;
            d_wr1 <= n_wr1;
            d_rhs_imm <= n_rhs_imm;
            d_lhs_b <= n_lhs_b;
            d_sub <= n_sub;
            d_carry <= n_carry;
            d_store <= n_store;
            d_postinc <= n_postinc;
            d_sprel <= n_sprel;
            d_reg_addr <= n_cls == C_MEM && !n_sprel && (n_postinc || n_ext_count == 0);
            d_sp_early <= n_cls == C_MEM && n_sprel && sp_settled;
            d_sp_addr <= sp + n_sp_offset;
            d_signed <= n_signed;
            d_imm <= n_imm;
            d_target <= n_target;
            d_delayed_transfer <= n_delayed_transfer;
        end
    end

    wire [3:0] rd = ir[3:0], rs = ir[7:4];

    reg condition_met;
    always @* begin
        case (ir[12:9])
            4:  condition_met = !psr[Z] && psr[N] == psr[V];
            5:  condition_met = psr[N] == psr[V];
            6:  condition_met = psr[N] != psr[V];
            7:  condition_met = psr[Z] || psr[N] != psr[V];
            8:  condition_met = !psr[C] && !psr[Z];
            9:  condition_met = !psr[C];
            10: condition_met = psr[C];
            11: condition_met = psr[C] || psr[Z];
            12: condition_met = psr[Z];
            13: condition_met = !psr[Z];
            default: condition_met = 1'b1;
        endcase
    end
    wire direct = d_form != F_R;
    wire branch_taken = !direct || condition_met;

    wire push = d_op == OP_PUSH || d_op == OP_PUSHN || d_op == OP_PUSHS;
    wire special_stack = d_op == OP_PUSHS || d_op == OP_POPS;
    wire [3:0] stack_first = push || d_op == OP_POP ? rd : special_stack ? 4'd2 : 4'd0;
    wire [3:0] stack_last = push && d_op != OP_PUSH ? (special_stack ? 4'd2 : 4'd0) : rd;
    wire [3:0] stack_next = push ? stack_reg - 4'd1 : stack_reg + 4'd1;
    wire stack_final = stack_reg == stack_last;
    wire stack_noop = special_stack && rd != 4'd2 && rd != 4'd3;

    wire half_multiply = d_op == OP_MLT_H || d_op == OP_MLTU_H;
    wire signed_multiply = d_op == OP_MLT_H || d_op == OP_MLT_W;

    // ------------------------------------------------------------------
    // Register file and memory stage
    // ------------------------------------------------------------------
    reg [3:0] a_idx, b_idx;
    wire [31:0] a_ram, b_ram;
    wire rf_en;
    wire [3:0] rf_idx;
    wire [31:0] rf_data;
    c33_mc_regfile regfile (
        .clk(clk), .we(rf_en), .w_idx(rf_idx), .w_data(rf_data),
        .a_idx(a_idx), .b_idx(b_idx), .a_data(a_ram), .b_data(b_ram)
    );
    // A read registered on the edge of a write to the same register gets the
    // RAM's old data, and these registers supply the new.
    reg a_bypass, b_bypass;
    reg [31:0] bypass_data;
    reg [3:0] a_read, b_read;
    always @(posedge clk) begin
        a_bypass <= rf_en && rf_idx == a_idx;
        b_bypass <= rf_en && rf_idx == b_idx;
        bypass_data <= rf_data;
        a_read <= a_idx;
        b_read <= b_idx;
    end
    // Load data waits in the pending write until the port is free, and a
    // read of its register takes it from there. Both selects come from
    // registers, so the RAM data passes one multiplexer.
    reg p_valid;
    reg [3:0] p_idx;
    reg [31:0] p_data;
    wire a_pending = p_valid && p_idx == a_read;
    wire b_pending = p_valid && p_idx == b_read;
    wire [31:0] a_held = a_pending ? p_data : bypass_data;
    wire [31:0] b_held = b_pending ? p_data : bypass_data;
    wire [31:0] a_value = a_pending || a_bypass ? a_held : a_ram;
    wire [31:0] b_value = b_pending || b_bypass ? b_held : b_ram;
    wire [31:0] a_ext = half_multiply ? {{16{signed_multiply && a_value[15]}}, a_value[15:0]} : a_value;
    wire [31:0] b_ext = half_multiply ? {{16{signed_multiply && b_value[15]}}, b_value[15:0]} : b_value;

    reg m_valid;
    reg [2:0] m_dest;
    reg [3:0] m_idx;
    reg [1:0] m_size;
    reg m_signed;
    wire advance = !m_valid || d_ready;
    wire m_done = m_valid && d_ready;
    // A request on d_req this cycle is accepted.
    wire can_issue = !reset && !d_busy && advance;
    // m_early marks a load whose data arrived with d_early, ahead of its
    // d_ready.
    reg m_early;
    wire load_gpr = m_done && m_dest == M_GPR && !m_early;
    // A load into a general register is in flight.
    wire load_pending = m_valid && m_dest == M_GPR && !m_early;

    // ------------------------------------------------------------------
    // Adder and the other datapath units
    // ------------------------------------------------------------------
    reg [2:0] l_sel;
    reg [1:0] r_sel, imm_sel;
    reg [3:0] kval;
    reg sub, use_carry;
    reg [31:0] lhs, rhs, imm;
    always @* begin
        case (imm_sel)
            I_DECODE: imm = d_imm;
            default: imm = {28'b0, kval};
        endcase
        case (l_sel)
            L_A: lhs = a_value;
            L_B: lhs = b_ext;
            L_SP: lhs = sp;
            L_PC: lhs = pc;
            L_MAR: lhs = mar;
            default: lhs = 32'b0;
        endcase
        case (r_sel)
            RS_B: rhs = b_value;
            RS_A: rhs = a_ext;
            default: rhs = imm;
        endcase
    end
    // Subtraction adds the inverted operand and reports a borrow in PSR.C.
    wire [31:0] rhs_add = rhs ^ {32{sub}};
    wire [32:0] sum = {1'b0, lhs} + {1'b0, rhs_add} + {32'b0, (use_carry && psr[C]) ^ sub};
    wire sum_carry = sum[32] ^ sub;
    wire sum_overflow = (lhs[31] ^ rhs[31] ^ !sub) && (lhs[31] ^ sum[31]);
    reg [31:0] logic_result;
    always @* begin
        case (d_logic)
            0: logic_result = lhs & rhs;
            1: logic_result = lhs | rhs;
            2: logic_result = lhs ^ rhs;
            default: logic_result = ~rhs;
        endcase
    end
    wire [31:0] alu_out = d_res == R_LOGIC ? logic_result : sum[31:0];
    wire [31:0] target = {sum[31:1], 1'b0};
    wire [31:0] pc_plus = pc + 32'd2;
    // Radix-4 Booth multiply, two digits a step. ALR starts as the
    // multiplier and collects the product's low word four bits a step from
    // the 35-bit accumulator macc; booth_prev is the multiplier bit below
    // the next digit. Eight steps cover the multiplier, and a ninth adds the
    // multiplicand once more when an unsigned multiplier's top bit, worth
    // +2^31 instead of -2^31 to the Booth digits, is set.
    reg [34:0] macc;
    reg booth_prev;
    wire [34:0] mcand = {{3{signed_multiply && a_ext[31]}}, a_ext};
    wire last_step = count == 0;
    // A digit's term, inverted when negative, with the carry that completes
    // the negation in bit 35.
    function automatic [35:0] booth_term(input [2:0] digit, input [34:0] multiplicand);
        reg negative;
        reg [34:0] magnitude;
        begin
            negative = digit[2] && digit[1:0] != 2'b11;
            magnitude = digit == 3'b000 || digit == 3'b111 ? 35'b0 :
                        digit == 3'b011 || digit == 3'b100 ? multiplicand << 1 : multiplicand;
            booth_term = {negative, magnitude ^ {35{negative}}};
        end
    endfunction
    wire [2:0] booth_digit = last_step ? {2'b00, !signed_multiply && booth_prev} :
                                         {alr[1:0], booth_prev};
    wire [35:0] booth_term1 = booth_term(booth_digit, mcand);
    wire [35:0] booth_term2 = booth_term(alr[3:1], mcand);
    wire [34:0] booth_sum = macc + booth_term1[34:0] + {34'b0, booth_term1[35]};
    wire [34:0] booth_mid = {{2{booth_sum[34]}}, booth_sum[34:2]};
    wire [34:0] booth_sum2 = booth_mid + booth_term2[34:0] + {34'b0, booth_term2[35]};

    reg [31:0] special_value;
    always @* begin
        case (rs)
            0: special_value = psr;
            1: special_value = sp;
            2: special_value = alr;
            3: special_value = ahr;
            8: special_value = ttbr;
            10: special_value = idir;
            11: special_value = DBBR;
            default: special_value = pc_plus;
        endcase
    end

    wire shift_left = d_op == OP_SLL || d_op == OP_SLA || d_op == OP_RL;
    wire rotate = d_op == OP_RL || d_op == OP_RR;
    // A barrel shifter on the execute step's operands: rd, and the amount
    // from rs or the immediate. One 64-bit funnel shifts right; a left
    // shift or rotate reverses the bits on the way in and on the way out.
    wire [4:0] shift_count = d_form == F_R_R ? b_value[4:0] : ir[8:4];
    wire fill = d_op == OP_SRA && a_value[31];
    function automatic [31:0] reverse_bits(input [31:0] value);
        integer k;
        for (k = 0; k < 32; k = k + 1)
            reverse_bits[k] = value[31 - k];
    endfunction
    wire [31:0] shift_in = shift_left ? reverse_bits(a_value) : a_value;
    wire [63:0] funnel = {rotate ? shift_in : {32{fill}}, shift_in} >> shift_count;
    wire [31:0] shift_result = shift_left ? reverse_bits(funnel[31:0]) : funnel[31:0];

    wire [7:0] bit_mask = 8'b1 << ir[2:0];
    reg [7:0] bit_result;
    always @* begin
        case (d_op)
            OP_BSET: bit_result = t[7:0] | bit_mask;
            OP_BCLR: bit_result = t[7:0] & ~bit_mask;
            default: bit_result = t[7:0] ^ bit_mask;
        endcase
    end

    // ------------------------------------------------------------------
    // Control
    // ------------------------------------------------------------------
    wire nmi_arrived = nmi && !nmi_previous && sp_initialized && !nmi_active && !debug_mode;
    // Interrupts are taken in place of the instruction in execute, before
    // its first step.
    wire boundary = state == S_EXEC && !sleeping && !debug_mode && !slot && ext_count == 0;
    wire take_nmi = boundary && (nmi_pending || nmi_arrived);
    // The request is compared with the interrupt level one cycle ahead.
    // irq_hold covers the cycle after a write to PSR, when that comparison
    // used the old level.
    reg irq_above, irq_hold;
    reg [7:0] irq_vector_q;
    reg [3:0] irq_level_q;
    wire take_irq = boundary && !take_nmi && irq_above && !irq_hold && psr[IE];
    // A load retires when it issues. An instruction behind it waits while
    // the load is in flight if it names the load's register, writes the
    // register file with load data already pending, or is not a one-step
    // operation, branch or memory access. The fields name registers in
    // these classes, and an immediate that matches costs a clock. A direct
    // branch reads only PSR.
    wire one_step = d_cls == C_SIMPLE || d_cls == C_SHIFT || d_cls == C_BRANCH ||
                    d_cls == C_JPR || d_cls == C_MEM;
    wire exec_writes = (d_cls == C_SIMPLE && d_wr1) || d_cls == C_SHIFT ||
                       (d_cls == C_MEM && d_reg_addr && d_postinc);
    wire load_hold = load_pending && !(d_cls == C_BRANCH && direct) &&
                     (!one_step || m_idx == rd || m_idx == rs || (p_valid && exec_writes));
    wire exec_go = state == S_EXEC && !sleeping && !take_nmi && !take_irq && !load_hold;
    wire exec_issue = d_cls == C_MEM && (d_reg_addr || d_sp_early);
    // Early requests already have an address. Keep the ALU's operand muxes
    // and carry chain off the request, retirement and RAM write enables.
    // For post-increment the access uses the original base.
    wire [31:0] exec_addr = d_sprel ? d_sp_addr : b_value;
    wire early_misaligned = (d_width != BYTE && exec_addr[0]) || (d_width == WORD && exec_addr[1]);
    wire sum_misaligned = (d_width != BYTE && sum[0]) || (d_width == WORD && sum[1]);
    wire misaligned = d_cls == C_MEM && (exec_issue ? early_misaligned : sum_misaligned);
    wire sync_exception = d_cls == C_EXC || misaligned;

    reg req, req_write, req_signed;
    reg [1:0] req_size;
    reg [2:0] rq_dest;
    reg [3:0] rq_idx;
    reg [31:0] wdata;
    reg [2:0] w_sel;
    always @* begin
        l_sel = L_ZERO;
        r_sel = RS_IMM;
        imm_sel = I_K;
        kval = 0;
        sub = 0;
        use_carry = 0;
        a_idx = rd;
        b_idx = rs;
        req = 0;
        req_write = 0;
        req_size = WORD;
        req_signed = 0;
        rq_dest = M_NONE;
        rq_idx = rd;
        wdata = a_value;
        w_sel = W_ALU;
        case (state)
            S_EXEC: case (d_cls)
                C_SIMPLE: begin
                    l_sel = d_lhs_b ? L_B : L_A;
                    r_sel = d_rhs_imm ? RS_IMM : RS_B;
                    imm_sel = I_DECODE;
                    sub = d_sub;
                    use_carry = d_carry;
                    if (d_form == F_SP_I) begin
                        l_sel = L_SP;
                        r_sel = RS_IMM;
                        sub = d_op == OP_SUB;
                    end
                    if (d_res == R_IMM) begin
                        l_sel = L_ZERO;
                        r_sel = RS_IMM;
                    end
                    if (d_form == F_TO_SPECIAL) begin
                        l_sel = L_ZERO;
                        r_sel = RS_B;
                    end
                    w_sel = d_res == R_SPECIAL ? W_SPECIAL : d_res == R_EXTEND ? W_EXT :
                            d_res == R_SWAP ? W_SWAP : W_ALU;
                end
                C_MEM, C_BIT: begin
                    l_sel = d_sprel ? L_SP : L_B;
                    imm_sel = I_DECODE;
                    // An address from the register or from decode is
                    // requested in this step, which repeats until the
                    // request is accepted. The adder computes a base update.
                    if (exec_issue) begin
                        req = exec_go && !early_misaligned;
                        req_write = d_store;
                        req_size = d_width;
                        req_signed = d_signed;
                        if (!d_store && !(d_postinc && rd == rs))
                            rq_dest = M_GPR;
                    end
                    if (d_cls == C_MEM && d_reg_addr) begin
                        imm_sel = I_K;
                        kval = 4'd1 << d_width;
                    end
                end
                C_BRANCH: begin
                    if (!branch_taken) begin
                        l_sel = L_PC;
                        kval = d_delayed ? 4'd4 : 4'd2;
                    end else if (direct) begin
                        l_sel = L_PC;
                        imm_sel = I_DECODE;
                    end else begin
                        l_sel = L_A;
                    end
                end
                C_JPR: begin
                    l_sel = L_PC;
                    r_sel = RS_A;
                end
                C_CALL: begin
                    l_sel = L_SP;
                    kval = 4;
                    sub = 1;
                end
                C_STACK: begin
                    l_sel = L_SP;
                    kval = push ? 4'd4 : 4'd0;
                    sub = push;
                end
                C_RET: l_sel = L_SP;
                C_RETI: begin
                    l_sel = L_SP;
                    kval = 4;
                end
                C_MUL: l_sel = L_B;
                C_SHIFT: w_sel = W_T;
                C_BRK: a_idx = 0;
                default: begin end
            endcase
            S_MEM: begin
                req = 1;
                req_write = d_store;
                req_size = d_width;
                req_signed = d_signed;
                // The base update wins when it shares the load's register.
                if (!d_store && !(d_postinc && rd == rs))
                    rq_dest = M_GPR;
                l_sel = L_B;
                kval = 4'd1 << d_width;
            end
            S_CALL1: begin
                l_sel = L_PC;
                kval = d_delayed ? 4'd4 : 4'd2;
            end
            S_CALL2: begin
                req = 1;
                req_write = 1;
                wdata = t;
                if (direct) begin
                    l_sel = L_PC;
                    imm_sel = I_DECODE;
                end else begin
                    l_sel = L_A;
                end
            end
            S_RET: begin
                req = 1;
                rq_dest = M_T;
                l_sel = L_SP;
                kval = 4;
            end
            S_PUSH: begin
                req = 1;
                req_write = 1;
                if (special_stack)
                    wdata = stack_reg == 4'd2 ? alr : ahr;
                // Read the next register while this one is stored.
                if (can_issue && !stack_final)
                    a_idx = stack_next;
                else
                    a_idx = stack_reg;
                l_sel = L_SP;
                kval = 4;
                sub = 1;
            end
            S_POP: begin
                req = 1;
                rq_dest = !special_stack ? M_GPR : stack_reg == 4'd2 ? M_ALR : M_AHR;
                rq_idx = stack_reg;
                l_sel = L_SP;
                kval = 4;
            end
            S_BIT1: begin
                req = 1;
                req_size = BYTE;
                rq_dest = M_T;
            end
            S_BIT2: begin
                // The byte is in T once the memory stage is empty.
                req = !m_valid && d_op != OP_BTST;
                req_write = 1;
                req_size = BYTE;
                wdata = {24'b0, bit_result};
            end
            S_RETI1: begin
                req = 1;
                rq_dest = M_T;
                l_sel = L_SP;
            end
            S_RETI2: begin
                req = 1;
                rq_dest = M_PSR;
            end
            S_RETI3: begin
                l_sel = L_SP;
                kval = 8;
            end
            S_BRK1: begin
                req = 1;
                req_write = 1;
                wdata = pc_plus;
                a_idx = 0;
            end
            S_BRK2: begin
                req = 1;
                req_write = 1;
                a_idx = 0;
            end
            S_BRK3, S_RETD2, S_EXC5: begin
                req = 1;
                rq_dest = M_T;
            end
            S_RETD1: begin
                req = 1;
                rq_dest = M_GPR;
                rq_idx = 0;
            end
            S_EXC1: begin
                l_sel = L_PC;
                kval = exc_return == 1 ? 4'd2 : exc_return == 2 ? 4'd4 : 4'd0;
                sub = exc_return == 2;
            end
            S_EXC2, S_EXC3, S_EXC4: begin
                req = state != S_EXC2;
                req_write = 1;
                wdata = state == S_EXC3 ? t : psr;
                l_sel = L_SP;
                kval = state == S_EXC2 ? 4'd4 : 4'd8;
                sub = 1;
            end
            default: begin end
        endcase
        // The next instruction's registers, for its first execute step.
        if (consume) begin
            a_idx = n_insn[3:0];
            b_idx = n_insn[7:4];
        end
    end

    assign d_req = !reset && req;
    assign d_write = req_write;
    assign d_copy = 1'b0;
    assign d_addr = state != S_EXEC ? mar : exec_addr;
    assign d_size = req_size;
    assign d_wdata = wdata;
    wire issue = req && can_issue;

    // Retirement: fin marks an instruction's last step. A next PC in
    // sequence continues the fetch stream, and any other redirects it.
    reg fin, fin_delay, fin_seq;
    reg [1:0] fin_sel;
    always @* begin
        fin = 0;
        fin_delay = 0;
        fin_seq = 1;
        fin_sel = P_PLUS;
        case (state)
            // Synchronous exceptions come from classes that never retire
            // here.
            S_EXEC: if (exec_go) case (d_cls)
                C_SIMPLE, C_HALT, C_SHIFT: fin = 1;
                C_BRANCH, C_JPR: begin
                    fin = 1;
                    fin_delay = d_delayed;
                    fin_seq = d_cls == C_BRANCH && !branch_taken;
                    fin_sel = P_TARGET;
                end
                C_STACK: fin = stack_noop;
                C_MEM: fin = issue;
                default: begin end
            endcase
            S_MEM: fin = issue;
            S_LDWAIT: fin = advance;
            S_CALL2: begin
                fin = issue;
                fin_delay = d_delayed;
                fin_seq = 0;
                fin_sel = P_TARGET;
            end
            S_JUMP: begin
                fin = !m_valid && !in_exception;
                fin_delay = d_delayed;
                fin_seq = 0;
                fin_sel = P_T;
            end
            S_PUSH: fin = issue && stack_final;
            S_BIT2: fin = !m_valid && (d_op == OP_BTST || issue);
            S_MUL: fin = count == 0;
            S_RETI3: begin
                fin = !m_valid;
                fin_seq = 0;
                fin_sel = P_T;
            end
            default: begin end
        endcase
    end
    wire [31:0] t_target = {t[31:1], 1'b0};
    // The adder computes a not-taken branch's successor and jpr's target.
    wire adder_target = d_cls == C_JPR || (d_cls == C_BRANCH && !branch_taken);
    wire [31:0] jump_target = adder_target ? target : direct ? d_target : {a_value[31:1], 1'b0};
    wire [31:0] fin_next = fin_sel == P_TARGET ? jump_target : fin_sel == P_T ? t_target : pc_plus;
    wire [31:0] pc_new = delay_pending && !keep_delay ? delay_target : fin_delay ? pc_plus : fin_next;
    wire sequential = keep_delay ? !delay_seq : delay_pending ? delay_seq : fin_delay || fin_seq;
    wire exc_jump = state == S_JUMP && !m_valid && in_exception;
    wire redirect = (fin && !sequential) || exc_jump;
    always @* consume = (state == S_WAITI || (fin && sequential)) && avail;
    // A taken delayed transfer whose slot enters execute switches the fetch
    // stream to its target at once, and the slot then retires in sequence.
    wire early = fin && fin_delay && !delay_pending && !fin_seq && consume;
    wire switch_stream = redirect || early;
    wire [31:0] stream_pc = exc_jump ? t_target : early ? fin_next : pc_new;
    // The new stream's first request goes out in the same cycle when the
    // switch and its address depend on registers alone, and otherwise in
    // the next.
    // Targets from the register file or the adder wait for the next.
    // fin_now repeats fin for the four states whose switch can request at
    // once, none of which waits on the data port, so the data port's busy
    // signals stay off the fetch address path.
    reg fin_now;
    always @* begin
        case (state)
            S_EXEC: fin_now = exec_go && (d_cls == C_SIMPLE || d_cls == C_HALT || d_cls == C_SHIFT ||
                                          d_cls == C_BRANCH || d_cls == C_JPR ||
                                          (d_cls == C_STACK && stack_noop));
            S_JUMP: fin_now = !m_valid && !in_exception;
            S_MUL: fin_now = count == 0;
            S_RETI3: fin_now = !m_valid;
            default: fin_now = 0;
        endcase
    end
    wire fetch_flush = state == S_EXEC && (take_nmi || take_irq ||
                                           (exec_go && (sync_exception || d_cls == C_FAULT)));
    wire switch_now = ((fin_now && !sequential) || exc_jump ||
                       (fin_now && fin_delay && !delay_pending && !fin_seq && sequential && avail)) &&
                      !(state == S_EXEC && !delay_pending && (adder_target || !direct)) && !keep_delay;

    // A response in the cycle of a switch, an exception or a failed
    // response is dropped.
    wire [2:0] q_room = {1'b0, q_count} + {2'b0, fa_valid};
    assign i_req = !reset && (switch_now || (fetch_on && q_room <= 3'd2));

    // Branch target buffer. The first halfword fetched after a switch to a
    // direct branch's target is kept with its address. A later switch to
    // the same address puts it in q0 and requests the following halfword
    // in the same cycle. A store to its word empties an entry, and an
    // exception or any other switch empties them all, so code that DMA or
    // a loader writes is reached with the buffer empty. Only targets at
    // the start of a word are kept, so the following halfword's address
    // differs from the target's in bit 1 alone, and a hit sets that bit:
    // the lookup stays off the address bits that select the memory. TB_N
    // is the number of entries; with 0, every switch fetches its target.
    localparam integer TB_N = 0;
    localparam integer TB_SIZE = TB_N > 0 ? TB_N : 1;
    localparam integer TB_W = TB_N > 1 ? $clog2(TB_N) : 1;
    reg [TB_SIZE-1:0] tb_valid;
    reg [29:0] tb_addr [0:TB_SIZE-1];
    reg [15:0] tb_data [0:TB_SIZE-1];
    reg tb_cap, st_valid;
    reg [TB_W-1:0] tb_slot, tb_victim;
    reg [29:0] st_addr;
    wire tb_eligible = !exc_jump && (delay_pending ? delay_direct : state == S_EXEC);
    wire [31:0] direct_pc = delay_pending ? delay_target : d_target;
    reg [TB_SIZE-1:0] tb_match;
    reg [15:0] tb_hit_data;
    reg [TB_W-1:0] tb_hit_slot;
    wire [TB_W-1:0] tb_after_hit = TB_N > 1 ? tb_hit_slot + 1'b1 : {TB_W{1'b0}};
    wire [TB_W-1:0] tb_after_victim = TB_N > 1 ? tb_victim + 1'b1 : {TB_W{1'b0}};
    integer tbi;
    always @* begin
        tb_hit_data = 0;
        tb_hit_slot = 0;
        for (tbi = 0; tbi < TB_SIZE; tbi = tbi + 1) begin
            tb_match[tbi] = tb_valid[tbi] && !direct_pc[1] && tb_addr[tbi] == direct_pc[31:2];
            if (tb_match[tbi]) begin
                tb_hit_data = tb_hit_data | tb_data[tbi];
                tb_hit_slot = tbi[TB_W-1:0];
            end
        end
    end
    wire tb_hit = TB_N > 0 && tb_eligible && tb_match != 0;
    wire tb_use = switch_now && tb_hit;
    wire st_cap = st_valid && st_addr == tb_addr[tb_slot];
    // The same-clock request's address comes from registers only: the
    // decoded target, T or the delay slot's target.
    wire [31:0] now_pc = exc_jump ? t_target : delay_pending ? delay_target :
                         state == S_EXEC ? d_target : t_target;
    assign i_addr = switch_now ? {now_pc[31:2], now_pc[1] | tb_hit, now_pc[0]} :
                    fa_valid ? fpc + 32'd2 : fpc;

    // Register file writes. Results and base updates take the port in
    // their own step, and load data goes to the pending write, which takes
    // the port in a step that leaves it free. The step's own write selects
    // the port from registers and load_hold, so a stalled base update or an
    // interrupted execute step leaves it idle for a clock.
    wire [31:0] load_data = extend_load(d_rdata, m_size, m_signed);
    wire [31:0] ext_loaded = extend_load(b_value, d_width, d_signed);
    wire step_writes = (state == S_EXEC && exec_writes && !load_hold) ||
                       (state == S_MEM && d_postinc);
    // The adder and the shifter settle last, so their results enter the
    // port's last multiplexer, and the other sources are selected first.
    wire late = w_sel == W_ALU || w_sel == W_T;
    wire [31:0] late_data = w_sel == W_T ? shift_result : alu_out;
    reg [31:0] early_data;
    always @* case (w_sel)
        W_EXT: early_data = ext_loaded;
        W_SPECIAL: early_data = special_value;
        default: early_data = d_op == OP_SWAP ?
            {b_value[7:0], b_value[15:8], b_value[23:16], b_value[31:24]} :
            {b_value[23:16], b_value[31:24], b_value[7:0], b_value[15:8]};
    endcase
    // The step's own write. c33_test.sv watches these.
    wire w1_en = step_writes && (state == S_EXEC && d_cls != C_MEM ? exec_go : issue);
    wire [3:0] w1_idx = d_cls == C_MEM ? rs : rd;
    wire [31:0] w1_data = late ? late_data : early_data;
    wire p_written = p_valid && !step_writes;
    wire [31:0] other_data = step_writes ? early_data : p_data;
    assign rf_en = w1_en || p_written;
    assign rf_idx = step_writes ? w1_idx : p_idx;
    assign rf_data = step_writes && late ? late_data : other_data;
    // Load data that comes with d_early takes the pending write when the
    // write is free, and d_ready then completes the access.
    wire early_gpr = d_early && load_pending && !d_ready && !(p_valid && !p_written);
    // synthesis translate_off
    always @(posedge clk)
        if (!reset && load_gpr && p_valid && !p_written)
            $fatal(1, "load data arrived with the pending write full");
    // synthesis translate_on

    // c33_test.sv watches these too: load data reaches the architectural
    // registers when it arrives, and the pending write holds it until the
    // RAM takes it.
    wire w2_en = load_gpr || early_gpr;
    wire [3:0] w2_idx = m_idx;
    wire [31:0] m_data = load_data;
    wire [2:0] req_dest = rq_dest;
    wire [3:0] req_idx = rq_idx;
    // c33_test.sv reads the prefix and store pairs of the pipelined core
    // from these. This core never pairs.
    wire x_valid = 0, x_pair = 0;
    wire [31:0] x_pc = 0;
    wire [12:0] x_prefix = 0;

    // ------------------------------------------------------------------
    // State
    // ------------------------------------------------------------------
    always @(posedge clk) begin
        if (reset) begin
            psr <= 0;
            sp <= 0;
            alr <= 0;
            ahr <= 0;
            ttbr <= {RESET_TTBR[31:10], 10'b0};
            idir <= 32'h0600_0000;
            sp_initialized <= 0;
            debug_mode <= 0;
            nmi_active <= 0;
            nmi_previous <= 0;
            nmi_pending <= 0;
            pc <= 0;
            delay_pending <= 0;
            delay_target <= 0;
            delay_direct <= 0;
            tb_valid <= 0;
            tb_cap <= 0;
            tb_victim <= 0;
            st_valid <= 0;
            ext_count <= 0;
            ext_bits <= 0;
            slot <= 0;
            delay_seq <= 0;
            delay_switched <= 0;
            fetch_on <= 0;
            fa_valid <= 0;
            fpc <= 0;
            q_count <= 0;
            q0 <= 0;
            q1 <= 0;
            q2 <= 0;
            state <= S_RESET;
            ir <= 0;
            mar <= 0;
            t <= 0;
            count <= 0;
            macc <= 0;
            booth_prev <= 0;
            stack_reg <= 0;
            in_exception <= 0;
            exc_retire <= 0;
            exc_irq <= 0;
            exc_return <= 0;
            exc_vector <= 0;
            exc_level <= 0;
            irq_above <= 0;
            irq_hold <= 0;
            irq_vector_q <= 0;
            irq_level_q <= 0;
            m_valid <= 0;
            m_early <= 0;
            p_valid <= 0;
            m_dest <= M_NONE;
            m_idx <= 0;
            m_size <= 0;
            m_signed <= 0;
            sleeping <= 0;
            fault <= 0;
            irq_ack <= 0;
            retire_valid <= 0;
            retire_pc <= 0;
            retire_insn <= 0;
        end else begin
            retire_valid <= 0;
            irq_ack <= 0;
            irq_above <= irq_valid && irq_level > psr[11:8];
            irq_vector_q <= irq_vector;
            irq_level_q <= irq_level;
            irq_hold <= (exec_go && d_cls == C_SIMPLE && d_form == F_TO_SPECIAL) ||
                        (m_done && m_dest == M_PSR) || (state == S_EXC4 && issue);
            nmi_previous <= nmi;
            if (nmi_arrived)
                nmi_pending <= 1;
            if (sleeping && (wake || irq_valid || nmi_pending))
                sleeping <= 0;

            // Memory stage
            if (issue)
                m_early <= 0;
            else if (early_gpr)
                m_early <= 1;
            if (issue) begin
                m_valid <= 1;
                m_dest <= rq_dest;
                m_idx <= rq_idx;
                m_size <= req_size;
                m_signed <= req_signed;
            end else if (advance) begin
                m_valid <= 0;
            end
            // A step's own write to the pending register supersedes the
            // load data. load_hold keeps a load in flight to the register
            // from arriving in that step.
            if (load_gpr || early_gpr) begin
                p_valid <= 1;
                p_idx <= m_idx;
                p_data <= load_data;
            end else if (p_written || (w1_en && w1_idx == p_idx)) begin
                p_valid <= 0;
            end
            if (m_done) begin
                case (m_dest)
                    M_ALR: alr <= d_rdata;
                    M_AHR: ahr <= d_rdata;
                    M_T: t <= d_rdata;
                    M_PSR: psr <= d_rdata & PSR_MASK;
                    default: begin end
                endcase
            end

            case (state)
                S_WAITI: if (consume) state <= S_EXEC;
                S_EXEC: if (take_nmi || take_irq) begin
                    in_exception <= 1;
                    exc_retire <= 0;
                    exc_return <= 0;
                    exc_irq <= take_irq;
                    exc_level <= irq_level_q;
                    exc_vector <= take_nmi ? 8'd7 : irq_vector_q;
                    if (take_nmi) begin
                        nmi_pending <= 0;
                        nmi_active <= 1;
                    end else begin
                        irq_ack <= 1;
                    end
                    state <= S_EXC1;
                end else if (sleeping || load_hold) begin
                end else if (sync_exception) begin
                    in_exception <= 1;
                    exc_retire <= 1;
                    exc_irq <= 0;
                    if (misaligned) begin
                        exc_vector <= 8'd6;
                        exc_return <= 0;
                    end else if (d_exc == E_PREFIX) begin
                        exc_vector <= 8'd2;
                        exc_return <= 2;
                    end else if (d_exc == E_INT) begin
                        exc_vector <= 8'd12 + {6'b0, ir[1:0]};
                        exc_return <= 1;
                    end else begin
                        exc_vector <= 8'd3;
                        exc_return <= 1;
                        idir[15:0] <= ir;
                    end
                    state <= S_EXC1;
                end else begin
                    case (d_cls)
                        C_SIMPLE: begin
                            if (d_flag == FL_ARITH)
                                psr[3:0] <= {sum_carry, sum_overflow, sum[31:0] == 0, sum[31]};
                            if (d_flag == FL_LOGIC) begin
                                psr[N] <= logic_result[31];
                                psr[Z] <= logic_result == 0;
                                psr[V] <= 1'b0;
                            end
                            if (d_form == F_TO_SPECIAL) begin
                                case (rd)
                                    0: psr <= sum[31:0] & PSR_MASK;
                                    1: begin
                                        sp <= {sum[31:2], 2'b0};
                                        sp_initialized <= 1'b1;
                                    end
                                    2: alr <= sum[31:0];
                                    3: ahr <= sum[31:0];
                                    8: ttbr <= {sum[31:10], 10'b0};
                                    default: begin end
                                endcase
                            end
                            if (d_form == F_SP_I)
                                sp <= sum[31:0];
                            if ((d_op == OP_PSRSET || d_op == OP_PSRCLR) && ir[4:0] <= 5'd4)
                                psr[ir[4:0]] <= d_op == OP_PSRSET;
                        end
                        C_HALT: sleeping <= 1;
                        C_MEM: if (!exec_issue) begin
                            mar <= sum[31:0];
                            state <= S_MEM;
                        end
                        C_BIT: begin
                            mar <= sum[31:0];
                            state <= S_BIT1;
                        end
                        C_BRANCH, C_JPR: begin end
                        C_CALL: begin
                            mar <= sum[31:0];
                            sp <= sum[31:0];
                            state <= S_CALL1;
                        end
                        C_RET: begin
                            mar <= sum[31:0];
                            state <= S_RET;
                        end
                        C_STACK: if (!stack_noop) begin
                            mar <= sum[31:0];
                            if (push)
                                sp <= sum[31:0];
                            stack_reg <= stack_first;
                            state <= push ? S_PUSH : S_POP;
                        end
                        C_MUL: begin
                            alr <= sum[31:0];
                            macc <= 0;
                            booth_prev <= 0;
                            count <= 5'd8;
                            state <= S_MUL;
                        end
                        C_SHIFT: begin
                            psr[N] <= shift_result[31];
                            // Reversing the output bits can't change Z.
                            psr[Z] <= funnel[31:0] == 0;
                        end
                        C_RETI: begin
                            mar <= sum[31:0];
                            state <= S_RETI1;
                        end
                        C_BRK: begin
                            mar <= DBBR + 32'd8;
                            state <= S_BRK1;
                        end
                        C_RETD: begin
                            mar <= DBBR + 32'd12;
                            state <= S_RETD1;
                        end
                        default: begin
                            fault <= 1;
                            state <= S_STOP;
                        end
                    endcase
                end
                S_CALL1: begin
                    t <= sum[31:0];
                    state <= S_CALL2;
                end
                S_RET: if (issue) begin
                    sp <= sum[31:0];
                    state <= S_JUMP;
                end
                S_JUMP: if (exc_jump) begin
                    in_exception <= 0;
                    pc <= t_target;
                    delay_pending <= 0;
                    ext_count <= 0;
                    slot <= 0;
                    state <= S_WAITI;
                    if (exc_retire) begin
                        retire_valid <= 1;
                        retire_pc <= pc;
                        retire_insn <= ir;
                    end
                end
                S_PUSH: if (issue && !stack_final) begin
                    mar <= sum[31:0];
                    sp <= sum[31:0];
                    stack_reg <= stack_next;
                end
                S_POP: if (issue) begin
                    mar <= sum[31:0];
                    sp <= sum[31:0];
                    stack_reg <= stack_next;
                    if (stack_final)
                        state <= S_LDWAIT;
                end
                S_BIT1: if (issue) state <= S_BIT2;
                S_BIT2: if (!m_valid && d_op == OP_BTST)
                    psr[Z] <= (t[7:0] & bit_mask) == 0;
                S_MUL: begin
                    count <= count - 5'd1;
                    if (!last_step) begin
                        macc <= {{2{booth_sum2[34]}}, booth_sum2[34:2]};
                        alr <= {booth_sum2[1:0], booth_sum[1:0], alr[31:4]};
                        booth_prev <= alr[3];
                    end else if (!half_multiply) begin
                        ahr <= booth_sum[31:0];
                    end
                end
                S_RETI1: if (issue) begin
                    mar <= sum[31:0];
                    state <= S_RETI2;
                end
                S_RETI2: if (issue) state <= S_RETI3;
                S_RETI3: if (!m_valid) begin
                    sp <= sum[31:0];
                    nmi_active <= 0;
                end
                S_BRK1: if (issue) begin
                    mar <= DBBR + 32'd12;
                    state <= S_BRK2;
                end
                S_BRK2: if (issue) begin
                    mar <= DBBR;
                    state <= S_BRK3;
                end
                S_BRK3: if (issue) begin
                    debug_mode <= 1;
                    state <= S_JUMP;
                end
                S_RETD1: if (issue) begin
                    mar <= DBBR + 32'd8;
                    state <= S_RETD2;
                end
                S_RETD2: if (issue) begin
                    debug_mode <= 0;
                    state <= S_JUMP;
                end
                S_EXC1: begin
                    t <= sum[31:0];
                    state <= S_EXC2;
                end
                S_EXC2: begin
                    mar <= sum[31:0];
                    state <= S_EXC3;
                end
                S_EXC3: if (issue) begin
                    mar <= sum[31:0];
                    state <= S_EXC4;
                end
                S_EXC4: if (issue) begin
                    sp <= sum[31:0];
                    psr[IE] <= 1'b0;
                    if (exc_irq)
                        psr[11:8] <= exc_level;
                    mar <= {ttbr[31:10], exc_vector, 2'b0};
                    state <= S_EXC5;
                end
                S_EXC5: if (issue) state <= S_JUMP;
                S_RESET: begin
                    in_exception <= 1;
                    exc_retire <= 0;
                    mar <= {ttbr[31:10], 10'b0};
                    state <= S_EXC5;
                end
                default: begin end
            endcase

            if (fin) begin
                retire_valid <= 1;
                retire_pc <= pc;
                retire_insn <= ir;
                pc <= pc_new;
                if (fin_delay) begin
                    delay_target <= fin_next;
                    delay_direct <= state == S_EXEC && d_cls == C_BRANCH && direct;
                    delay_seq <= fin_seq || early;
                    delay_switched <= early;
                end
                if (keep_delay)
                    delay_seq <= 0;
                delay_pending <= keep_delay || (!delay_pending && fin_delay);
                slot <= d_delayed_transfer;
                if (d_op == OP_EXT) begin
                    ext_count <= ext_count + 2'd1;
                    ext_bits <= {ext_count == 0 ? 13'b0 : ext_bits[12:0], ir[12:0]};
                end else begin
                    ext_count <= 0;
                end
                state <= consume ? S_EXEC : S_WAITI;
            end
            if (consume)
                ir <= n_insn;

            // Branch target buffer
            st_valid <= issue && req_write;
            st_addr <= d_addr[31:2];
            for (tbi = 0; tbi < TB_SIZE; tbi = tbi + 1)
                if (st_valid && st_addr == tb_addr[tbi])
                    tb_valid[tbi] <= 0;
            if (st_cap)
                tb_cap <= 0;
            if (fetch_flush || (switch_stream && !(switch_now && tb_eligible))) begin
                tb_valid <= 0;
                tb_cap <= 0;
            end else if (tb_use) begin
                tb_cap <= 0;
                tb_victim <= tb_after_hit;
            end else if (switch_stream && direct_pc[1]) begin
                tb_cap <= 0;
            end else if (switch_stream) begin
                tb_cap <= 1;
                tb_slot <= tb_victim;
                tb_victim <= tb_after_victim;
                tb_valid[tb_victim] <= 0;
                tb_addr[tb_victim] <= direct_pc[31:2];
            end else if (tb_cap && fetch_ok && !st_cap) begin
                tb_cap <= 0;
                tb_valid[tb_slot] <= 1;
                tb_data[tb_slot] <= i_rdata;
            end

            // Fetch unit
            if (fetch_flush) begin
                fetch_on <= 0;
                fa_valid <= 0;
                q_count <= 0;
            end else if (tb_use) begin
                fetch_on <= 1;
                q0 <= tb_hit_data;
                q_count <= 1;
                fa_valid <= 1;
                fpc <= {direct_pc[31:2], 2'b10};
            end else if (switch_stream) begin
                fetch_on <= 1;
                fa_valid <= switch_now;
                fpc <= stream_pc;
                q_count <= 0;
            end else begin
                fa_valid <= i_req && !fetch_failed;
                if (fetch_ok)
                    fpc <= fpc + 32'd2;
                // Pop q0 on consume, and append a response behind what
                // remains.
                if (consume) begin
                    q0 <= q_count == 1 ? i_rdata : q1;
                    q1 <= q_count == 2 ? i_rdata : q2;
                    if (q_count == 3)
                        q2 <= i_rdata;
                    q_count <= q_count - 2'd1 + {1'b0, fetch_ok};
                end else if (fetch_ok) begin
                    if (q_count == 0)
                        q0 <= i_rdata;
                    if (q_count == 1)
                        q1 <= i_rdata;
                    if (q_count == 2)
                        q2 <= i_rdata;
                    q_count <= q_count + 2'd1;
                end
            end
        end
    end

`ifdef VERILATOR
    // The state for the board model's profile. S_WAITI is split by fetch
    // activity: 0 requests a redirect target, 1 holds a failed response,
    // 30 repeats a failed request, 31 holds a request in flight. S_EXEC
    // held by load_hold is 18 for a multi-step instruction, 19 for the
    // pending write, 14 for a load to an operand and 20 for one that has
    // been in flight for two clocks or more. 21 is a sleep.
    reg refetch;
    reg [3:0] load_age;
    always @(posedge clk)
        if (issue)
            load_age <= 0;
        else if (m_valid && load_age != 15)
            load_age <= load_age + 1'b1;
    always @(posedge clk)
        if (reset || switch_stream || fetch_ok)
            refetch <= 0;
        else if (fetch_failed)
            refetch <= 1;
    wire [4:0] profile_state /* verilator public_flat_rd */ =
        sleeping ? 5'd21 :
        state == S_EXEC && load_hold ? (!one_step ? 5'd18 : !(m_idx == rd || m_idx == rs) ? 5'd19 : load_age >= 2 ? 5'd20 : 5'd14) :
        state != S_WAITI ? state : fetch_failed ? 5'd1 : fa_valid ? 5'd31 : refetch ? 5'd30 : 5'd0;
    // The step classes of profile_step in c33_core.sv that apply here,
    // for the board stall profiles: 11 asleep, 10 waiting for an
    // instruction, 0 any other step.
    wire [3:0] profile_step /* verilator public_flat_rd */ =
        sleeping ? 4'd11 : state == S_WAITI ? 4'd10 : 4'd0;
    // Fetch stream switches by kind: 1 a taken conditional branch, 2 an
    // unconditional direct one, 3 one through a register, 4 a call or
    // return from a later step, 5 an exception; bit 3 a delayed one.
    wire [3:0] profile_redirect /* verilator public_flat_rd */ =
        !switch_stream ? 4'd0 :
        {fin_delay && !exc_jump,
         exc_jump ? 3'd5 : state != S_EXEC ? 3'd4 : !(d_cls == C_BRANCH && direct) ? 3'd3 :
         ir[12:9] >= 4 && ir[12:9] <= 13 ? 3'd1 : 3'd2};
    // The data address, to divide memory steps by region.
    wire [31:0] profile_addr /* verilator public_flat_rd */ = mar;
    // Memory instructions entering execute: bit 2 one enters, bit 1 it is
    // relative to SP, bit 0 it stores.
    wire [2:0] profile_mem /* verilator public_flat_rd */ =
        {exec_go && d_cls == C_MEM, d_sprel, d_store};
    // An ext prefix in its execute step.
    wire profile_ext /* verilator public_flat_rd */ = exec_go && d_op == OP_EXT;

    // The register file's current contents for the full-system simulator.
    reg [31:0] gpr [0:15] /* verilator public_flat_rd */;
    always @(posedge clk) begin
        if (w2_en)
            gpr[w2_idx] <= m_data;
        if (w1_en)
            gpr[w1_idx] <= w1_data;
    end
`endif
endmodule

// Sixteen registers in two block RAMs, one per read port, written together.
// Reads are synchronous: an index registered on a clock edge selects the
// data for the following cycle, and a write on that edge isn't seen until
// the next one.
module c33_mc_regfile (
    input  wire        clk,
    input  wire        we,
    input  wire [3:0]  w_idx, a_idx, b_idx,
    input  wire [31:0] w_data,
    output reg  [31:0] a_data, b_data
);
    reg [31:0] bank_a [0:15], bank_b [0:15];
    integer i;
    initial begin
        a_data = 0;
        b_data = 0;
        for (i = 0; i < 16; i = i + 1) begin
            bank_a[i] = 0;
            bank_b[i] = 0;
        end
    end
    always @(posedge clk) begin
        if (we) begin
            bank_a[w_idx] <= w_data;
            bank_b[w_idx] <= w_data;
        end
        a_data <= bank_a[a_idx];
        b_data <= bank_b[b_idx];
    end
endmodule
