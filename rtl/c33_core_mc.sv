// Multi-cycle implementation of the Epson C33 PE integer core, for FPGAs
// with little logic. It has the ports, parameters, architectural state and
// retirement trace of the pipelined c33_core.sv, and the module name too, so
// a build lists one file or the other.
//
// One instruction runs at a time: a fetch, then one or more execute steps.
// One 32-bit adder computes arithmetic results, addresses, branch targets,
// exception return addresses and multiplier partial sums. The register file
// is two block RAMs with registered read addresses. Multiplies add one
// multiplier bit a clock (33 clocks), and shifts move one or eight bits a
// clock.
module c33_core #(
    parameter [31:0] RESET_TTBR = 32'h00c0_0000,
    // Accepted for compatibility with the pipelined core. Shifts and
    // multiplies always iterate here, and fetch reads one halfword.
    parameter SHIFT_REGISTERED = 0,
    parameter WIDE_FETCH = 0,
    parameter ITERATIVE_MULTIPLY = 0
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
    output wire        d_write,
    output wire [31:0] d_addr,
    output wire [1:0]  d_size,
    output wire [31:0] d_wdata,
    input  wire        d_busy,
    input  wire        d_ready,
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
    output reg  [15:0] retire_insn
);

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

    localparam [4:0] S_FETCH = 0, S_IWAIT = 1, S_EXEC = 2, S_MEM = 3, S_LDWAIT = 4,
                     S_CALL1 = 5, S_CALL2 = 6, S_RET = 7, S_JUMP = 8, S_PUSH = 9, S_POP = 10,
                     S_BIT1 = 11, S_BIT2 = 12, S_MUL = 13, S_SHIFT = 14, S_RETI1 = 15,
                     S_RETI2 = 16, S_RETI3 = 17, S_BRK1 = 18, S_BRK2 = 19, S_BRK3 = 20,
                     S_RETD1 = 21, S_RETD2 = 22, S_EXC1 = 23, S_EXC2 = 24, S_EXC3 = 25,
                     S_EXC4 = 26, S_EXC5 = 27, S_RESET = 28, S_STOP = 29;
    // Destinations of load data.
    localparam [2:0] M_NONE = 0, M_GPR = 1, M_ALR = 2, M_AHR = 3, M_T = 4, M_PSR = 5;
    // Adder operands.
    localparam [2:0] L_A = 0, L_B = 1, L_SP = 2, L_PC = 3, L_MAR = 4, L_ZERO = 5;
    localparam [1:0] RS_B = 0, RS_A = 1, RS_IMM = 2;
    localparam [1:0] I_K = 0, I_DECODE = 1, I_BRANCH = 2;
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

    reg [4:0] state /* verilator public_flat_rd */;
    reg [15:0] ir;
    // MAR addresses every data transfer. The multiplier accumulates the
    // product's upper word in it.
    reg [31:0] mar;
    // T holds jump targets, loaded bytes, exception return addresses and
    // the value being shifted.
    reg [31:0] t;
    reg [4:0] count;
    reg [3:0] stack_reg;
    reg in_exception, exc_retire, exc_irq;
    reg [1:0] exc_return;
    reg [7:0] exc_vector;
    reg [3:0] exc_level;

    // ------------------------------------------------------------------
    // Decode, as in c33_core.sv, from the instruction register.
    // ------------------------------------------------------------------
    wire [15:0] d_insn = ir;
    wire [1:0] d_ext_count = ext_count;
    wire [25:0] d_ext_bits = ext_bits;
    wire d_slot = slot;
    wire [OP_BITS-1:0] d_op;
    wire [FORM_BITS-1:0] d_form;
    assign {d_op, d_form} = decode_instruction(d_insn);

    wire [31:0] d_ext_offset = d_ext_count == 0 ? 32'b0 : {6'b0, d_ext_bits};
    wire [31:0] d_imm6_unsigned = {d_ext_offset[25:0], d_insn[9:4]};
    reg [31:0] d_imm6_signed, d_branch_offset;
    always @* begin
        case (d_ext_count)
            0: d_imm6_signed = {{26{d_insn[9]}}, d_insn[9:4]};
            1: d_imm6_signed = {{13{d_ext_bits[12]}}, d_ext_bits[12:0], d_insn[9:4]};
            default: d_imm6_signed = d_imm6_unsigned;
        endcase
        case (d_ext_count)
            0: d_branch_offset = {{23{d_insn[7]}}, d_insn[7:0], 1'b0};
            1: d_branch_offset = {{10{d_ext_bits[12]}}, d_ext_bits[12:0], d_insn[7:0], 1'b0};
            default: d_branch_offset = {d_ext_bits[25:16], d_ext_bits[12:0], d_insn[7:0], 1'b0};
        endcase
    end

    wire d_direct = d_insn[15:13] == 3'b000 && d_insn[12:11] != 2'b00;
    wire d_delayed = d_insn[8];
    wire d_delayed_transfer = (d_direct && d_delayed) || d_op == OP_JPR_D || d_op == OP_RET_D ||
                              ((d_op == OP_JP_D || d_op == OP_CALL_D) && d_form == F_R);

    reg [3:0] d_cls;
    reg [2:0] d_res;
    reg [1:0] d_flag, d_logic, d_width, d_exc;
    reg d_wr1, d_rhs_imm, d_lhs_b, d_sub, d_carry, d_store, d_postinc, d_sprel, d_signed;
    reg [31:0] d_imm;
    wire d_extended_register = d_form == F_R_R && d_ext_count != 0;
    always @* begin
        d_cls = C_SIMPLE;
        d_res = R_ARITH;
        d_flag = FL_NONE;
        d_logic = 0;
        d_exc = 0;
        d_wr1 = 0;
        d_rhs_imm = 0;
        d_lhs_b = 0;
        d_sub = 0;
        d_carry = 0;
        d_store = 0;
        d_postinc = 0;
        d_sprel = 0;
        d_signed = d_op == OP_LD_B || d_op == OP_LD_H;
        d_width = d_op == OP_LD_W ? WORD : d_op == OP_LD_H || d_op == OP_LD_UH ? HALF : BYTE;
        d_imm = d_ext_offset;
        case (d_op)
            OP_NOP: begin end
            OP_EXT: if (d_ext_count == 2) begin
                d_cls = C_EXC;
                d_exc = E_PREFIX;
            end
            OP_HALT, OP_SLP: d_cls = C_HALT;
            OP_LD_B, OP_LD_UB, OP_LD_H, OP_LD_UH, OP_LD_W: begin
                case (d_form)
                    F_R_I: begin
                        d_res = R_IMM;
                        d_wr1 = 1;
                        d_imm = d_imm6_signed;
                    end
                    F_R_R: begin
                        d_res = R_EXTEND;
                        d_wr1 = 1;
                    end
                    F_TO_SPECIAL: begin end
                    F_FROM_SPECIAL: begin
                        d_res = R_SPECIAL;
                        case (d_insn[7:4])
                            0, 1, 2, 3, 8, 10, 11: d_wr1 = 1;
                            // The silicon returns a stale PC outside a delay slot.
                            15: if (d_slot) d_wr1 = 1; else d_cls = C_FAULT;
                            default: begin end
                        endcase
                    end
                    default: begin
                        d_cls = C_MEM;
                        d_store = d_form == F_LRB_R || d_form == F_LRBP_R || d_form == F_LSPPIB_R;
                        d_postinc = d_form == F_R_LRBP || d_form == F_LRBP_R;
                        d_sprel = d_form == F_R_LSPPIB || d_form == F_LSPPIB_R;
                        if (d_sprel)
                            d_imm = d_ext_count == 0 ? d_imm6_unsigned << d_width : d_imm6_unsigned;
                        else if (d_postinc)
                            d_imm = 0;
                    end
                endcase
            end
            OP_ADD, OP_SUB, OP_ADC, OP_SBC, OP_CMP: begin
                if (d_form == F_SP_I) begin
                    d_imm = {20'b0, d_insn[9:0], 2'b0};
                end else begin
                    d_wr1 = d_op != OP_CMP;
                    d_flag = FL_ARITH;
                    d_sub = d_op == OP_SUB || d_op == OP_SBC || d_op == OP_CMP;
                    d_carry = d_op == OP_ADC || d_op == OP_SBC;
                    if (d_form == F_R_I) begin
                        d_rhs_imm = 1;
                        d_imm = d_op == OP_CMP ? d_imm6_signed : d_imm6_unsigned;
                    end else if (d_extended_register && !d_carry) begin
                        d_rhs_imm = 1;
                        d_lhs_b = 1;
                    end
                end
            end
            OP_AND, OP_OR, OP_XOR, OP_NOT: begin
                d_res = R_LOGIC;
                d_wr1 = 1;
                d_flag = FL_LOGIC;
                d_logic = d_op == OP_AND ? 2'd0 : d_op == OP_OR ? 2'd1 : d_op == OP_XOR ? 2'd2 : 2'd3;
                if (d_form == F_R_I) begin
                    d_rhs_imm = 1;
                    d_imm = d_imm6_signed;
                end else if (d_extended_register && d_op != OP_NOT) begin
                    d_rhs_imm = 1;
                    d_lhs_b = 1;
                end
            end
            OP_SLL, OP_SLA, OP_SRL, OP_SRA, OP_RL, OP_RR: d_cls = C_SHIFT;
            OP_MLT_W, OP_MLTU_W, OP_MLT_H, OP_MLTU_H: d_cls = C_MUL;
            OP_SWAP, OP_SWAPH: begin
                d_res = R_SWAP;
                d_wr1 = 1;
            end
            OP_JP, OP_JP_D,
            OP_JREQ, OP_JREQ_D, OP_JRNE, OP_JRNE_D, OP_JRGT, OP_JRGT_D,
            OP_JRGE, OP_JRGE_D, OP_JRLT, OP_JRLT_D, OP_JRLE, OP_JRLE_D,
            OP_JRUGT, OP_JRUGT_D, OP_JRUGE, OP_JRUGE_D,
            OP_JRULT, OP_JRULT_D, OP_JRULE, OP_JRULE_D: d_cls = C_BRANCH;
            OP_JPR, OP_JPR_D: d_cls = C_JPR;
            OP_CALL, OP_CALL_D: d_cls = C_CALL;
            OP_RET, OP_RET_D: d_cls = C_RET;
            OP_PUSH, OP_POP, OP_PUSHN, OP_POPN, OP_PUSHS, OP_POPS: d_cls = C_STACK;
            OP_BTST, OP_BSET, OP_BCLR, OP_BNOT: d_cls = C_BIT;
            OP_PSRSET, OP_PSRCLR: begin end
            OP_INT: begin
                d_cls = C_EXC;
                d_exc = E_INT;
            end
            OP_RETI: d_cls = C_RETI;
            OP_BRK: d_cls = C_BRK;
            OP_RETD: d_cls = C_RETD;
            OP_INVALID: begin
                d_cls = C_EXC;
                d_exc = E_INVALID;
            end
            // The PE decodes coprocessor instructions. This core has no coprocessor port.
            default: d_cls = C_FAULT;
        endcase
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
    wire [31:0] a_value, b_value;
    reg w1_en;
    reg [3:0] w1_idx;
    reg [31:0] w1_data;
    c33_mc_regfile regfile (
        .clk(clk), .we(w1_en), .w_idx(w1_idx), .w_data(w1_data),
        .a_idx(a_idx), .b_idx(b_idx), .a_data(a_value), .b_data(b_value)
    );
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
    wire load_gpr = m_done && m_dest == M_GPR;

    // c33_test.sv watches these. Every register write, load data included,
    // goes through the w1 port before the instruction retires.
    wire w2_en = 1'b0;
    wire [3:0] w2_idx = 4'd0;
    wire [31:0] m_data = 32'd0;
    wire [2:0] req_dest = M_NONE;
    wire [3:0] req_idx = 4'd0;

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
            I_BRANCH: imm = d_branch_offset;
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
    // One multiply step: the upper word shifted right with the sum's sign.
    wire [31:0] mul_high = {signed_multiply ? lhs[31] ^ rhs_add[31] ^ sum[32] : sum[32], sum[31:1]};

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
    wire fill = d_op == OP_SRA && t[31];
    wire shift_eight = count[4:3] != 0;
    wire [31:0] shift_step =
        shift_left ? (shift_eight ? {t[23:0], rotate ? t[31:24] : 8'b0} : {t[30:0], rotate && t[31]}) :
                     (shift_eight ? {rotate ? t[7:0] : {8{fill}}, t[31:8]} : {rotate ? t[0] : fill, t[31:1]});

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
    wire boundary = state == S_FETCH && !sleeping && !debug_mode && !slot && ext_count == 0;
    wire take_nmi = boundary && (nmi_pending || nmi_arrived);
    // The request is compared with the interrupt level one cycle ahead.
    // irq_hold covers the cycle after a write to PSR, when that comparison
    // used the old level.
    reg irq_above, irq_hold;
    reg [7:0] irq_vector_q;
    reg [3:0] irq_level_q;
    wire take_irq = boundary && !take_nmi && irq_above && !irq_hold && psr[IE];
    wire misaligned = d_cls == C_MEM && ((d_width != BYTE && sum[0]) || (d_width == WORD && sum[1]));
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
            S_IWAIT: begin
                a_idx = i_rdata[3:0];
                b_idx = i_rdata[7:4];
            end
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
                end
                C_BRANCH: begin
                    if (!branch_taken) begin
                        l_sel = L_PC;
                        kval = d_delayed ? 4'd4 : 4'd2;
                    end else if (direct) begin
                        l_sel = L_PC;
                        imm_sel = I_BRANCH;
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
                C_SHIFT: l_sel = L_A;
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
                    imm_sel = I_BRANCH;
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
            S_MUL: begin
                l_sel = count == 5'd31 ? L_ZERO : L_MAR;
                if (alr[0]) begin
                    r_sel = RS_A;
                    // The multiplier's sign bit weighs -2^31.
                    sub = count == 0 && signed_multiply;
                end
            end
            S_SHIFT: w_sel = W_T;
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
    end

    assign d_req = !reset && req;
    assign d_write = req_write;
    assign d_addr = mar;
    assign d_size = req_size;
    assign d_wdata = wdata;
    wire issue = req && can_issue;

    assign i_addr = pc;
    assign i_req = !reset && ((state == S_FETCH && !sleeping && !take_nmi && !take_irq) ||
                              (state == S_IWAIT && !i_ready));

    // Register file writes: load data, results, base updates.
    wire [31:0] extended = load_gpr ? extend_load(d_rdata, m_size, m_signed) :
                                      extend_load(b_value, d_width, d_signed);
    always @* begin
        w1_en = 0;
        w1_idx = rd;
        if (load_gpr) begin
            w1_en = 1;
            w1_idx = m_idx;
            w1_data = extended;
        end else begin
            case (w_sel)
                W_EXT: w1_data = extended;
                W_SPECIAL: w1_data = special_value;
                W_SWAP: w1_data = d_op == OP_SWAP ?
                    {b_value[7:0], b_value[15:8], b_value[23:16], b_value[31:24]} :
                    {b_value[23:16], b_value[31:24], b_value[7:0], b_value[15:8]};
                W_T: w1_data = t;
                default: w1_data = alu_out;
            endcase
            case (state)
                S_EXEC: w1_en = d_cls == C_SIMPLE && d_wr1;
                S_MEM: if (issue && d_postinc) begin
                    w1_en = 1;
                    w1_idx = rs;
                end
                S_SHIFT: w1_en = count == 0;
                default: begin end
            endcase
        end
    end

    // ------------------------------------------------------------------
    // State
    // ------------------------------------------------------------------
    task automatic finish(input [31:0] next_pc, input use_delay_slot);
        begin
            retire_valid <= 1;
            retire_pc <= pc;
            retire_insn <= ir;
            pc <= delay_pending ? delay_target : use_delay_slot ? pc_plus : next_pc;
            if (use_delay_slot)
                delay_target <= next_pc;
            delay_pending <= !delay_pending && use_delay_slot;
            slot <= d_delayed_transfer;
            if (d_op == OP_EXT) begin
                ext_count <= ext_count + 2'd1;
                ext_bits <= {ext_count == 0 ? 13'b0 : ext_bits[12:0], ir[12:0]};
            end else begin
                ext_count <= 0;
            end
            state <= S_FETCH;
        end
    endtask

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
            ext_count <= 0;
            ext_bits <= 0;
            slot <= 0;
            state <= S_RESET;
            ir <= 0;
            mar <= 0;
            t <= 0;
            count <= 0;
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
            irq_hold <= (state == S_EXEC && d_cls == C_SIMPLE && d_form == F_TO_SPECIAL) ||
                        (m_done && m_dest == M_PSR) || (state == S_EXC4 && issue);
            nmi_previous <= nmi;
            if (nmi_arrived)
                nmi_pending <= 1;
            if (sleeping && (wake || irq_valid || nmi_pending))
                sleeping <= 0;

            // Memory stage
            if (issue) begin
                m_valid <= 1;
                m_dest <= rq_dest;
                m_idx <= rq_idx;
                m_size <= req_size;
                m_signed <= req_signed;
            end else if (advance) begin
                m_valid <= 0;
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
                S_FETCH: if (take_nmi || take_irq) begin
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
                end else if (!sleeping) begin
                    state <= S_IWAIT;
                end
                S_IWAIT: if (i_ready) begin
                    ir <= i_rdata;
                    state <= S_EXEC;
                end
                S_EXEC: if (sync_exception) begin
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
                            finish(pc_plus, 1'b0);
                        end
                        C_HALT: begin
                            sleeping <= 1;
                            finish(pc_plus, 1'b0);
                        end
                        C_MEM: begin
                            mar <= sum[31:0];
                            state <= S_MEM;
                        end
                        C_BIT: begin
                            mar <= sum[31:0];
                            state <= S_BIT1;
                        end
                        C_BRANCH, C_JPR: finish(target, d_delayed);
                        C_CALL: begin
                            mar <= sum[31:0];
                            sp <= sum[31:0];
                            state <= S_CALL1;
                        end
                        C_RET: begin
                            mar <= sum[31:0];
                            state <= S_RET;
                        end
                        C_STACK: if (stack_noop) begin
                            finish(pc_plus, 1'b0);
                        end else begin
                            mar <= sum[31:0];
                            if (push)
                                sp <= sum[31:0];
                            stack_reg <= stack_first;
                            state <= push ? S_PUSH : S_POP;
                        end
                        C_MUL: begin
                            alr <= sum[31:0];
                            count <= 5'd31;
                            state <= S_MUL;
                        end
                        C_SHIFT: begin
                            t <= sum[31:0];
                            count <= d_form == F_R_R ? b_value[4:0] : ir[8:4];
                            state <= S_SHIFT;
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
                S_MEM: if (issue) begin
                    if (rq_dest == M_GPR)
                        state <= S_LDWAIT;
                    else
                        finish(pc_plus, 1'b0);
                end
                S_LDWAIT: if (advance) finish(pc_plus, 1'b0);
                S_CALL1: begin
                    t <= sum[31:0];
                    state <= S_CALL2;
                end
                S_CALL2: if (issue) finish(target, d_delayed);
                S_RET: if (issue) begin
                    sp <= sum[31:0];
                    state <= S_JUMP;
                end
                S_JUMP: if (!m_valid) begin
                    if (in_exception) begin
                        in_exception <= 0;
                        pc <= {t[31:1], 1'b0};
                        delay_pending <= 0;
                        ext_count <= 0;
                        slot <= 0;
                        state <= S_FETCH;
                        if (exc_retire) begin
                            retire_valid <= 1;
                            retire_pc <= pc;
                            retire_insn <= ir;
                        end
                    end else begin
                        finish({t[31:1], 1'b0}, d_delayed);
                    end
                end
                S_PUSH: if (issue) begin
                    if (stack_final) begin
                        finish(pc_plus, 1'b0);
                    end else begin
                        mar <= sum[31:0];
                        sp <= sum[31:0];
                        stack_reg <= stack_next;
                    end
                end
                S_POP: if (issue) begin
                    mar <= sum[31:0];
                    sp <= sum[31:0];
                    stack_reg <= stack_next;
                    if (stack_final)
                        state <= S_LDWAIT;
                end
                S_BIT1: if (issue) state <= S_BIT2;
                S_BIT2: if (!m_valid) begin
                    if (d_op == OP_BTST) begin
                        psr[Z] <= (t[7:0] & bit_mask) == 0;
                        finish(pc_plus, 1'b0);
                    end else if (issue) begin
                        finish(pc_plus, 1'b0);
                    end
                end
                S_MUL: begin
                    mar <= mul_high;
                    alr <= {sum[0], alr[31:1]};
                    count <= count - 5'd1;
                    if (count == 0) begin
                        if (!half_multiply)
                            ahr <= mul_high;
                        finish(pc_plus, 1'b0);
                    end
                end
                S_SHIFT: if (count == 0) begin
                    psr[N] <= t[31];
                    psr[Z] <= t == 0;
                    finish(pc_plus, 1'b0);
                end else begin
                    t <= shift_step;
                    count <= count - (shift_eight ? 5'd8 : 5'd1);
                end
                S_RETI1: if (issue) begin
                    mar <= sum[31:0];
                    state <= S_RETI2;
                end
                S_RETI2: if (issue) state <= S_RETI3;
                S_RETI3: if (!m_valid) begin
                    sp <= sum[31:0];
                    nmi_active <= 0;
                    finish({t[31:1], 1'b0}, 1'b0);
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
        end
    end

`ifdef VERILATOR
    // The register file's current contents for the full-system simulator.
    reg [31:0] gpr [0:15] /* verilator public_flat_rd */;
    always @(posedge clk)
        if (w1_en)
            gpr[w1_idx] <= w1_data;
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
