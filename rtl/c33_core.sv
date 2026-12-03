// Multicycle implementation of the Epson C33 PE integer core.
module c33_core #(
    parameter [31:0] RESET_TTBR = 32'h00c0_0000
) (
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

    typedef enum logic [2:0] {
        RESET_VECTOR, BOUNDARY, FETCH, EXECUTE, MEMORY, SLEEP, STOP, SHIFT
    } state_t;
    typedef enum logic [4:0] {
        LOAD_STORE, STACK, CALL_PUSH, RETURN_LOAD, RETI_PC, RETI_PSR,
        BIT_READ, BIT_WRITE, VECTOR_READ, SAVE_PC, SAVE_PSR,
        DEBUG_SAVE_PC, DEBUG_SAVE_R0, DEBUG_VECTOR, DEBUG_LOAD_R0, DEBUG_LOAD_PC
    } continuation_t;

    state_t state;
    continuation_t continuation;

    // The full-system simulator observes architectural state and supplies the
    // stack left by its model of the mask-ROM handoff.
    reg [31:0] gpr [0:15] /* verilator public_flat_rd */;
    reg [31:0] pc /* verilator public_flat_rd */;
    reg [31:0] psr /* verilator public_flat_rd */;
    reg [31:0] sp /* verilator public_flat_rw */;
    reg [31:0] alr /* verilator public_flat_rd */;
    reg [31:0] ahr /* verilator public_flat_rd */;
    reg [31:0] ttbr /* verilator public_flat_rd */;
    reg [31:0] idir /* verilator public_flat_rd */;
    reg [15:0] insn;
    reg [25:0] ext_bits;
    reg [1:0] ext_count /* verilator public_flat_rd */;
    reg delay_pending /* verilator public_flat_rd */;
    reg [31:0] delay_target /* verilator public_flat_rd */;
    reg sp_initialized /* verilator public_flat_rw */;
    reg debug_mode /* verilator public_flat_rd */;
    reg nmi_active /* verilator public_flat_rd */;
    reg nmi_previous, nmi_pending;

    reg [31:0] request_addr, request_data;
    reg [1:0] request_size;
    reg request_write;
    reg [3:0] stack_reg, stack_end;
    reg [31:0] return_pc, handler_pc;
    reg exception_instruction, exception_irq;
    wire nmi_arrived = nmi && !nmi_previous && sp_initialized && !nmi_active && !debug_mode;
    reg [3:0] exception_level;

    assign mem_valid = !reset && (state == RESET_VECTOR || state == FETCH || state == MEMORY);
    assign mem_fetch = state == FETCH;
    assign mem_write = state == MEMORY && request_write;
    assign mem_addr = state == RESET_VECTOR ? ttbr : state == FETCH ? pc : request_addr;
    assign mem_size = state == FETCH ? HALF : state == RESET_VECTOR ? WORD : request_size;
    assign mem_wdata = request_data;

    `include "c33_decode.svh"

    function automatic [31:0] aligned_pc(input [31:0] address);
        aligned_pc = {address[31:1], 1'b0};
    endfunction

    function automatic [31:0] reverse_bits(input [31:0] value);
        integer bit_index;
        for (bit_index = 0; bit_index < 32; bit_index = bit_index + 1)
            reverse_bits[bit_index] = value[31-bit_index];
    endfunction

    function automatic [31:0] extend_load(
        input [31:0] value, input [1:0] size, input sign_extend
    );
        case (size)
            BYTE: extend_load = {{24{sign_extend && value[7]}}, value[7:0]};
            HALF: extend_load = {{16{sign_extend && value[15]}}, value[15:0]};
            default: extend_load = value;
        endcase
    endfunction

    wire [31:0] next_pc = pc + 32'd2;
    wire [3:0] rd = insn[3:0], rs = insn[7:4];
    wire special_stack = op == OP_PUSHS || op == OP_POPS;
    wire push = op == OP_PUSH || op == OP_PUSHN || op == OP_PUSHS;
    wire [3:0] stack_first = push || op == OP_POP ? rd : special_stack ? 4'd2 : 4'd0;
    wire [3:0] stack_last = push && op != OP_PUSH ? (special_stack ? 4'd2 : 4'd0) : rd;
    wire [3:0] stack_next = push ? stack_reg - 4'd1 : stack_reg + 4'd1;
    wire [3:0] source_register = push ? (state == EXECUTE ? stack_first : stack_next) : rs;
    wire [31:0] rd_value = gpr[rd], rs_value = gpr[source_register];
    wire [31:0] ext_offset = ext_count == 0 ? 32'b0 : {6'b0, ext_bits};

    // With one prefix, ext_bits[12:0] is the entire prefix.
    wire [31:0] imm6_unsigned = {ext_offset[25:0], insn[9:4]};
    reg [31:0] imm6_signed, branch_offset;
    always @* begin
        case (ext_count)
            0: imm6_signed = {{26{insn[9]}}, insn[9:4]};
            1: imm6_signed = {{13{ext_bits[12]}}, ext_bits[12:0], insn[9:4]};
            default: imm6_signed = imm6_unsigned;
        endcase
        case (ext_count)
            0: branch_offset = {{23{insn[7]}}, insn[7:0], 1'b0};
            1: branch_offset = {{10{ext_bits[12]}}, ext_bits[12:0], insn[7:0], 1'b0};
            // Long branches discard the low three bits of the first prefix.
            default: branch_offset = {ext_bits[25:16], ext_bits[12:0], insn[7:0], 1'b0};
        endcase
    end

    wire load_signed = op == OP_LD_B || op == OP_LD_H;
    wire [1:0] access_size = op == OP_LD_W ? WORD :
                            op == OP_LD_H || op == OP_LD_UH ? HALF : BYTE;
    wire postincrement = form == F_R_LRBP || form == F_LRBP_R;
    wire store = form == F_LRB_R || form == F_LRBP_R || form == F_LSPPIB_R;
    wire sp_relative = form == F_R_LSPPIB || form == F_LSPPIB_R;
    wire [31:0] access_bytes = 32'd1 << access_size;
    wire [31:0] stack_offset = ext_count == 0 ? imm6_unsigned << access_size : imm6_unsigned;
    wire [31:0] data_base = sp_relative ? sp : rs_value;
    wire [31:0] data_offset = sp_relative ? stack_offset : postincrement ? 32'b0 : ext_offset;
    wire [31:0] data_addr = data_base + data_offset;
    wire misaligned = access_size != BYTE && data_addr[0] ||
                      access_size == WORD && data_addr[1];

    wire arithmetic_unsigned_imm = op == OP_ADD || op == OP_SUB;
    wire extended_register = form == F_R_R && ext_count != 0 &&
                             op != OP_ADC && op != OP_SBC && op != OP_NOT;
    wire [31:0] alu_lhs = extended_register ? rs_value : rd_value;
    wire [31:0] alu_rhs = form == F_R_I ?
                         (arithmetic_unsigned_imm ? imm6_unsigned : imm6_signed) :
                         extended_register ? ext_offset : rs_value;
    wire subtract = op == OP_SUB || op == OP_SBC || op == OP_CMP;
    wire carry_in = (op == OP_ADC || op == OP_SBC) && psr[C];
    // Subtraction reuses the carry chain and reports a borrow in PSR.C.
    wire [31:0] arithmetic_rhs = alu_rhs ^ {32{subtract}};
    wire [32:0] arithmetic_result = {1'b0, alu_lhs} + {1'b0, arithmetic_rhs} +
                                    {32'b0, carry_in ^ subtract};
    wire arithmetic_carry = arithmetic_result[32] ^ subtract;
    wire overflow = (alu_lhs[31] ^ alu_rhs[31] ^ !subtract) &&
                    (alu_lhs[31] ^ arithmetic_result[31]);

    wire shift_left = op == OP_SLL || op == OP_SLA || op == OP_RL;
    // Latch the operands before the barrel shifter so register selection
    // and the shift don't have to settle in the same cycle.
    reg [31:0] shift_operand;
    reg [4:0] shift_count;
    wire [31:0] shift_value = shift_left ? reverse_bits(shift_operand) : shift_operand;
    wire [31:0] shift_fill = op == OP_RL || op == OP_RR ? shift_value :
                              {32{op == OP_SRA && shift_operand[31]}};
    wire [31:0] shifted = 32'({shift_fill, shift_value} >> shift_count);
    wire [31:0] shift_result = shift_left ? reverse_bits(shifted) : shifted;
    reg [31:0] logic_result;
    always @* begin
        case (op)
            OP_AND: logic_result = alu_lhs & alu_rhs;
            OP_OR:  logic_result = alu_lhs | alu_rhs;
            OP_XOR: logic_result = alu_lhs ^ alu_rhs;
            OP_NOT: logic_result = ~alu_rhs;
            default: logic_result = 0;
        endcase
    end

    wire half_multiply = op == OP_MLT_H || op == OP_MLTU_H;
    wire signed_multiply = op == OP_MLT_H || op == OP_MLT_W;
    wire signed_half = signed_multiply && half_multiply;
    wire signed_word = signed_multiply && !half_multiply;
    wire signed [32:0] multiply_lhs = half_multiply ?
        {{17{signed_half && rd_value[15]}}, rd_value[15:0]} :
        {signed_word && rd_value[31], rd_value};
    wire signed [32:0] multiply_rhs = half_multiply ?
        {{17{signed_half && rs_value[15]}}, rs_value[15:0]} :
        {signed_word && rs_value[31], rs_value};
    wire [63:0] product = multiply_lhs * multiply_rhs;

    // All control-transfer encodings that have a delayed variant use bit 8.
    wire delayed = insn[8];
    wire relative_register_branch = op == OP_JPR || op == OP_JPR_D;
    wire [31:0] branch_base = form != F_R || relative_register_branch ? pc : 32'b0;
    wire [31:0] branch_delta = form == F_R || relative_register_branch ? aligned_pc(rd_value) : branch_offset;
    wire [31:0] branch_target = branch_base + branch_delta;
    reg condition_met;
    always @* begin
        case (op)
            OP_JREQ, OP_JREQ_D:   condition_met = psr[Z];
            OP_JRNE, OP_JRNE_D:   condition_met = !psr[Z];
            OP_JRGT, OP_JRGT_D:   condition_met = !psr[Z] && psr[N] == psr[V];
            OP_JRGE, OP_JRGE_D:   condition_met = psr[N] == psr[V];
            OP_JRLT, OP_JRLT_D:   condition_met = psr[N] != psr[V];
            OP_JRLE, OP_JRLE_D:   condition_met = psr[Z] || psr[N] != psr[V];
            OP_JRUGT, OP_JRUGT_D: condition_met = !psr[C] && !psr[Z];
            OP_JRUGE, OP_JRUGE_D: condition_met = !psr[C];
            OP_JRULT, OP_JRULT_D: condition_met = psr[C];
            OP_JRULE, OP_JRULE_D: condition_met = psr[C] || psr[Z];
            default:             condition_met = 1'b1;
        endcase
    end

    wire [7:0] bit_mask = 8'b1 << insn[2:0];
    reg [7:0] bit_result;
    always @* begin
        case (op)
            OP_BSET: bit_result = mem_rdata[7:0] | bit_mask;
            OP_BCLR: bit_result = mem_rdata[7:0] & ~bit_mask;
            default: bit_result = mem_rdata[7:0] ^ bit_mask;
        endcase
    end

    task automatic memory_request(
        input continuation_t resume,
        input [31:0] address,
        input [1:0] size,
        input write_enable,
        input [31:0] data
    );
        begin
            continuation <= resume;
            request_addr <= address;
            request_size <= size;
            request_write <= write_enable;
            request_data <= data;
            state <= MEMORY;
        end
    endtask

    task automatic stack_request(input [3:0] index);
        begin
            stack_reg <= index;
            memory_request(STACK, push ? sp - 32'd4 : sp, WORD, push,
                special_stack ? (index == 4'd2 ? alr : ahr) : rs_value);
        end
    endtask

    // A postincrementing load can also update its base register via a
    // second write. The remaining destinations share a single write mux.
    reg gpr_write;
    reg [3:0] gpr_write_addr;
    reg [31:0] gpr_write_data;
    task automatic write_gpr(input [3:0] index, input [31:0] value);
        begin
            gpr_write = 1'b1;
            gpr_write_addr = index;
            gpr_write_data = value;
        end
    endtask

    task automatic retire_word;
        begin
            retire_valid <= 1'b1;
            retire_pc <= pc;
            retire_insn <= insn;
            state <= BOUNDARY;
        end
    endtask

    task automatic finish(input [31:0] target, input use_delay_slot);
        begin
            pc <= delay_pending ? delay_target : use_delay_slot ? next_pc : target;
            delay_target <= target;
            delay_pending <= !delay_pending && use_delay_slot;
            ext_count <= 0;
            retire_word();
        end
    endtask

    task automatic enter_exception(
        input [7:0] vector,
        input [31:0] saved_pc,
        input synchronous,
        input maskable
    );
        begin
            return_pc <= saved_pc;
            exception_instruction <= synchronous;
            exception_irq <= maskable;
            exception_level <= irq_level;
            ext_count <= 0;
            delay_pending <= 1'b0;
            memory_request(VECTOR_READ, ttbr + {22'b0, vector, 2'b0}, WORD, 1'b0, 0);
        end
    endtask

    integer i;
    always @(posedge clk) begin
        gpr_write = 1'b0;
        gpr_write_addr = 0;
        gpr_write_data = 0;
        if (reset) begin
            state <= RESET_VECTOR;
            pc <= 0;
            psr <= 0;
            sp <= 0;
            alr <= 0;
            ahr <= 0;
            ttbr <= {RESET_TTBR[31:10], 10'b0};
            idir <= 32'h0600_0000;
            for (i = 0; i < 16; i = i + 1)
                gpr[i] <= 0;
            insn <= 0;
            ext_bits <= 0;
            ext_count <= 0;
            delay_pending <= 1'b0;
            delay_target <= 0;
            sp_initialized <= 1'b0;
            nmi_previous <= 1'b0;
            nmi_pending <= 1'b0;
            nmi_active <= 1'b0;
            debug_mode <= 1'b0;
            sleeping <= 1'b0;
            fault <= 1'b0;
            irq_ack <= 1'b0;
            retire_valid <= 1'b0;
            retire_pc <= 0;
            retire_insn <= 0;
            continuation <= LOAD_STORE;
            request_addr <= 0;
            request_size <= WORD;
            request_write <= 1'b0;
            request_data <= 0;
            stack_reg <= 0;
            stack_end <= 0;
            return_pc <= 0;
            handler_pc <= 0;
            exception_instruction <= 1'b0;
            exception_irq <= 1'b0;
            exception_level <= 0;
        end else begin
            retire_valid <= 1'b0;
            irq_ack <= 1'b0;
            nmi_previous <= nmi;
            if (nmi_arrived)
                nmi_pending <= 1'b1;

            case (state)
                RESET_VECTOR: if (mem_ready) begin
                    pc <= aligned_pc(mem_rdata);
                    state <= BOUNDARY;
                end
                BOUNDARY: begin
                    if (debug_mode || delay_pending || ext_count != 0) begin
                        state <= FETCH;
                    end else if (nmi_pending || nmi_arrived) begin
                        nmi_pending <= 1'b0;
                        nmi_active <= 1'b1;
                        enter_exception(8'd7, pc, 1'b0, 1'b0);
                    end else if (irq_valid && psr[IE] && irq_level > psr[11:8]) begin
                        irq_ack <= 1'b1;
                        enter_exception(irq_vector, pc, 1'b0, 1'b1);
                    end else begin
                        state <= FETCH;
                    end
                end
                FETCH: if (mem_ready) begin
                    insn <= mem_rdata[15:0];
                    state <= EXECUTE;
                end
                SLEEP: if (wake || irq_valid || nmi_pending) begin
                    sleeping <= 1'b0;
                    state <= BOUNDARY;
                end
                STOP: begin end

                EXECUTE: case (op)
                    OP_EXT: begin
                        if (ext_count == 2) begin
                            enter_exception(8'd2, pc - 32'd4, 1'b1, 1'b0);
                        end else begin
                            ext_count <= ext_count + 2'd1;
                            ext_bits <= {ext_count == 0 ? 13'b0 : ext_bits[12:0], insn[12:0]};
                            pc <= next_pc;
                            retire_word();
                        end
                    end
                    OP_NOP: finish(next_pc, 1'b0);
                    OP_HALT, OP_SLP: begin
                        finish(next_pc, 1'b0);
                        sleeping <= 1'b1;
                        state <= SLEEP;
                    end

                    OP_LD_B, OP_LD_UB, OP_LD_H, OP_LD_UH, OP_LD_W: begin
                        case (form)
                            F_R_I: begin
                                write_gpr(rd, imm6_signed);
                                finish(next_pc, 1'b0);
                            end
                            F_R_R: begin
                                write_gpr(rd, extend_load(rs_value, access_size, load_signed));
                                finish(next_pc, 1'b0);
                            end
                            F_TO_SPECIAL: begin
                                case (rd)
                                    0: psr <= rs_value & PSR_MASK;
                                    1: begin
                                        sp <= {rs_value[31:2], 2'b0};
                                        sp_initialized <= 1'b1;
                                    end
                                    2: alr <= rs_value;
                                    3: ahr <= rs_value;
                                    8: ttbr <= {rs_value[31:10], 10'b0};
                                    default: begin end
                                endcase
                                finish(next_pc, 1'b0);
                            end
                            F_FROM_SPECIAL: begin
                                if (rs == 4'd15 && !delay_pending) begin
                                    fault <= 1'b1;
                                    state <= STOP;
                                end else begin
                                    case (rs)
                                        0: write_gpr(rd, psr);
                                        1: write_gpr(rd, sp);
                                        2: write_gpr(rd, alr);
                                        3: write_gpr(rd, ahr);
                                        8: write_gpr(rd, ttbr);
                                        10: write_gpr(rd, idir);
                                        11: write_gpr(rd, DBBR);
                                        15: write_gpr(rd, next_pc);
                                        default: begin end
                                    endcase
                                    finish(next_pc, 1'b0);
                                end
                            end
                            default: begin
                                if (misaligned)
                                    enter_exception(8'd6, pc, 1'b1, 1'b0);
                                else
                                    memory_request(LOAD_STORE, data_addr, access_size, store, rd_value);
                            end
                        endcase
                    end

                    OP_ADD, OP_SUB, OP_ADC, OP_SBC, OP_CMP: begin
                        if (form == F_SP_I) begin
                            if (op == OP_ADD)
                                sp <= sp + {20'b0, insn[9:0], 2'b0};
                            else
                                sp <= sp - {20'b0, insn[9:0], 2'b0};
                        end else begin
                            if (op != OP_CMP)
                                write_gpr(rd, arithmetic_result[31:0]);
                            psr[3:0] <= {arithmetic_carry, overflow,
                                        arithmetic_result[31:0] == 0, arithmetic_result[31]};
                        end
                        finish(next_pc, 1'b0);
                    end
                    OP_AND, OP_OR, OP_XOR, OP_NOT: begin
                        write_gpr(rd, logic_result);
                        psr[N] <= logic_result[31];
                        psr[Z] <= logic_result == 0;
                        psr[V] <= 1'b0;
                        finish(next_pc, 1'b0);
                    end
                    OP_SLL, OP_SLA, OP_SRL, OP_SRA, OP_RL, OP_RR: begin
                        shift_operand <= rd_value;
                        shift_count <= form == F_R_R ? rs_value[4:0] : insn[8:4];
                        state <= SHIFT;
                    end
                    OP_MLT_W, OP_MLTU_W, OP_MLT_H, OP_MLTU_H: begin
                        alr <= product[31:0];
                        if (!half_multiply)
                            ahr <= product[63:32];
                        finish(next_pc, 1'b0);
                    end
                    OP_SWAP, OP_SWAPH: begin
                        write_gpr(rd, op == OP_SWAP ?
                            {rs_value[7:0], rs_value[15:8], rs_value[23:16], rs_value[31:24]} :
                            {rs_value[23:16], rs_value[31:24], rs_value[7:0], rs_value[15:8]});
                        finish(next_pc, 1'b0);
                    end

                    OP_JP, OP_JP_D, OP_JPR, OP_JPR_D,
                    OP_JREQ, OP_JREQ_D, OP_JRNE, OP_JRNE_D, OP_JRGT, OP_JRGT_D,
                    OP_JRGE, OP_JRGE_D, OP_JRLT, OP_JRLT_D, OP_JRLE, OP_JRLE_D,
                    OP_JRUGT, OP_JRUGT_D, OP_JRUGE, OP_JRUGE_D,
                    OP_JRULT, OP_JRULT_D, OP_JRULE, OP_JRULE_D:
                        finish(condition_met ? branch_target : delayed ? pc + 32'd4 : next_pc, delayed);
                    OP_CALL, OP_CALL_D:
                        memory_request(CALL_PUSH, sp - 32'd4, WORD, 1'b1, delayed ? pc + 32'd4 : next_pc);
                    OP_RET, OP_RET_D:
                        memory_request(RETURN_LOAD, sp, WORD, 1'b0, 0);
                    OP_PUSH, OP_POP, OP_PUSHN, OP_POPN, OP_PUSHS, OP_POPS: begin
                        if (special_stack && rd != 4'd2 && rd != 4'd3) begin
                            finish(next_pc, 1'b0);
                        end else begin
                            stack_end <= stack_last;
                            stack_request(stack_first);
                        end
                    end

                    OP_BTST, OP_BSET, OP_BCLR, OP_BNOT:
                        memory_request(BIT_READ, rs_value + ext_offset, BYTE, 1'b0, 0);
                    OP_PSRSET, OP_PSRCLR: begin
                        if (insn[4:0] <= 5'd4)
                            psr[insn[4:0]] <= op == OP_PSRSET;
                        finish(next_pc, 1'b0);
                    end
                    OP_INT: enter_exception(8'd12 + {6'b0, insn[1:0]}, next_pc, 1'b1, 1'b0);
                    OP_RETI: memory_request(RETI_PC, sp + 32'd4, WORD, 1'b0, 0);
                    OP_BRK: memory_request(DEBUG_SAVE_PC, DBBR + 32'd8, WORD, 1'b1, next_pc);
                    OP_RETD: memory_request(DEBUG_LOAD_R0, DBBR + 32'd12, WORD, 1'b0, 0);
                    OP_INVALID: begin
                        idir[15:0] <= insn;
                        enter_exception(8'd3, next_pc, 1'b1, 1'b0);
                    end
                    default: begin
                        // The PE decodes coprocessor instructions. This core has no coprocessor port.
                        fault <= 1'b1;
                        state <= STOP;
                    end
                endcase

                SHIFT: begin
                    write_gpr(rd, shift_result);
                    psr[N] <= shift_result[31];
                    psr[Z] <= shift_result == 0;
                    finish(next_pc, 1'b0);
                end

                MEMORY: if (mem_ready) begin
                    case (continuation)
                        LOAD_STORE: begin
                            if (postincrement)
                                gpr[rs] <= data_addr + access_bytes;
                            if (!store && !(postincrement && rd == rs))
                                write_gpr(rd, extend_load(mem_rdata, access_size, load_signed));
                            finish(next_pc, 1'b0);
                        end
                        STACK: begin
                            if (push)
                                sp <= sp - 32'd4;
                            else begin
                                sp <= sp + 32'd4;
                                if (!special_stack)
                                    write_gpr(stack_reg, mem_rdata);
                                else if (stack_reg == 4'd2)
                                    alr <= mem_rdata;
                                else
                                    ahr <= mem_rdata;
                            end
                            if (stack_reg == stack_end)
                                finish(next_pc, 1'b0);
                            else begin
                                stack_reg <= stack_next;
                                request_addr <= push ? request_addr - 32'd4 : request_addr + 32'd4;
                                request_data <= special_stack ?
                                    (stack_next == 4'd2 ? alr : ahr) : rs_value;
                            end
                        end
                        CALL_PUSH: begin
                            sp <= sp - 32'd4;
                            finish(branch_target, delayed);
                        end
                        RETURN_LOAD: begin
                            sp <= sp + 32'd4;
                            finish(aligned_pc(mem_rdata), delayed);
                        end
                        RETI_PC: begin
                            handler_pc <= aligned_pc(mem_rdata);
                            memory_request(RETI_PSR, sp, WORD, 1'b0, 0);
                        end
                        RETI_PSR: begin
                            psr <= mem_rdata & PSR_MASK;
                            sp <= sp + 32'd8;
                            nmi_active <= 1'b0;
                            finish(handler_pc, 1'b0);
                        end
                        BIT_READ: begin
                            if (op == OP_BTST) begin
                                psr[Z] <= (mem_rdata[7:0] & bit_mask) == 0;
                                finish(next_pc, 1'b0);
                            end else begin
                                memory_request(BIT_WRITE, request_addr, BYTE, 1'b1, {24'b0, bit_result});
                            end
                        end
                        BIT_WRITE: finish(next_pc, 1'b0);
                        VECTOR_READ: begin
                            handler_pc <= aligned_pc(mem_rdata);
                            memory_request(SAVE_PC, sp - 32'd4, WORD, 1'b1, return_pc);
                        end
                        SAVE_PC: memory_request(SAVE_PSR, sp - 32'd8, WORD, 1'b1, psr);
                        SAVE_PSR: begin
                            sp <= sp - 32'd8;
                            psr[IE] <= 1'b0;
                            if (exception_irq)
                                psr[11:8] <= exception_level;
                            pc <= handler_pc;
                            state <= BOUNDARY;
                            if (exception_instruction)
                                retire_word();
                        end
                        DEBUG_SAVE_PC:
                            memory_request(DEBUG_SAVE_R0, DBBR + 32'd12, WORD, 1'b1, gpr[0]);
                        DEBUG_SAVE_R0: memory_request(DEBUG_VECTOR, DBBR, WORD, 1'b0, 0);
                        DEBUG_VECTOR: begin
                            debug_mode <= 1'b1;
                            finish(aligned_pc(mem_rdata), 1'b0);
                        end
                        DEBUG_LOAD_R0: begin
                            write_gpr(4'b0, mem_rdata);
                            memory_request(DEBUG_LOAD_PC, DBBR + 32'd8, WORD, 1'b0, 0);
                        end
                        DEBUG_LOAD_PC: begin
                            debug_mode <= 1'b0;
                            finish(aligned_pc(mem_rdata), 1'b0);
                        end
                        default: begin
                            fault <= 1'b1;
                            state <= STOP;
                        end
                    endcase
                end
                default: state <= STOP;
            endcase
            if (gpr_write)
                gpr[gpr_write_addr] <= gpr_write_data;
        end
    end
endmodule
