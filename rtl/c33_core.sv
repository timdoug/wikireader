// Pipelined implementation of the Epson C33 PE integer core.
//
// Fetch fills a three-entry queue. Decode reads the queue head, the prefix
// state and the register file. Execute commits every architectural change
// except a load result, which the memory stage writes one cycle later.
// Instructions with several bus transfers stay in execute and issue one
// transfer per step.
module c33_core #(
    parameter [31:0] RESET_TTBR = 32'h00c0_0000,
    // A secondary CPU can start at a different word of the reset page.
    parameter [31:0] RESET_VECTOR = {RESET_TTBR[31:10], 10'b0},
    parameter [15:0] CPU_ID = 0,
    // Register the barrel shifter output and write it in a second cycle.
    parameter SHIFT_REGISTERED = 0,
    parameter WIDE_FETCH = 0,
    // Learn branch directions from the PC and recent outcomes.
    parameter BRANCH_HISTORY = 0,
    // Request the predicted target one cycle ahead of decode.
    parameter EARLY_TARGET = 0,
    // Pair conditional branches with their compare, and overlap a
    // dependent compare with a load on the extended core.
    parameter PAIR_COMPARE = 0,
    // Pair a direct branch or call with its immediate prefix.
    parameter PAIR_BRANCH = 0,
    // Consume a register move with an ALU operation on its result.
    parameter PAIR_MOVE = 0,
    // Issue a second independent integer operation.
    parameter DUAL_ALU = 0,
    // Retire an array multiply directly into the accumulators.
    parameter FAST_MULTIPLY = 0,
    // A wide memory port can reuse the last unaligned source line.
    parameter CHAIN_COPY = 0,
    // 0 leaves the extended personality out, whatever the extended input.
    // Synthesis cannot drop it on a constant input alone: the input is
    // held in a register loaded at reset.
    parameter EXTENDED = 1,
    // The vector registers and instructions of MMU.md 8.12.
    parameter VECTOR = 0,
    // Physical 256 MiB regions of RAM. In extended mode a halfword or
    // word can have any address there, and a read or write inside a
    // line is one request at that address. A read across the end of a
    // line needs the bytes up to that end only.
    // These regions also support line transfers (d_size = 3).
    // A line read saves 16 bytes starting at the addressed line. If
    // unaligned, a second line read marked d_copy supplies the tail.
    // In a chain, d_copy requests a merge with the preceding line.
    // Its address selects either the next tail or the previous head.
    // A line write uses the saved bytes for d_copy and repeats d_wdata
    // otherwise. Other regions receive ordinary word or byte accesses.
    parameter [15:0] LINE_STORE_BANKS = 0,
    // Issue sc.d to those regions as one store of eight bytes: d_wide
    // is high and d_upper holds the high word. A machine with one CPU
    // can store the two words separately.
    parameter DOUBLE_STORE = 0
) (
    input  wire        clk,
    input  wire        reset,

    // Instruction port. The memory registers i_addr on a clock edge with
    // i_req high. In the following cycle i_ready reports whether i_rdata
    // holds that halfword.
    output wire        i_req,
    output wire [31:0] i_addr,
    input  wire        i_ready,
    input  wire [15:0] i_rdata,
    input  wire [15:0] i_upper,  // upper half of the same aligned word

    // Data port. A request is accepted on a clock edge with d_req high and
    // d_busy low while the previous request is absent or completing. The
    // response arrives with d_ready in a later cycle. Read data is
    // right-justified. d_early marks a cycle before d_ready in which
    // d_rdata already holds a read's data in its low bytes; this core
    // ignores it.
    output wire        d_req,
    output wire        d_write, d_copy,
    output wire [31:0] d_addr,
    output wire [1:0]  d_size,
    output wire [31:0] d_wdata,
    output wire        d_wide,
    output wire [31:0] d_upper,
    // d_vector marks the accesses of vector instructions, all of size 3.
    // Of a store, d_line_out holds the bytes and d_lanes the bytes to
    // write. d_line_in is the line of the
    // last read of size 3, from the clock after d_ready.
    output wire        d_vector,
    output wire [127:0] d_line_out,
    output wire [15:0] d_lanes,
    input  wire [127:0] d_line_in,
    input  wire        d_busy,
    input  wire        d_ready,
    input  wire        d_early,
    // A store accepted by the shared port. The line is physical so
    // aliases and page-table walks participate in the same order.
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
    output reg         retire_pair /* verilator public_flat_rd */,  // the instruction at retire_pc - 2 retired too
    output reg  [12:0] retire_prefix, // low 13 bits of the preceding instruction
    output reg  [15:0] retire_insn,

    // The extended personality of kv260/MMU.md, selected by `extended` at
    // reset and connected to c33_mmu. With extended, i_fault and d_fault
    // low, d_xlat_ok and mem_idle high and the causes and d_paddr zero,
    // the core is a PE. Input defaults are left out for Quartus.
    input  wire        extended,
    input  wire        i_fault,               // with i_ready: the fetch faulted
    input  wire [3:0]  i_cause,
    output wire        i_user,
    output wire [3:0]  i_hint,
    output wire [5:0]  d_hint,                // data micro-TLB slot hint
    output wire        d_soon,                // decode holds an instruction that starts with a store
    output wire [1:0]  d_access,              // 0 fetch, 1 load, 2 store, 3 read-modify-write
    output wire        d_user,
    output wire        d_probe,               // translate and check without an access
    output wire        d_phys,
    input  wire        d_fault,
    input  wire [3:0]  d_cause,
    input  wire        d_xlat_ok,
    input  wire [31:0] d_paddr,        // translation when !d_phys
    input  wire        mem_idle,              // earlier stores have reached the L2
    output wire        xlat_on,
    output wire [31:0] ptbr_value,
    output wire        tlb_flush,
    output wire        walk_abort,
    output wire        fault_clear,
    output wire        fetch_restart,
    output reg         double_fault,
    output reg  [31:0] df_pc,
    output reg  [31:0] df_psr,
    output reg  [31:0] df_address,
    output reg  [7:0]  df_vector,
    output reg  [1:0]  df_stage
);

    localparam [1:0] BYTE = 0, HALF = 1, WORD = 2;
    localparam [31:0] PSR_MASK = 32'h0000_0f1f, DBBR = 32'h0006_0000;
    localparam integer N = 0, Z = 1, V = 2, C = 3, IE = 4, U = 12, VE = 13;
    localparam [1:0] ACC_FETCH = 0, ACC_LOAD = 1, ACC_STORE = 2, ACC_RMW = 3;
    localparam [3:0] CAUSE_PRIVILEGED = 8, CAUSE_VECTOR = 10;

    `include "c33_decode.svh"

    localparam [3:0] C_SIMPLE = 0, C_MEM = 1, C_BRANCH = 2, C_JPR = 3, C_CALL = 4, C_RET = 5,
                     C_STACK = 6, C_BIT = 7, C_DSP = 8, C_SHIFT = 9, C_RETI = 10, C_BRK = 11,
                     C_RETD = 12, C_HALT = 13, C_EXC = 14, C_FAULT = 15;
    localparam [2:0] R_ARITH = 0, R_LOGIC = 1, R_IMM = 2, R_EXTEND = 3, R_SPECIAL = 4, R_SWAP = 5,
                     R_VECTOR = 6, R_DSP = 7;
    localparam [1:0] FL_NONE = 0, FL_ARITH = 1, FL_LOGIC = 2;
    localparam [1:0] E_INVALID = 1, E_PREFIX = 2, E_INT = 3;
    // X_EXCP1, X_EXCP2 and X_EXCPH check an extended-mode exception frame
    // and handler before the frame is written (MMU.md 4.1).
    // The steps from X_EXCP1 on belong to the extended personality. The
    // step register holds five bits and is compared through a sixth bit
    // that is always zero. The reachable values of a register are not
    // derived in synthesis, so the extended steps of a PE build are
    // numbered with the sixth bit set. The comparisons and case arms of
    // those steps are then constant and the logic behind them is left out.
    localparam [5:0] XS_PE = EXTENDED != 0 ? 6'd0 : 6'd32;
    localparam [5:0] X_RUN = 0, X_STACK = 1, X_JUMP = 2, X_BIT = 3, X_MUL = 4, X_SHIFT = 5,
                     X_EXC0 = 6, X_EXC1 = 7, X_EXC2 = 8, X_RETI1 = 9, X_RETI2 = 10, X_BRK1 = 11,
                     X_BRK2 = 12, X_RETD1 = 13, X_RESET = 14, X_STOP = 15, X_WAIT = 16,
                     X_EXCP1 = XS_PE | 6'd17, X_EXCP2 = XS_PE | 6'd18, X_EXCPH = XS_PE | 6'd19,
                     X_FILL = XS_PE | 6'd20, X_COPY_READ = XS_PE | 6'd21,
                     X_COPY_WRITE = XS_PE | 6'd22, X_COPY_TAIL = XS_PE | 6'd23,
                     X_SCALE = XS_PE | 6'd24, X_DSP = XS_PE | 6'd25, X_WAIT_DSP = XS_PE | 6'd26,
                     X_VTAIL = XS_PE | 6'd27, X_VSTORE = XS_PE | 6'd28,
                     X_COMPARE = XS_PE | 6'd29, X_LOW = XS_PE | 6'd30,
                     X_PAIR = XS_PE | 6'd31;
    localparam [2:0] M_NONE = 0, M_GPR = 1, M_ALR = 2, M_AHR = 3, M_PC = 4, M_TMP = 5,
                     M_VECTOR = 6, M_JOIN = 7;
    localparam [1:0] B_SP = 0, B_XB = 1, B_PHYS = 2, B_HANDLER = 3;
    // The second integer lane issues only from a wide fetch on the
    // extended core.
    localparam SECOND_LANE = DUAL_ALU != 0 && EXTENDED != 0 && WIDE_FETCH != 0;

    // Special registers whose access from user mode raises a privilege
    // violation (MMU.md 3.2).
    function automatic sreg_privileged(input [3:0] sreg);
        sreg_privileged = sreg == 4 || sreg == 5 || sreg == 6 || sreg == 7 || sreg == 8 ||
                          sreg == 12 || sreg == 13 || sreg == 14;
    endfunction

    function automatic barrier_encoding(input [15:0] word);
        barrier_encoding = word[15:6] == 10'b0000_0011_00 && (!word[5] || word[3:0] == 0);
    endfunction

    localparam [31:0] PRIVILEGED_PSR = 32'h0000_0f10;
    // An instruction that raises a privilege violation in user mode. source
    // is the register an ld.w %psr,%rs writes; status the current PSR.
    function automatic privileged_insn(
        input [OP_COUNT-1:0] op, input [FORM_COUNT-1:0] form, input [15:0] insn,
        input [31:0] source, input [31:0] status, input tlbi
    );
        unique case (1'b1)
            op[OP_PSRSET], op[OP_PSRCLR]: privileged_insn = insn[4:0] == 5'd4;
            op[OP_RETI], op[OP_RETD], op[OP_BRK], op[OP_HALT], op[OP_SLP]: privileged_insn = 1;
            op[OP_LD_W]: privileged_insn =
                form[F_TO_SPECIAL] ? (insn[3:0] == 0 ? ((source ^ status) & PRIVILEGED_PSR) != 0 :
                                        sreg_privileged(insn[3:0])) :
                form[F_FROM_SPECIAL] && sreg_privileged(insn[7:4]);
            default: privileged_insn = tlbi;
        endcase
    endfunction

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

    // Architectural state. The full-system simulator reads it and supplies
    // the stack left by its model of the mask-ROM handoff.
    // Register both operands of a load-dependent compare or a compare
    // paired with an ordered branch. Supply flags on the next cycle,
    // even when the younger instruction stalls. Check a predicted
    // branch in parallel so the full subtract stays off the fetch path.
    reg late_cmp, late_branch, late_slot;
    reg [31:0] late_a, late_b, late_pc;
    wire [32:0] late_diff = {1'b0, late_a} - {1'b0, late_b};
    wire late_overflow = (late_a[31] ^ late_b[31]) && (late_a[31] ^ late_diff[31]);
    wire late_eq = late_a == late_b;
    wire low_less = late_a[15:0] < late_b[15:0];
    wire high_less = late_a[30:16] < late_b[30:16];
    wire same_high = late_a[30:16] == late_b[30:16];
    reg late_unsigned, miss_equal, miss_less, miss_greater;
    wire fused_less = late_a[31] != late_b[31] ? late_a[31] ^ late_unsigned :
                      same_high ? low_less : high_less;
    // Choose between three precomputed answers after the comparison.
    // Keep opcode and prediction decoding off the recovery path.
    wire late_miss = late_branch && (late_eq ? miss_equal :
                                    fused_less ? miss_less : miss_greater);
    wire [3:0] late_flags = {late_diff[32], late_overflow, late_eq, late_diff[31]};
    reg [31:0] psr_q;
    wire [31:0] psr /* verilator public_flat_rd */ =
        {psr_q[31:4], late_cmp ? late_flags : psr_q[3:0]};
    reg [31:0] sp /* verilator public_flat_rw */;
    // The multiply output register is also a one-cycle bypass.
    // Keep write priority and exception control off the product path.
    reg [63:0] mul_q;
    reg [31:0] alr_q, ahr_q;
    reg mul_low, mul_high;
    wire [31:0] alr /* verilator public_flat_rd */ = mul_low ? mul_q[31:0] : alr_q;
    wire [31:0] ahr /* verilator public_flat_rd */ = mul_high ? mul_q[63:32] : ahr_q;
    reg [31:0] ttbr /* verilator public_flat_rd */;
    reg [31:0] idir /* verilator public_flat_rd */;
    reg sp_initialized /* verilator public_flat_rw */;
    reg debug_mode /* verilator public_flat_rd */;
    reg nmi_active /* verilator public_flat_rd */;
    reg nmi_previous, nmi_pending;
    // Trace state: the address of the next instruction in program order.
    reg [31:0] pc_q, delay_target_q;
    wire [31:0] pc /* verilator public_flat_rd */ = late_miss && !late_slot ? late_pc : pc_q;
    reg delay_pending /* verilator public_flat_rd */;
    wire [31:0] delay_target /* verilator public_flat_rd */ = late_miss ? late_pc : delay_target_q;
    reg [1:0] ext_count /* verilator public_flat_rd */;

    // Extended personality. sp is the bank selected by PSR.U and sp_other
    // the other one.
    reg ext_mode_q;
    wire ext_mode /* verilator public_flat_rd */ = EXTENDED != 0 && ext_mode_q;
    reg [31:0] sp_other /* verilator public_flat_rd */;
    reg [31:0] ptbr /* verilator public_flat_rd */;
    reg [31:0] far /* verilator public_flat_rd */;
    reg [6:0] fsr /* verilator public_flat_rd */;
    reg mmucr /* verilator public_flat_rd */;
    reg [31:0] tp /* verilator public_flat_rd */;
    reg resv_valid /* verilator public_flat_rd */;
    reg [27:0] resv_line;
    wire user = psr[U];
    assign xlat_on = ext_mode && mmucr && !debug_mode;
    assign i_user = user;
    assign ptbr_value = ptbr;
    // A delay slot or a word of an instruction can fault only in user mode
    // or with translation on.
    wire checked = ext_mode && (user || xlat_on);

    // ------------------------------------------------------------------
    // Fetch
    // ------------------------------------------------------------------
    // pc_a is the request in flight and pc_n follows it. A response that
    // isn't ready is requested again on the next cycle, so the lookup
    // result never steers the address in the cycle it arrives.
    reg [31:0] pc_a, pc_n, pc_nn;
    reg a_valid, nn_valid, fe_wait;
    reg a_target;
    reg [31:0] target_next;
    reg [2:0] q_valid;
    reg [31:0] q_pc [0:2];
    // Each queued word carries two predecoded bits, call and return, and
    // in extended mode a fault flag (bit 18) and a fault cause (bits 22-19).
    reg [22:0] q_insn [0:2];
    reg [22:0] q_upper [0:2];
    reg [2:0] q_two;
    reg [2:0] q_branch [0:2];
    // Each fetch carries its global history snapshot and, for
    // each halfword, three counters and the selected direction.
    localparam integer COUNT_BITS = 3;
    localparam integer STATE_BITS = 3 * COUNT_BITS, PRED_BITS = 1 + STATE_BITS;
    localparam integer SNAP_BITS = 10 + 2 * PRED_BITS;
    reg [SNAP_BITS-1:0] q_history [0:2];
    reg [7:0] q_eligible [0:2];
    // Compute static slot privileges before the delay slot
    // can block issue. A user PSR write still compares its actual
    // source with the current status after older loads have retired.
    function automatic [1:0] slot_permissions(input [15:0] word);
        reg [OP_COUNT-1:0] op;
        reg [FORM_COUNT-1:0] form;
        reg tlbi;
        begin
            {op, form} = decode_onehot(word);
            // A delayed transfer can't leave a prefix for its slot.
            tlbi = op[OP_INVALID] && barrier_encoding(word) && word[5:4] != 2'b11;
            slot_permissions = {form[F_TO_SPECIAL] && word[3:0] == 0,
                                privileged_insn(op, form, word, 0, 0, tlbi)};
        end
    endfunction
    reg [1:0] q_privilege [0:2];
    reg q_high_prefix [0:2], q_low_consumer [0:2], q_slot_ok [0:2];
    reg [7:0] q_indices [0:2];
    reg [3:0] q_sources [0:2];
    // A delay slot fetched ahead of a nonsequential target contributes only
    // its first halfword, including when the cache asks us to retry it.
    reg a_single, retry_single;
    reg q0_done, q0_pred;

    wire x_redir, x_redir_keep, take_exc;
    (* max_fanout = 64 *) wire d_advance;
    wire [31:0] x_redir_target;

    // ------------------------------------------------------------------
    // Decode
    // ------------------------------------------------------------------
    reg [1:0] d_ext_count;
    reg [25:0] d_ext_bits;
    reg d_slot;
    wire d_valid = q_valid[0];
    // A memory fault restarts at unit_start. An interrupt before the first
    // prefix saves that prefix's PC. Delay slots always issue one word.
    function automatic ext_consumer(input [15:0] word);
        ext_consumer = (VECTOR != 0 && ext_mode && word[15:12] == 4'hf) || word[15:14] == 2'b01 ||
                       (word[15:13] == 3'b001 && !word[8]);
    endfunction
    wire [15:0] upper = q_upper[0][15:0];
    // Predict an aligned EXT and direct branch as one unit.
    // Calls push the address after the high halfword and its slot.
    wire long_branch = PAIR_BRANCH && ext_mode && WIDE_FETCH && q_two[0] &&
                       q_eligible[0][7] && !d_slot && d_ext_count == 0;
    wire d_aligned = long_branch || (WIDE_FETCH && q_two[0] && !d_slot &&
                     ((q_eligible[0][1] && !d_ext_count[1]) ||
                      (q_eligible[0][0] && d_ext_count == 0)));
    // A prefix at the end of a fetch can consume the first halfword
    // of an already queued pair. Leave its second halfword at the head.
    wire cross_prefix = EXTENDED && WIDE_FETCH && q_high_prefix[0];
    // A branch in the next word can redirect on issue. Keep its
    // upper halfword only for a fall-through or a delay slot.
    wire long_cross = PAIR_BRANCH && ext_mode && cross_prefix && !d_slot && d_ext_count == 0 &&
                      q_two[1] && q_branch[1][2];
    wire d_cross = long_cross || (cross_prefix && !d_slot && !d_ext_count[1] &&
                                  q_two[1] && q_low_consumer[1]);
    wire d_pair = d_aligned || d_cross;
    // Register-indirect (including postincrement) and SP-relative
    // loads and stores preserve flags. A non-delayed conditional
    // branch can read them while the data access runs. A fault
    // cancels both instructions and restarts at the access.
    function automatic mem_op(input [15:0] word);
        mem_op = (word[15:13] == 3'b001 && !word[9]) || word[15:13] == 3'b010;
    endfunction
    wire first_mem = mem_op(q_insn[0][15:0]);
    // Only a test can pair with a delayed branch. Check the slot
    // first so a slot fault sees the test's new flags and result.
    wire d_cond_pair = PAIR_COMPARE && ext_mode && WIDE_FETCH && q_two[0] &&
                       q_eligible[0][2] && !d_slot && d_ext_count == 0 &&
                       (!upper[8] || (q_valid[1] && q_slot_ok[1]));
    // Across fetches the next word includes the checked slot.
    // Among tests, bit 12 distinguishes AND (equality only) from CMP.
    wire d_cond_cross = PAIR_COMPARE && ext_mode && WIDE_FETCH && !q_two[0] && q_two[1] &&
                        q_eligible[0][3] && q_eligible[1][4] && !d_slot && d_ext_count == 0 &&
                        (first_mem ? !q_insn[1][8] : !q_insn[0][12] || q_insn[1][12:11] == 3);
    wire cross_branch = d_cond_cross || long_cross;
    // Only a prefix changes the displacement. Form the target
    // before checking whether the pair can issue.
    wire prefix_head = q_insn[0][15:13] == 3'b110;
    wire [22:0] cross_high = prefix_head ? {{10{q_insn[0][12]}}, q_insn[0][12:0]} :
                                          {23{q_insn[1][7]}};
    wire [31:0] cross_goal = q_pc[1] + {cross_high, q_insn[1][7:0], 1'b0};
    // A plain register move changes only its destination. A following
    // operation that overwrites that same register can read the original
    // source directly. Never combine a delay slot, a prefixed move
    // or a faulting fetch. When the move ends a fetch, consume only
    // the first word of the next pair.
    wire move_ok = PAIR_MOVE && ext_mode && WIDE_FETCH && !d_slot && d_ext_count == 0;
    wire move_same = move_ok && q_two[0] && q_eligible[0][5];
    wire move_cross = move_ok && !q_two[0] && q_two[1] && q_eligible[1][6] &&
                      q_insn[0][15:8] == 8'h2e && q_insn[0][3:0] == q_insn[1][3:0];
    wire d_move = move_same || move_cross;
    // The normal lane still executes the first instruction. The
    // auxiliary lane can do a register or immediate operation in
    // parallel. Both commit together, after any memory checks in the
    // first lane. Only a non-trapping second operation is eligible.
    function automatic second_alu(input [15:0] word);
        second_alu = (word[15:13] == 3'b001 && word[9:8] == 2'b10) ||
                     word[15:13] == 3'b011 ||
                     (word[15:12] == 4'ha && word[9:8] == 2'b01);
    endfunction
    function automatic first_alu(input [15:0] word);
        casez (word[15:8])
            8'b01??????, 8'b001???0?, 8'b001???10,
            8'b1010??01, 8'h92, 8'h9a: first_alu = 1;
            8'h23, 8'h27, 8'h2b, 8'h2f, 8'h33, 8'h37,
            8'b10001?0?, 8'b1001??0?: first_alu = !SHIFT_REGISTERED;
            default: first_alu = 0;
        endcase
    endfunction
    wire [15:0] primary = q_insn[0][15:0];
    wire [15:0] other = q_two[0] ? upper : q_insn[1][15:0];
    wire d_fold = primary[15:13] == 3'b000 && primary[12:11] != 0 &&
                  primary[12:9] != 4'b1110 && primary[8];
    wire writes_base = primary[15:13] == 3'b001 && primary[9:8] == 2'b01;
    // A short immediate shift uses only the destination register.
    // Its count bits don't name a register, even across two fetches.
    wire short_shift = (other[15:4] == 12'h888 || other[15:6] == 10'b1000_1100_00);
    wire other_immediate = other[14] || short_shift;
    wire separate = primary[3:0] != other[3:0] &&
                    (other_immediate || primary[3:0] != other[7:4]) &&
                    (!writes_base || (primary[7:4] != other[3:0] &&
                                      (other_immediate || primary[7:4] != other[7:4])));
    // An indexed address often starts with sll by 1, 2 or 3 and
    // an add. Shift the dependent add inputs locally so neither
    // lane has to wait for the other lane's barrel shifter.
    wire index_add = primary[15:6] == 10'b1000_1100_00 && other[15:8] == 8'h22;
    // A zero extension after a register logical operation
    // preserves its flags. Only the result bytes are forwarded.
    wire logic_byte = primary[15:12] == 4'h3 && primary[9:8] == 2'b10 &&
                      other[15:8] == 8'ha5 && primary[3:0] == other[7:4];
    // Backward memmove follows each line transfer with a subtract
    // from its postincrement register. Read the independent subtrahend
    // in decode and pass the incremented base to Y during the copy.
    wire reverse_step = (primary[15:5] == 11'b1011_1111_101 ||
                         primary[15:5] == 11'b0000_0011_101) &&
                        other[3:0] == primary[7:4] &&
                        ((other[15:8] == 8'h26 && other[7:4] != primary[7:4]) ||
                         other[15:10] == 6'b0110_01);
    wire other_wait;
    wire overlap_compare;
    wire d_second = !overlap_compare && SECOND_LANE && ext_mode && WIDE_FETCH && !d_slot && d_ext_count == 0 &&
                    (q_two[0] || q_two[1]) && (second_alu(other) || short_shift) && !other_wait &&
                    ((first_alu(primary) && (separate || index_add || logic_byte)) || d_fold || reverse_step);
    // An EXT following an ordinary instruction can issue
    // beside it. It doesn't use either lane's registers. The
    // next instruction sees the prefix even if X stalls.
    wire d_trailing = SECOND_LANE && ext_mode && !d_slot &&
                      (q_two[0] || q_two[1]) && first_alu(primary) && other[15:13] == 3'b110;
    wire main_two = d_aligned || d_cond_pair || move_same;
    wire main_next = d_cross || d_cond_cross || move_cross;
    wire take_two = main_two || ((d_second || d_trailing) && q_two[0]);
    wire take_next = main_next || ((d_second || d_trailing) && !q_two[0]);
    wire take_branch = d_cond_pair || d_cond_cross;
    wire take_cmp = take_branch && !first_mem;
    wire take_mem_branch = take_branch && first_mem;
    wire [15:0] d_insn = d_aligned || move_same ? upper :
                         d_cross || move_cross ? q_insn[1][15:0] : q_insn[0][15:0];
    wire [1:0] immediate_count = d_pair ? d_ext_count + 2'd1 : d_ext_count;
    wire [25:0] immediate_bits = d_pair ? {d_ext_count[0] ? d_ext_bits[12:0] : 13'b0,
                                          q_insn[0][12:0]} : d_ext_bits;
    reg x_pair, x_cmp, x_mem_branch;
    reg x_second, x_trailing;
    reg [15:0] y_insn;
    reg [31:0] y_a, y_b, y_pc;
    reg [12:0] x_prefix;
    wire [31:0] d_pc = q_pc[0];
    // Decode directly to one bit per operation and form. Fetch control and
    // immediate selection can use those bits in parallel. Synthesis drops
    // the bits that execute doesn't read from x_op and x_form.
    wire [OP_COUNT-1:0] d_op;
    wire [FORM_COUNT-1:0] d_form;
    assign {d_op, d_form} = decode_onehot(d_insn);

    // The extended instructions sit in encodings the PE leaves undefined
    // (MMU.md sections 5, 7 and 8). A prefix leaves them undefined.
    // The extended opcodes are all invalid in the base ISA and
    // cannot take prefixes. Decode them and the delay-slot checks
    // straight from the queue, in parallel with prefix selection.
    wire [15:0] first = q_insn[0][15:0];
    wire [OP_COUNT-1:0] first_op;
    wire [FORM_COUNT-1:0] first_form;
    assign {first_op, first_form} = decode_onehot(first);
    wire d_xvalid = ext_mode && first_op[OP_INVALID] && d_ext_count == 0;
    wire d_barrier = d_xvalid && barrier_encoding(first);
    wire d_tlbi = d_barrier && first[5:4] != 2'b11;
    // crc32.w uses source r14 or r15, outside the ld.cf encoding.
    wire d_crc = d_xvalid && first[15:5] == 11'b0000_0001_111;
    // clz.w and ctz.w read and replace rd. Bit 4 picks the direction.
    wire d_count = d_xvalid && first[15:5] == 11'b0000_0010_111;
    // fill.w [%r6]+, %rd and fill.w [%r7]+, %rd use the existing
    // postincrement path. The low nibble selects the word to repeat.
    wire d_fill = d_xvalid && first[15:5] == 11'b1011_1111_011;
    // copy.w [%rb]+,%rd uses r10 or r11 as the source.
    wire d_copy_op = d_xvalid && first[15:5] == 11'b1011_1111_101;
    // copyu.w has the same operands and allows an unaligned source.
    wire d_copyu_op = d_xvalid && first[15:5] == 11'b0000_0011_101;
    // mul8x4 scales the bytes of rd by the low byte of r8 or r9.
    // addsat.b reads four bytes from r13 or r15. Both update rd.
    wire d_pixel = d_xvalid && (first[15:5] == 11'b0000_0011_100 ||
                                (first & 16'hffd0) == 16'h03d0);
    // divremu.w reads the dividend from rd and the divisor from r12 or r14.
    wire d_divrem = d_xvalid && (first & 16'hffd0) == 16'h07c0;
    // Binary32 takes its second operand from r6 or r7. The conversions
    // update rd in place. Bit 7 is clear only on these DSP operations.
    wire d_float = d_xvalid && ((first & 16'hfce0) == 16'h0060 ||
                                (first & 16'hffe0) == 16'h0120);
    // The 0xe000 group: binary64, comparisons of both formats and the
    // conversions. A binary64 operand is an even register pair with the
    // low word in the even register. An odd number is undefined.
    reg double_form;
    always @* begin
        case (first[11:8])
            0, 1, 2, 3, 4: double_form = !first[4] && !first[0]; // f*.d rd,rs
            5: double_form = 1;                                  // fcmp.s
            8, 9, 12: double_form = !first[0];                   // itof.d utof.d fcvt.d.s
            10, 11, 13: double_form = !first[4];                 // ftoi.d ftou.d fcvt.s.d
            default: double_form = 0;
        endcase
    end
    wire d_double = d_xvalid && first[15:12] == 4'he && double_form;
    // ll.d and sc.d transfer an even register and the one after it.
    wire d_two = d_xvalid && first[15:9] == 7'b1110_111 && !first[0];
    wire d_ll = (d_xvalid && first[15:8] == 8'haf) || (d_two && !first[8]);
    wire d_sc = (d_xvalid && first[15:8] == 8'h05) || (d_two && first[8]);
    // A vector instruction is one prefix and a halfword from 0xf000 up.
    // Bit 11 selects a load or a store, and bit 10 of those the store.
    function automatic vector_encoding(input [15:0] word, input [12:0] p);
        case (word[11:8])
            0: case (p[12:4])
                0, 1, 2, 4, 5, 6, 8, 9, 10, 12, 13, 14, 16, 17, 18, 20, 21, 22,
                24, 25, 26, 27, 28, 29, 30, 31, 32, 33, 34, 35, 36, 37, 38, 39,
                40, 41, 42, 43, 44, 64, 65, 66, 68, 69, 72, 73, 74: vector_encoding = 1;
                76, 77: vector_encoding = p[3:0] == 0;
                default: vector_encoding = 0;
            endcase
            1: vector_encoding = p[12:8] < 3;
            2: vector_encoding = p[12:5] < 6 && (p[5] || !p[4]);
            3: vector_encoding = p[12:4] < 7 && (p[6:4] > 2 && p[6:4] < 6 ? p[3:2] == 0 : p[3:0] == 0);
            4, 5, 6, 7: vector_encoding = 0;
            11, 15: vector_encoding = word[7:4] == 0;
            default: vector_encoding = 1;
        endcase
    endfunction
    wire d_vec = VECTOR != 0 && ext_mode && d_insn[15:12] == 4'hf && immediate_count == 1 &&
                 vector_encoding(d_insn, immediate_bits[12:0]);
    wire d_vmem = d_vec && d_insn[11];
    wire d_vstack = d_insn[9:8] == 2'b11;
    // Writing PTBR or MMUCR discards the instructions fetched after it, as
    // tlbi and fence do: they end with a jump to the next instruction.
    wire d_serial = d_barrier || (ext_mode && d_op[OP_LD_W] && d_form[F_TO_SPECIAL] &&
                                  (d_insn[3:0] == 4'd4 || d_insn[3:0] == 4'd7));

    wire [31:0] d_ext_offset = immediate_count == 0 ? 32'b0 : {6'b0, immediate_bits};
    // With one prefix, d_ext_bits[12:0] is the entire prefix.
    wire [31:0] d_imm6_unsigned = {d_ext_offset[25:0], d_insn[9:4]};
    // Use the branch halfword's PC for history, displacement and return address.
    wire high_branch = d_cond_pair || long_branch;
    wire [31:0] branch_pc = {d_pc[31:2], d_pc[1] || high_branch, 1'b0};
    reg [31:0] d_imm6_signed, d_branch_offset;
    always @* begin
        case (immediate_count)
            0: d_imm6_signed = {{26{d_insn[9]}}, d_insn[9:4]};
            1: d_imm6_signed = {{13{immediate_bits[12]}}, immediate_bits[12:0], d_insn[9:4]};
            default: d_imm6_signed = d_imm6_unsigned;
        endcase
        case (d_ext_count)
            0: d_branch_offset = {{23{first[7]}}, first[7:0], 1'b0};
            1: d_branch_offset = {{10{d_ext_bits[12]}}, d_ext_bits[12:0], first[7:0], 1'b0};
            // Long branches discard the low three bits of the first prefix.
            default: d_branch_offset = {d_ext_bits[25:16], d_ext_bits[12:0], first[7:0], 1'b0};
        endcase
    end
    // Add both branch targets while decode checks the delay
    // slot and pairing rules. Only the choice needs those tests.
    wire [31:0] high_offset = prefix_head ? {{10{first[12]}}, first[12:0], upper[7:0], 1'b0} :
                                          {{23{upper[7]}}, upper[7:0], 1'b0};
    wire [31:0] high_goal = {d_pc[31:2], 2'b10} + high_offset;
    wire [31:0] low_goal = d_pc + d_branch_offset;
    wire [31:0] d_target = high_branch ? high_goal : low_goal;
    wire d_backward = high_branch ? high_offset[31] : d_branch_offset[31];
`ifdef VERILATOR
    always @(posedge clk) begin
        if (!reset && d_advance &&
            ((high_branch && (d_pc[1] || prefix_head != long_branch || d_ext_count != 0)) ||
             (cross_branch && prefix_head != long_cross)))
            $fatal(1, "invalid early target operands at %08x", d_pc);
    end
`endif

    // PC-relative branches and calls occupy one block of the encoding.
    wire d_direct = q_branch[0][2] || high_branch;
    wire d_unconditional = high_branch ? upper[12:10] == 3'b111 : q_branch[0][1];
    wire d_delayed = high_branch ? upper[8] : cross_branch ? q_insn[1][8] : q_branch[0][0];
    // Use the prediction for the branch itself, even in a pair.
    wire [PRED_BITS-1:0] d_history = branch_pc[1] ? q_history[0][PRED_BITS +: PRED_BITS] :
                                                  q_history[0][0 +: PRED_BITS];
    wire d_cond_taken = d_backward ^ (BRANCH_HISTORY && d_history[STATE_BITS]);
    // A return is predicted from a stack of the return addresses of the
    // calls decode has seen. Execute compares the prediction with the
    // loaded address.
    reg [31:0] ras [0:15];
    reg [3:0] ras_top;
    reg [4:0] ras_count;
    reg [31:0] q0_goal;
    // Compare small groups on the returning memory path. Combine them
    // with the prediction bit in X_JUMP, after the data is registered.
    reg ret_predicted;
    reg [3:0] ret_match;
    wire ret_hit = ret_predicted && &ret_match;
    wire [31:0] return_pc = aligned_pc(d_rdata);
    wire d_ret = q_insn[0][16];
    wire d_call = long_cross ? q_insn[1][17] :
                  long_branch ? q_upper[0][17] : q_insn[0][17];
    wire d_ret_pred = d_ret && ras_count != 0;
    wire [31:0] ras_value = ras[ras_top];
    wire [31:0] d_goal = ({32{d_ret}} & ras_value) |
                         ({32{!d_ret && cross_branch}} & cross_goal) |
                         ({32{!d_ret && !cross_branch && high_branch}} & high_goal) |
                         ({32{!d_ret && !cross_branch && !high_branch}} & low_goal);
    wire cross_taken = cross_branch && (q_branch[1][1] || (cross_high[22] ^ q_history[1][STATE_BITS]));
    wire d_pred_taken = (d_direct && (d_unconditional || d_cond_taken)) || d_ret_pred || cross_taken;
    // These transfers resolve in execute. Without a delay slot the words
    // behind them are never executed, so fetch waits for the target.
    wire d_register_transfer = (d_ret && !d_delayed && !d_ret_pred) || d_serial ||
                               d_op[OP_RETI] || d_op[OP_RETD] || d_op[OP_BRK] || d_op[OP_INT] || d_op[OP_JPR] ||
                               ((d_op[OP_JP] || d_op[OP_CALL]) && d_form[F_R]);
    wire d_delayed_transfer = ((d_direct || cross_branch) && d_delayed) ||
                              d_op[OP_JPR_D] || d_op[OP_RET_D] ||
                              ((d_op[OP_JP_D] || d_op[OP_CALL_D]) && d_form[F_R]);

    reg [3:0] d_cls;
    reg [2:0] d_res;
    reg [1:0] d_flag, d_logic, d_width, d_exc;
    reg d_wr1, d_rhs_imm, d_lhs_b, d_sub, d_carry, d_store, d_postinc, d_sprel, d_signed;
    reg [31:0] d_imm;
    wire d_extended_register = d_form[F_R_R] && immediate_count != 0;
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
        d_signed = d_op[OP_LD_B] || d_op[OP_LD_H];
        d_width = d_op[OP_LD_W] ? WORD : d_op[OP_LD_H] || d_op[OP_LD_UH] ? HALF : BYTE;
        d_imm = d_ext_offset;
        unique case (1'b1)
            d_op[OP_NOP]: begin end
            d_op[OP_EXT]: if (d_ext_count == 2) begin
                d_cls = C_EXC;
                d_exc = E_PREFIX;
            end
            d_op[OP_HALT], d_op[OP_SLP]: d_cls = C_HALT;
            d_op[OP_LD_B], d_op[OP_LD_UB], d_op[OP_LD_H], d_op[OP_LD_UH], d_op[OP_LD_W]: begin
                unique case (1'b1)
                    d_form[F_R_I]: begin
                        d_res = R_IMM;
                        d_wr1 = 1;
                        d_imm = d_imm6_signed;
                    end
                    d_form[F_R_R]: begin
                        d_res = R_EXTEND;
                        d_wr1 = 1;
                    end
                    d_form[F_TO_SPECIAL]: begin end
                    d_form[F_FROM_SPECIAL]: begin
                        d_res = R_SPECIAL;
                        case (d_insn[7:4])
                            0, 1, 2, 3, 8, 10, 11: d_wr1 = 1;
                            4, 5, 6, 7, 9, 12, 13, 14: d_wr1 = ext_mode;
                            // The silicon returns a stale PC outside a delay slot.
                            15: if (d_slot) d_wr1 = 1; else d_cls = C_FAULT;
                            default: begin end
                        endcase
                    end
                    default: begin
                        d_cls = C_MEM;
                        d_store = d_form[F_LRB_R] || d_form[F_LRBP_R] || d_form[F_LSPPIB_R];
                        d_postinc = d_form[F_R_LRBP] || d_form[F_LRBP_R];
                        d_sprel = d_form[F_R_LSPPIB] || d_form[F_LSPPIB_R];
                        if (d_sprel)
                            d_imm = immediate_count == 0 ? d_imm6_unsigned << d_width : d_imm6_unsigned;
                        else if (d_postinc) begin
                            // The ALU writes back base + width. The address
                            // and alignment checks use the original base.
                            d_imm = 32'd1 << d_width;
                            d_lhs_b = 1;
                            d_rhs_imm = 1;
                        end
                    end
                endcase
            end
            d_op[OP_ADD], d_op[OP_SUB], d_op[OP_ADC], d_op[OP_SBC], d_op[OP_CMP]: begin
                if (d_form[F_SP_I]) begin
                    d_sub = d_op[OP_SUB];
                end else begin
                    d_wr1 = !d_op[OP_CMP];
                    d_flag = FL_ARITH;
                    d_sub = d_op[OP_SUB] || d_op[OP_SBC] || d_op[OP_CMP];
                    d_carry = d_op[OP_ADC] || d_op[OP_SBC];
                    if (d_form[F_R_I]) begin
                        d_rhs_imm = 1;
                        d_imm = d_op[OP_CMP] ? d_imm6_signed : d_imm6_unsigned;
                    end else if (d_extended_register && !d_carry) begin
                        d_rhs_imm = 1;
                        d_lhs_b = 1;
                    end
                end
            end
            d_op[OP_AND], d_op[OP_OR], d_op[OP_XOR], d_op[OP_NOT]: begin
                d_res = R_LOGIC;
                d_wr1 = 1;
                d_flag = FL_LOGIC;
                d_logic = d_op[OP_AND] ? 2'd0 : d_op[OP_OR] ? 2'd1 : d_op[OP_XOR] ? 2'd2 : 2'd3;
                if (d_form[F_R_I]) begin
                    d_rhs_imm = 1;
                    d_imm = d_imm6_signed;
                end else if (d_extended_register && !d_op[OP_NOT]) begin
                    d_rhs_imm = 1;
                    d_lhs_b = 1;
                end
            end
            d_op[OP_SLL], d_op[OP_SLA], d_op[OP_SRL], d_op[OP_SRA], d_op[OP_RL], d_op[OP_RR]: d_cls = C_SHIFT;
            d_op[OP_MLT_W], d_op[OP_MLTU_W], d_op[OP_MLT_H], d_op[OP_MLTU_H]: d_cls = C_DSP;
            d_op[OP_SWAP], d_op[OP_SWAPH]: begin
                d_res = R_SWAP;
                d_wr1 = 1;
            end
            d_op[OP_JP], d_op[OP_JP_D],
            d_op[OP_JREQ], d_op[OP_JREQ_D], d_op[OP_JRNE], d_op[OP_JRNE_D], d_op[OP_JRGT], d_op[OP_JRGT_D],
            d_op[OP_JRGE], d_op[OP_JRGE_D], d_op[OP_JRLT], d_op[OP_JRLT_D], d_op[OP_JRLE], d_op[OP_JRLE_D],
            d_op[OP_JRUGT], d_op[OP_JRUGT_D], d_op[OP_JRUGE], d_op[OP_JRUGE_D],
            d_op[OP_JRULT], d_op[OP_JRULT_D], d_op[OP_JRULE], d_op[OP_JRULE_D]: d_cls = C_BRANCH;
            d_op[OP_JPR], d_op[OP_JPR_D]: d_cls = C_JPR;
            d_op[OP_CALL], d_op[OP_CALL_D]: d_cls = C_CALL;
            d_op[OP_RET], d_op[OP_RET_D]: d_cls = C_RET;
            d_op[OP_PUSH], d_op[OP_POP], d_op[OP_PUSHN], d_op[OP_POPN], d_op[OP_PUSHS], d_op[OP_POPS]: d_cls = C_STACK;
            d_op[OP_BTST], d_op[OP_BSET], d_op[OP_BCLR], d_op[OP_BNOT]: d_cls = C_BIT;
            d_op[OP_PSRSET], d_op[OP_PSRCLR]: begin end
            d_op[OP_INT]: begin
                d_cls = C_EXC;
                d_exc = E_INT;
            end
            d_op[OP_RETI]: d_cls = C_RETI;
            d_op[OP_BRK]: d_cls = C_BRK;
            d_op[OP_RETD]: d_cls = C_RETD;
            d_op[OP_INVALID]: begin
                d_cls = C_EXC;
                d_exc = E_INVALID;
            end
            // The PE decodes coprocessor instructions. This core has no coprocessor port.
            default: d_cls = C_FAULT;
        endcase
        if (d_barrier) begin
            d_cls = C_SIMPLE;
            d_exc = 0;
        end
        if (take_cmp)
            d_cls = C_BRANCH;
        if (d_pixel || d_divrem || d_float || d_double || d_crc || d_count) begin
            d_cls = C_DSP;
            d_exc = 0;
            d_res = R_DSP;
        end
        if (d_fill || d_copy_op || d_copyu_op) begin
            d_cls = C_MEM;
            d_exc = 0;
            d_store = d_fill;
            d_width = 2'd3;
            d_postinc = 1;
            d_imm = 32'd16;
            d_lhs_b = 1;
            d_rhs_imm = 1;
        end
        if (d_ll || d_sc) begin
            d_cls = C_MEM;
            d_exc = 0;
            d_store = d_sc;
            d_width = WORD;
            d_signed = 0;
            d_imm = 0;
        end
        if (d_vec) begin
            d_cls = d_insn[11] ? C_MEM : C_SIMPLE;
            d_exc = 0;
            d_res = d_insn[11] ? R_ARITH : R_VECTOR;
        end
        if (d_vmem) begin
            d_store = d_insn[10];
            d_width = WORD;
            d_signed = 0;
            d_sprel = d_vstack;
            d_postinc = !d_vstack && immediate_bits[12];
            d_imm = {{20{d_vstack ? immediate_bits[12] : immediate_bits[11]}}, immediate_bits[11:0]};
            d_lhs_b = 1;
            d_rhs_imm = 1;
        end
    end

    // ------------------------------------------------------------------
    // Execute stage registers
    // ------------------------------------------------------------------
    reg x_issued, x_late, x_from_a, x_from_b;
    // A bad prediction kills a younger instruction before execute.
    // A verified delay slot still executes on either outcome.
    reg check_return;
    wire return_miss = check_return && !(&ret_match);
    wire annul = (late_miss || return_miss) && !late_slot;
    wire x_valid = x_issued && !annul;
    reg [31:0] x_pc, x_a, x_b, x_imm, x_target;
    reg [15:0] x_insn;
    reg [OP_COUNT-1:0] x_op;
    reg [FORM_COUNT-1:0] x_form;
    reg [1:0] x_ext_count;
    reg x_slot, x_pred, x_redir_done;
    reg [3:0] x_cls;
    reg [2:0] x_res;
    reg [1:0] x_flag, x_logic, x_size, x_exc;
    reg x_wr1, x_rhs_imm, x_lhs_b, x_sub, x_carry, x_store, x_postinc, x_sprel, x_signed;
    reg x_ifault, x_tlbi, x_serial, x_ll, x_sc, x_two, x_stack_probe;
    // ll.d and sc.d continue in X_PAIR. pair_step numbers the clocks
    // there. pair_wide and pair_held belong to sc.d.
    reg [1:0] pair_step;
    reg pair_wide, pair_held;
    // An ordinary load or store across two lines continues in X_PAIR
    // as well, with x_two low. split_low holds the low bits of the
    // address and split_left the bytes to store after the current one.
    reg x_strict, split_cross, split_bad, split_fault, split_result;
    reg [1:0] split_low, split_left;
    wire split_step;
    reg [3:0] x_icause;
    reg [4:0] xs_q;
    wire [5:0] xs = {1'b0, xs_q};
    reg [3:0] stack_reg;
    reg stack_final;
    reg [31:0] tmp_pc, tmp_d;
    reg jump_keep, in_exception;
    reg [7:0] exc_vector;
    reg [31:0] exc_return;
    reg exc_irq;
    reg [3:0] exc_level;
    reg [31:0] shift_q;

    // Vector instructions. x_vec is set for all of them, x_vmem for loads
    // and stores, and x_vread for vget.w and vmsk.b, which write a general
    // register in X_DSP. x_vlast is the offset of the last byte of a load or
    // store. split_cross, split_bad and pair_step are shared with X_PAIR.
    reg x_vec, x_vmem, x_vread;
    reg [3:0] x_vlast, m_vshift;
    reg [1:0] m_vsize;
    wire v_busy, v_dispatch;
    wire [31:0] v_scalar;
    wire [15:0] v_first, v_second;

    // Memory stage
    reg m_valid /* verilator public_flat_rd */;
    reg [2:0] m_dest /* verilator public_flat_rd */;
    reg [3:0] m_idx /* verilator public_flat_rd */;
    // Select the byte lanes and sign bit at issue. On a cache hit
    // each bit fits one six-input LUT before the register bypass,
    // even on a signed byte or halfword.
    reg m_whole, m_middle, m_sign_byte, m_sign_half;
`ifdef VERILATOR
    reg [1:0] m_size;
    reg m_signed;
`endif
    wire advance = !m_valid || d_ready;
    wire m_done = m_valid && d_ready;
    wire m_extend_byte = m_sign_byte && d_rdata[7];
    wire m_extend_high = m_extend_byte || (m_sign_half && d_rdata[15]);
    wire [31:0] m_data /* verilator public_flat_rd */ =
        {(d_rdata[31:16] & {16{m_whole}}) | {16{m_extend_high}},
         (d_rdata[15:8] & {8{m_middle}}) | {8{m_extend_byte}}, d_rdata[7:0]};
`ifdef VERILATOR
    always @(posedge clk)
        if (!reset && m_done && m_data !== extend_load(d_rdata, m_size, m_signed))
            $fatal(1, "memory load extension mismatch at %08x", x_pc);
`endif

    // A paired instruction carries the branch in x_insn. Register
    // the memory operation's indices independently of that choice.
    reg [3:0] rd, rs;
    always @(posedge clk)
        if (d_advance) begin
            rd <= d_insn[3:0];
            rs <= d_insn[7:4];
        end else if (xs == X_LOW) begin
            // The low word of a binary64 result is written in this step,
            // which has no memory request to wait for. The high word follows.
            rd[0] <= 1;
        end else if (split_step && !x_store && pair_step == 2) begin
            // The result of a load is written as a base register.
            rs <= rd;
        end
    wire delayed = x_insn[8];
    wire needs_slot = delayed && !x_second;

    // ------------------------------------------------------------------
    // Execute datapath
    // ------------------------------------------------------------------
    wire [31:0] alu_lhs = x_lhs_b ? x_b : x_a;
    wire [31:0] alu_rhs = x_rhs_imm ? x_imm : x_b;
    // Use the registered carry for ADC and SBC. When a compare
    // overlaps a load, give it one clock to retire that bit before
    // a second carry chain needs it.
    wire carry_in = x_carry && psr_q[C];
    // Subtraction reuses the carry chain and reports a borrow in PSR.C.
    wire [31:0] arithmetic_rhs = alu_rhs ^ {32{x_sub}};
    wire [32:0] arithmetic_result = {1'b0, alu_lhs} + {1'b0, arithmetic_rhs} +
                                    {32'b0, carry_in ^ x_sub};
    wire arithmetic_carry = arithmetic_result[32] ^ x_sub;
    wire overflow = (alu_lhs[31] ^ alu_rhs[31] ^ !x_sub) &&
                    (alu_lhs[31] ^ arithmetic_result[31]);
    reg [31:0] logic_result;
    always @* begin
        case (x_logic)
            0: logic_result = alu_lhs & alu_rhs;
            1: logic_result = alu_lhs | alu_rhs;
            2: logic_result = alu_lhs ^ alu_rhs;
            default: logic_result = ~alu_rhs;
        endcase
    end

    reg [31:0] special_value;
    always @* begin
        case (rs)
            0: special_value = psr;
            1: special_value = sp;
            2: special_value = alr;
            3: special_value = ahr;
            4: special_value = ptbr;
            5: special_value = far;
            6: special_value = {25'b0, fsr};
            7: special_value = {31'b0, mmucr};
            8: special_value = ttbr;
            9: special_value = tp;
            10: special_value = idir;
            11: special_value = DBBR;
            12: special_value = {16'h0, CPU_ID};
            13: special_value = user ? sp : sp_other;
            14: special_value = EXTENDED ? (user ? sp_other : sp) : 32'b0;
            default: special_value = x_pc + 32'd2;
        endcase
    end

    wire [31:0] dsp_result, div_remainder;
    // Backtrack each output bit through 32 reflected IEEE CRC steps
    // at elaboration time. For one step, output bit i depends on
    // input i+1 and, if polynomial bit i is set, input bit 0.
    // Only the parallel XOR trees run between registers.
    function automatic [31:0] crc_taps(input integer lane);
        reg [31:0] mask;
        begin
            mask = 32'b1 << lane;
            for (integer i = 0; i < 32; i = i + 1)
                mask = {mask[30:0], ^(mask & 32'hedb88320)};
            crc_taps = mask;
        end
    endfunction

    wire arithmetic_done;
    wire [31:0] left_value, right_value, left_high, right_high;
    wire double_wide;
    wire [3:0] double_flags;
    if (EXTENDED) begin : dsp
        // Keep the load/store issue and exception checks off the
        // arithmetic units. Sample both forwarded operands every
        // cycle except while an operation needs to keep them.
        reg [31:0] dst, src;
        wire hold_operands = x_valid && x_res == R_DSP &&
                             (xs == X_RUN || xs == X_SCALE ||
                              (xs == X_DSP && !x_insn[15] && !x_insn[10] && x_insn[7] && !advance));
        always @(posedge clk)
            if (!hold_operands) begin
                dst <= left_value;
                src <= right_value;
            end
`ifdef VERILATOR
        always @(posedge clk)
            if (!reset && hold_operands && (dst !== x_a || src !== x_b || d_advance))
                $fatal(1, "DSP operand mismatch at %08x", x_pc);
`endif
        wire [31:0] pixel_result, quotient, float_result;
        wire float_done, integer_done;
        wire [2:0] float_op = x_insn[6] ? {1'b0, x_insn[9:8]} : {2'b10, x_insn[4]};
        c33_float binary32 (.clk(clk), .reset(reset),
                            .start(xs == X_RUN && x_res == R_DSP && !x_insn[15] && !x_insn[7]),
                            .op(float_op), .a(dst), .b(src),
                            .done(float_done), .result(float_result));
        // The low words are in dst and src. The high words are read
        // during X_RUN, whose last cycle also ends any older load.
        wire double_done;
        wire [31:0] double_result;
        c33_double binary64 (.clk(clk), .reset(reset),
                             .start(xs == X_RUN && x_res == R_DSP && x_insn[15]),
                             .next(xs == X_LOW), .op(x_insn[11:8]),
                             .a({left_high, dst}), .b({right_high, src}),
                             .done(double_done), .result(double_result), .flags(double_flags));
        // fadd.d to fdiv.d, itof.d, utof.d and fcvt.d.s write a pair.
        assign double_wide = x_insn[11:10] == 0 || x_insn[11:8] == 8 || x_insn[11:8] == 9 ||
                             x_insn[11:8] == 12;
        // Reuse the divider's priority encoder. Both divremu.w
        // source encodings have bit 4 clear.
        wire [31:0] count_value = x_insn[4] ? reverse_bits(dst) : dst;
        wire [5:0] count;
        c33_divrem divrem (.clk(clk), .reset(reset),
                           .start(xs == X_RUN && x_res == R_DSP && !x_insn[15] && x_insn[10]),
                           .num(count_value), .den(src), .done(integer_done), .leading(count),
                           .quotient(quotient), .remainder(div_remainder));
        assign arithmetic_done = x_insn[15] ? double_done : x_insn[10] ? integer_done : float_done;
        wire [31:0] crc_word = dst ^ src;
        reg [31:0] crc_result;
        for (genvar k = 0; k < 32; k = k + 1) begin : crc
            localparam [31:0] TAPS = crc_taps(k);
            always @(posedge clk)
                crc_result[k] <= ^(crc_word & TAPS);
        end
        assign dsp_result = x_insn[15] ? double_result : x_insn[10] ? quotient : !x_insn[7] ? float_result :
                            !x_insn[9] ? crc_result : x_insn[8] ? pixel_result : {26'b0, count};
        c33_pixel pixel (.clk(clk), .active(x_res == R_DSP && x_insn[10:7] == 4'b0111),
                         .sat(x_insn[6]),
                         .dst(dst), .src(src), .result(pixel_result));
    end else begin : no_extended_dsp
        assign dsp_result = 0;
        assign div_remainder = 0;
        assign arithmetic_done = 1;
        assign double_wide = 0;
        assign double_flags = 0;
    end

    reg [31:0] x_result;
    always @* begin
        case (x_res)
            R_ARITH: x_result = arithmetic_result[31:0];
            R_LOGIC: x_result = logic_result;
            R_IMM: x_result = x_imm;
            R_EXTEND: x_result = extend_load(x_b, x_size, x_signed);
            R_SPECIAL: x_result = special_value;
            R_DSP: x_result = dsp_result;
            R_VECTOR: x_result = v_scalar;
            default: x_result = x_op[OP_SWAP] ?
                {x_b[7:0], x_b[15:8], x_b[23:16], x_b[31:24]} :
                {x_b[23:16], x_b[31:24], x_b[7:0], x_b[15:8]};
        endcase
    end

    wire shift_left = x_op[OP_SLL] || x_op[OP_SLA] || x_op[OP_RL];
    wire [4:0] shift_count = x_form[F_R_R] ? x_b[4:0] : x_insn[8:4];
    wire [31:0] shift_value = shift_left ? reverse_bits(x_a) : x_a;
    wire [31:0] shift_fill = x_op[OP_RL] || x_op[OP_RR] ? shift_value :
                             {32{x_op[OP_SRA] && x_a[31]}};
    wire [31:0] shifted = 32'({shift_fill, shift_value} >> shift_count);
    wire [31:0] shift_result = shift_left ? reverse_bits(shifted) : shifted;
    wire [31:0] shift_out = SHIFT_REGISTERED ? shift_q : shift_result;

    wire half_multiply = x_op[OP_MLT_H] || x_op[OP_MLTU_H];
    wire signed_multiply = x_op[OP_MLT_H] || x_op[OP_MLT_W];
    wire signed_half = signed_multiply && half_multiply;
    wire signed_word = signed_multiply && !half_multiply;
    wire signed [32:0] multiply_lhs = half_multiply ?
        {{17{signed_half && x_a[15]}}, x_a[15:0]} : {signed_word && x_a[31], x_a};
    wire signed [32:0] multiply_rhs = half_multiply ?
        {{17{signed_half && x_b[15]}}, x_b[15:0]} : {signed_word && x_b[31], x_b};
    wire [63:0] product = multiply_lhs * multiply_rhs;

    // An unpaired branch can also use the pending compare. Decode
    // signedness and the condition from this instruction in that case.
    wire late_less = late_a[31] != late_b[31] ? late_a[31] ^ x_insn[12] :
                     same_high ? low_less : high_less;
    wire flag_less = x_insn[12] ? psr_q[C] : psr_q[N] ^ psr_q[V];
    wire equal_counts = x_insn[10] == x_insn[9];
    wire late_order = late_less || (equal_counts && late_eq);
    wire flag_order = flag_less || (equal_counts && psr_q[Z]);
    wire ordered = (late_cmp ? late_order : flag_order) == x_insn[10];
    wire condition_met = x_insn[12:11] == 3 ? x_insn[10] || (psr[Z] ^ x_insn[9]) :
                         x_insn[12:11] == 0 || ordered;
`ifdef VERILATOR
    reg reference_condition;
    always @* begin
        case (x_insn[12:9])
            4:  reference_condition = !psr[Z] && psr[N] == psr[V];
            5:  reference_condition = psr[N] == psr[V];
            6:  reference_condition = psr[N] != psr[V];
            7:  reference_condition = psr[Z] || psr[N] != psr[V];
            8:  reference_condition = !psr[C] && !psr[Z];
            9:  reference_condition = !psr[C];
            10: reference_condition = psr[C];
            11: reference_condition = psr[C] || psr[Z];
            12: reference_condition = psr[Z];
            13: reference_condition = !psr[Z];
            default: reference_condition = 1'b1;
        endcase
    end
    always @(posedge clk)
        if (!reset && x_valid && condition_met != reference_condition)
            $fatal(1, "bad branch flags at %08x", x_pc);
`endif
    wire x_direct = !x_form[F_R];
    // Test equality or a masked value in parallel with generating
    // the PSR bits. A nonzero bit 9 selects jrne.
    wire cmp_registers = x_a == x_b;
    wire cmp_constant = x_a[5:0] == x_imm[5:0] && (&x_a[31:5] || !(|x_a[31:5]));
    wire mask_zero = (x_a & alu_rhs) == 0;
    wire cmp_taken = (x_op[OP_AND] ? mask_zero :
                      x_rhs_imm ? cmp_constant : cmp_registers) ^ x_insn[9];
    wire branch_taken = x_cmp ? (x_late ? x_pred : cmp_taken) : !x_direct || condition_met;
    // Prepare both recovery addresses in decode so that fetch can
    // redirect straight to the instruction after a mispredicted branch.
    wire [31:0] issue_pc = main_two ? {d_pc[31:2], 2'b10} : main_next ? q_pc[1] : d_pc;
    wire [15:0] issue_insn = d_cond_cross ? q_insn[1][15:0] : d_cond_pair ? upper : d_insn;
    reg [31:0] next_half, fall_through;
    always @(posedge clk)
        if (d_advance) begin
            next_half <= issue_pc + 32'd2;
            fall_through <= issue_pc + (issue_insn[8] ? 32'd4 : 32'd2);
        end
`ifdef VERILATOR
    always @(posedge clk)
        if (!reset && x_valid && (next_half !== x_pc + 32'd2 ||
            fall_through !== x_pc + (delayed ? 32'd4 : 32'd2)))
            $fatal(1, "branch recovery address at %08x", x_pc);
`endif
    wire [31:0] transfer_target = x_direct ? x_target : aligned_pc(x_a);

    wire [7:0] bit_mask = 8'b1 << x_insn[2:0];
    reg [7:0] bit_result;
    always @* begin
        unique case (1'b1)
            x_op[OP_BSET]: bit_result = tmp_d[7:0] | bit_mask;
            x_op[OP_BCLR]: bit_result = tmp_d[7:0] & ~bit_mask;
            default: bit_result = tmp_d[7:0] ^ bit_mask;
        endcase
    end

    reg special_stack, push;
    // stack_reg holds the register of the current step from decode on,
    // and stack_final marks the last one.
    wire [3:0] stack_last = push && !x_op[OP_PUSH] ? (special_stack ? 4'd2 : 4'd0) : rd;
    wire [3:0] stack_current = stack_reg;

    // Stack addresses are word aligned. Share one carry chain across
    // immediate adjustments, calls, pushes, pops and exception frames.
    // For sub %sp, complement the word count and add the carry below.
    reg [29:0] sp_delta;
    always @* begin
        case (xs)
            X_EXC2: sp_delta = -30'd2;
            X_RETI2: sp_delta = 30'd2;
            default: case (x_cls)
                C_SIMPLE: sp_delta = {20'b0, x_insn[9:0]} ^ {30{x_sub}};
                C_CALL: sp_delta = -30'd1;
                C_RET: sp_delta = 30'd1;
                default: sp_delta = push ? -30'd1 : 30'd1;
            endcase
        endcase
    end
    wire sp_carry = xs == X_RUN && x_cls == C_SIMPLE && x_sub;
    wire [31:0] adjusted_sp = {sp[31:2] + sp_delta + {29'b0, sp_carry}, sp[1:0]};

    wire d_push = d_op[OP_PUSH] || d_op[OP_PUSHN] || d_op[OP_PUSHS];
    wire d_special_stack = d_op[OP_PUSHS] || d_op[OP_POPS];
    wire [3:0] d_stack_first = d_push || d_op[OP_POP] ? d_insn[3:0] : d_special_stack ? 4'd2 : 4'd0;
    wire [3:0] d_stack_last = d_push && !d_op[OP_PUSH] ? (d_special_stack ? 4'd2 : 4'd0) : d_insn[3:0];
    // A single translation covers every word on the same page. Probe
    // the last word first only if it could be on another page (MMU.md
    // 5.4). The transfer spans at most 64 bytes. Looking at a 128-byte
    // margin also covers an older push, pop, call or return changing SP
    // on the decode edge. Be conservative for arbitrary writes to SP,
    // immediate adjustments and changes of stack bank.
    wire [3:0] d_stack_span = d_push ? d_stack_first - d_stack_last : d_stack_last - d_stack_first;
    wire d_stack_noop = d_special_stack && d_insn[3:0] != 4'd2 && d_insn[3:0] != 4'd3;
    wire d_stack_edge = !(|sp[11:7]) || &sp[11:7];
    wire d_stack_probe = xlat_on && d_cls == C_STACK && !d_stack_noop && d_stack_span != 0 &&
                         (d_stack_edge || xs != X_RUN || x_form[F_SP_I] || x_form[F_TO_SPECIAL]);
    wire [3:0] stack_next = push ? stack_current - 4'd1 : stack_current + 4'd1;
    wire stack_noop = special_stack && rd != 4'd2 && rd != 4'd3;

    // ------------------------------------------------------------------
    // Execute control
    // ------------------------------------------------------------------
    wire nmi_arrived = nmi && !nmi_previous && sp_initialized && !nmi_active && !debug_mode;
    wire x_go = xs == X_RUN && x_valid && !sleeping;
    wire boundary = !debug_mode && !x_slot && x_ext_count == 0;
    wire take_nmi = x_go && boundary && (nmi_pending || nmi_arrived);
    // The request is compared with the interrupt level one cycle ahead.
    // irq_hold covers the cycle after a write to PSR, when that comparison
    // used the old level.
    reg irq_above, irq_hold;
    reg [7:0] irq_vector_q;
    reg [3:0] irq_level_q;
    wire take_irq = x_go && boundary && !take_nmi && irq_above && !irq_hold && psr[IE];
    wire [31:0] data_base = x_sprel ? sp : x_b;
    wire [3:0] data_low = data_base[3:0] + (x_postinc ? 4'd0 : x_imm[3:0]);
    // Only fill.w and the copy instructions of the extended personality
    // transfer a line. x_size is a register, so the line steps of a PE
    // build are kept in synthesis unless they are tied to the parameter
    // here.
    wire x_line = EXTENDED != 0 && x_size == 3;
    wire x_copy = x_line && !x_store;
    reg x_copyu;
    reg x_reuse, x_reverse, source_live;
    wire copy_tail = x_copyu && |x_b[3:0] && !x_reuse;
    // A zero sum needs the opposite low nibble. At each bit the
    // required carry is the OR of all lower source bits. Compare
    // within a LUT per bit instead of putting a carry chain on traps.
    wire [3:0] neg_source = x_b[3:0] ^ {|x_b[2:0], |x_b[1:0], x_b[0], 1'b0};
    wire bad_line = (!x_copyu && |x_b[3:0]) || (!x_store && x_a[3:0] != neg_source);
    wire unaligned = x_cls == C_MEM && !x_line && !x_vmem && ((x_size != BYTE && data_low[0]) ||
                                                   (x_size == WORD && data_low[1]));
    wire misaligned = (unaligned && x_strict) ||
                      (x_cls == C_MEM && (x_line ? bad_line : x_two && x_b[2]));
    // In extended mode a halfword or word in RAM can have any address
    // (MMU.md 8.2). Inside a line it is one access. Across two lines
    // both are translated and checked before the first change of a
    // register or of memory. Outside RAM the access is only checked,
    // and vector 6 follows the translation.
    wire loose = EXTENDED != 0 && unaligned && !x_strict;
    wire crossing = loose && (&data_low[3:2]) && (x_size == WORD || data_low[1]);
    wire [3:0] data_bank = d_phys ? d_addr[31:28] : d_paddr[31:28];
    wire outside = !LINE_STORE_BANKS[data_bank];
    wire split = loose && (crossing || outside);
    // A vector access has any address in RAM and none outside. A store
    // checks both lines before the first write, and a load reads the
    // second line merged with the first.
    wire [4:0] v_end = {1'b0, data_low} + {1'b0, x_vlast};
    wire v_cross = v_end[4];
    wire v_multi = x_vmem && (x_store || v_cross || outside);
    // Execution with PSR.VE clear raises vector 5 in both modes.
    wire x_disabled = x_vec && !psr[VE];
    assign split_step = xs == X_PAIR && !x_two;
    // A store is split into aligned bytes and halfwords.
    wire split_byte = split_low[0] || split_left == 0;
    wire split_last = split_left == {1'b0, !split_byte};

    // Extended-mode exceptions, in the order they are raised: the fetch of
    // the instruction, a privileged operation, the data access of the
    // instruction, and the delay slot of a delayed transfer. A delayed transfer
    // commits only with the slot fetched and allowed, so the pair restarts
    // from the transfer (MMU.md 5.4).
    wire x_privileged = ext_mode && user && privileged_insn(x_op, x_form, x_insn, x_b, psr, x_tlbi);
    wire run_req = x_cls == C_MEM || x_cls == C_CALL || x_cls == C_RET || x_cls == C_BIT ||
                   x_cls == C_RETI || (x_cls == C_STACK && !stack_noop);
    // A denied translation holds the request busy. Capture the fault
    // and its cause on that edge, then redirect the held step. This
    // removes the data micro-TLB from the same-cycle exception path.
    reg run_fault, late_fault;
    reg [3:0] fault_cause_q;
    wire slot_check = checked && needs_slot &&
                      (x_cls == C_BRANCH || x_cls == C_CALL || x_cls == C_JPR || x_cls == C_RET);
    // Only a user write to PSR needs a register value to check its
    // privilege. Give that rare slot a read cycle after older loads
    // retire, keeping the register file off the transfer enable path.
    reg [31:0] slot_source;
    reg slot_sampled;
    wire slot_psr = user && q_privilege[0][1];
    wire slot_wait = slot_psr && !slot_sampled;
    wire slot_privileged = (user && q_privilege[0][0]) ||
                           (slot_psr && ((slot_source ^ psr) & PRIVILEGED_PSR) != 0);
`ifdef VERILATOR
    always @(posedge clk)
        if (!reset && x_go && slot_check && q_valid[0] &&
            (slot_psr != (user && first_form[F_TO_SPECIAL] && first[3:0] == 0) ||
             slot_privileged != (user && privileged_insn(first_op, first_form, first, slot_source, psr, d_tlbi))))
            $fatal(1, "bad slot privileges at %08x after %08x", d_pc, x_pc);
`endif
    wire slot_invalid = q_insn[0][18] || slot_privileged;
    // An invalid slot must not commit the transfer. Probe the call or
    // return address once older memory operations have retired. A
    // data fault takes priority over a slot fault.
    wire slot_reject = slot_check && q_valid[0] && !m_valid && !slot_wait && slot_invalid;
    wire probe_slot = x_go && slot_reject && run_req && !take_exc;
    reg slot_fault;
    // Line copies translate the destination after reading the source.
    // Delay the base update until all the destination checks pass.
    wire late_denied = x_valid && d_fault &&
                      (xs == X_RETI1 || xs == X_STACK || (xs == X_PAIR && !m_valid) ||
                       (((xs == X_VTAIL && pair_step == 0) || xs == X_VSTORE) && !m_valid) ||
                       ((xs == X_COPY_WRITE || xs == X_COPY_TAIL || xs == X_COPY_READ) && !m_valid) ||
                       (xs == X_BIT && !x_op[OP_BTST] && !m_valid));
`ifdef VERILATOR
    always @(posedge clk)
        if (!reset && xs == X_EXCPH && (d_phys || d_addr != tmp_pc))
            $fatal(1, "bad handler probe at %08x, expected %08x", d_addr, tmp_pc);
`endif
    // A fault while checking an exception frame or handler is a double fault.
    wire frame_fault = d_fault && (xs == X_EXCP1 || xs == X_EXCP2 || (xs == X_EXCPH && !m_valid));
    wire [2:0] unit_halves = {1'b0, x_ext_count} + {2'b0, x_pair};
    wire [31:0] unit_start = x_pc - {28'b0, unit_halves, 1'b0};
    // An interrupt before a pair restarts at the first halfword.
    // On the PE-only build this is always the aligned fetch address.
    wire [31:0] interrupt_pc = EXTENDED ? unit_start :
                               x_pair ? {x_pc[31:2], 2'b00} : x_pc;

    wire sync_exception = x_cls == C_EXC || misaligned || x_ifault || x_privileged || x_disabled ||
                          run_fault || slot_fault;
    wire interrupted = take_nmi || take_irq;
    assign take_exc = interrupted || (x_go && sync_exception) || late_fault || split_fault;
    wire x_exec = x_go && !interrupted && !sync_exception;
    always @(posedge clk) begin
        run_fault <= !reset && !take_exc && x_go && run_req && d_fault;
        late_fault <= !reset && !take_exc && late_denied;
        slot_fault <= !reset && !take_exc && x_go && slot_reject && (!run_req || d_xlat_ok);
        fault_cause_q <= d_cause;
    end

    // A resolved transfer redirects fetch once, before the instruction
    // itself waits for the memory stage. A delayed transfer first waits
    // for its slot to reach decode.
    wire transfer = x_cls == C_BRANCH || x_cls == C_CALL || x_mem_branch;
    wire need_redir = transfer && (x_direct ? branch_taken != x_pred : 1'b1);
    // Select the prospective fetch address before the data fault decision.
    // An exception cancels the request and the redirect together.
    wire run_select = x_go && need_redir && !x_redir_done && (!needs_slot || q_valid[0]);
    wire run_redir = run_select && !take_exc;
    wire redir_ok = !need_redir || x_redir_done || run_redir;
    // Start the predicted successor when the stack read completes.
    // Simple delay slots are already checked and can execute on
    // either path. A more complex slot keeps the regular jump cycle.
    wire overlap_return = WIDE_FETCH && ext_mode && xs == X_JUMP && m_valid && m_dest == M_PC &&
                          x_valid && x_cls == C_RET && x_pred && !in_exception &&
                          (!jump_keep || (q_valid[0] && simple_slot(first)));
    wire jump_redir = return_miss ||
                      (xs == X_JUMP && !m_valid && !ret_hit && (!jump_keep || q_valid[0]));
    // A prefix in a delayed branch's slot extends the slot through its
    // consumer. Fetch that word first, then resume the saved branch target.
    wire slot_prefix_select = x_go && x_slot && x_op[OP_EXT] && !x_redir_done;
    wire slot_prefix_redirect = slot_prefix_select && !take_exc;
    assign x_redir = run_redir || jump_redir || slot_prefix_redirect || late_miss;
    assign x_redir_keep = !late_miss && !return_miss && !slot_prefix_redirect &&
                          (jump_redir ? jump_keep : needs_slot);
    // Only a misprediction uses the recovery PC. Form the alternative
    // address without depending on the result of the compare.
    assign x_redir_target = late_miss ? late_pc :
                            slot_prefix_select ? next_half : jump_redir ? tmp_pc :
                            x_direct && x_pred ? fall_through : transfer_target;

    reg [31:0] ag_offset;
    // Each aligned line fits within a single page. An unaligned source
    // can span two pages, so check its last byte in X_COPY_TAIL.
    // For a physical transfer the first bank comes straight from
    // the source register. Prepare the tail and destination banks
    // during the preceding read to keep the full address adder out
    // of the pipeline advance path.
    reg [3:0] copy_bank;
    wire [31:0] next_line_addr = x_b + (xs == X_RUN && copy_tail ? 32'd15 : x_a);
    wire [3:0] direct_bank = xs == X_RUN ? x_b[31:28] : copy_bank;
    wire [3:0] line_bank = d_phys ? direct_bank : d_paddr[31:28];
    wire split_line = x_line && !LINE_STORE_BANKS[line_bank];
    reg copy_line;
    wire wide_copy = copy_line && !split_line;
    // On a line read d_copy requests a merge with a saved source.
    assign d_copy = xs == X_COPY_WRITE || xs == X_COPY_TAIL || x_reuse || (xs == X_VTAIL && !x_store);
    // For a narrow port, check the entire range before writing the
    // first byte. Even through different virtual aliases, page offsets
    // are preserved. For an overlap with a higher destination the
    // displacement is 1..15 modulo 32, for a lower one it is 17..31.
    // byte_pos counts completed reads, wrapping to zero on the last one.
    reg copy_bytes;
    reg [3:0] byte_pos;
    wire copy_backward = !x_a[4];
    wire copy_probe = xs == X_COPY_WRITE && x_copyu && !wide_copy && !copy_bytes;
    reg req, req_write, req_signed, step_ok, finish;
    reg [1:0] req_size;
    reg [31:0] req_wdata;
    reg [2:0] req_dest;
    reg [3:0] req_idx;
    reg [5:0] xs_next;
    always @* begin
        req = 0;
        req_write = 0;
        req_signed = 0;
        req_size = WORD;
        req_wdata = x_a;
        req_dest = M_NONE;
        req_idx = rd;
        step_ok = 1;
        finish = 0;
        xs_next = xs;
        case (xs)
            X_RUN: begin
                step_ok = x_exec && !(late_cmp && x_carry) && !(x_vec && v_busy);
                case (x_cls)
                    C_MEM: begin
                        req = 1;
                        req_write = x_store;
                        req_size = split_line ? (x_copyu ? BYTE : WORD) : x_size;
                        req_signed = x_signed;
                        if (x_copy) begin
                            req_dest = x_copyu ? M_NONE : M_TMP;
                            xs_next = copy_tail ? X_COPY_TAIL : X_COPY_WRITE;
                        end else begin
                            // The base update wins when it shares the load's register.
                            if (!x_store && !(x_postinc && rd == rs))
                                req_dest = M_GPR;
                            if (crossing)
                                req_dest = x_store ? M_NONE : M_TMP;
                            finish = !split_line && !x_two && !split;
                            if (split_line)
                                xs_next = X_FILL;
                            if (x_two || split)
                                xs_next = X_PAIR;
                            if (x_vmem) begin
                                req_size = 2'd3;
                                req_dest = v_multi ? M_NONE : M_VECTOR;
                                finish = !v_multi;
                                xs_next = x_store && !v_cross ? X_VSTORE : X_VTAIL;
                            end
                        end
                    end
                    C_BRANCH: begin
                        step_ok = x_exec && redir_ok;
                        finish = 1;
                    end
                    C_JPR: xs_next = X_JUMP;
                    C_CALL: begin
                        req = 1;
                        req_write = 1;
                        req_wdata = fall_through;
                        step_ok = x_exec && redir_ok;
                        finish = 1;
                    end
                    C_RET: begin
                        req = 1;
                        req_dest = M_PC;
                        xs_next = X_JUMP;
                    end
                    C_STACK: begin
                        if (stack_noop) begin
                            finish = 1;
                        end else if (x_stack_probe) begin
                            req = 1;
                            xs_next = X_STACK;
                        end else begin
                            req = 1;
                            req_write = push;
                            req_idx = stack_current;
                            if (special_stack) begin
                                req_wdata = stack_current == 4'd2 ? alr : ahr;
                                req_dest = push ? M_NONE : stack_current == 4'd2 ? M_ALR : M_AHR;
                            end else begin
                                req_dest = push ? M_NONE : M_GPR;
                            end
                            if (!stack_final)
                                xs_next = X_STACK;
                            else if (special_stack && !push)
                                xs_next = X_WAIT;
                            else
                                finish = 1;
                        end
                    end
                    C_BIT: begin
                        req = 1;
                        req_size = BYTE;
                        req_dest = M_TMP;
                        xs_next = X_BIT;
                    end
                    C_DSP: begin
                        if (EXTENDED != 0 && x_res == R_DSP)
                            xs_next = x_insn[15] || x_insn[10] || !x_insn[7] ? X_WAIT_DSP : x_insn[6] ? X_DSP : X_SCALE;
                        else if (FAST_MULTIPLY)
                            finish = 1;
                        else
                            xs_next = X_MUL;
                    end
                    C_SHIFT: begin
                        if (SHIFT_REGISTERED)
                            xs_next = X_SHIFT;
                        else
                            finish = 1;
                    end
                    C_RETI: begin
                        req = 1;
                        req_dest = M_PC;
                        xs_next = X_RETI1;
                    end
                    C_BRK: begin
                        req = 1;
                        req_write = 1;
                        req_wdata = x_pc + 32'd2;
                        xs_next = X_BRK1;
                    end
                    C_RETD: begin
                        req = 1;
                        req_dest = M_GPR;
                        req_idx = 0;
                        xs_next = X_RETD1;
                    end
                    C_FAULT: step_ok = 0;
                    default: begin
                        finish = !x_vread;
                        xs_next = X_DSP;
                    end
                endcase
            end
            X_STACK: begin
                req = 1;
                req_write = push;
                req_idx = stack_current;
                if (special_stack) begin
                    req_wdata = stack_current == 4'd2 ? alr : ahr;
                    req_dest = push ? M_NONE : stack_current == 4'd2 ? M_ALR : M_AHR;
                end else begin
                    req_dest = push ? M_NONE : M_GPR;
                end
                if (!stack_final)
                    xs_next = X_STACK;
                else if (special_stack && !push)
                    xs_next = X_WAIT;
                else
                    finish = 1;
            end
            // A value loaded for execute is valid once the memory stage is empty.
            X_WAIT: begin
                step_ok = !m_valid;
                finish = 1;
            end
            X_BIT: begin
                step_ok = !m_valid;
                if (!x_op[OP_BTST]) begin
                    req = 1;
                    req_write = 1;
                    req_size = BYTE;
                    req_wdata = {24'b0, bit_result};
                end
                finish = 1;
            end
            X_MUL: finish = 1;
            X_WAIT_DSP: if (arithmetic_done)
                xs_next = !x_insn[15] ? X_DSP : x_insn[11:9] == 3'b010 ? X_COMPARE :
                          double_wide ? X_LOW : X_DSP;
            X_LOW: xs_next = X_DSP;
            X_COMPARE: finish = 1;
            X_SCALE: xs_next = X_DSP;
            X_DSP: finish = 1;
            X_SHIFT: finish = 1;
            X_RETI1: begin
                req = 1;
                req_dest = M_TMP;
                xs_next = X_RETI2;
            end
            X_RETI2: begin
                step_ok = !m_valid;
                xs_next = X_JUMP;
            end
            X_BRK1: begin
                req = 1;
                req_write = 1;
                xs_next = X_BRK2;
            end
            X_BRK2: begin
                req = 1;
                req_dest = M_PC;
                xs_next = X_JUMP;
            end
            X_RETD1: begin
                req = 1;
                req_dest = M_PC;
                xs_next = X_JUMP;
            end
            X_EXC0: begin
                req = 1;
                req_dest = M_PC;
                xs_next = xlat_on ? X_EXCP1 : X_EXC1;
            end
            X_EXCP1: begin
                req = 1;
                xs_next = X_EXCP2;
            end
            X_EXCP2: begin
                req = 1;
                xs_next = X_EXCPH;
            end
            // The handler address is the vector word loaded by X_EXC0.
            X_EXCPH: begin
                req = 1;
                step_ok = !m_valid;
                xs_next = X_EXC1;
            end
            X_EXC1: begin
                req = 1;
                req_write = 1;
                req_wdata = exc_return;
                xs_next = X_EXC2;
            end
            X_EXC2: begin
                req = 1;
                req_write = 1;
                req_wdata = psr;
                xs_next = X_JUMP;
            end
            X_RESET: begin
                req = 1;
                req_dest = M_PC;
                xs_next = X_JUMP;
            end
            X_FILL: begin
                req = 1;
                req_write = 1;
                finish = &ag_offset[3:2];
            end
            // ll.d reads the high word in clock 0 and waits for both words
            // in clock 1. A store by another CPU to the line between the
            // two reads has cleared the reservation by then, and the read
            // starts again with the low word in clock 2. sc.d stores eight
            // bytes in clock 0, or one word in each of the first two.
            X_PAIR: begin
                req = x_store || pair_step != 1;
                req_write = x_store;
                req_wdata = pair_step[0] ? tmp_d : x_a;
                req_dest = x_store ? M_NONE : M_GPR;
                req_idx = {rd[3:1], !pair_step[1]};
                step_ok = x_store || pair_step != 1 || !m_valid;
                finish = x_store ? pair_wide || pair_step[0] : pair_step == 1 && resv_valid;
                // An access across two lines checks the second line in
                // clock 0, and a load reads it. A store then writes the
                // parts. A load writes the base in clock 1, moves the
                // joined word to x_b in clock 2 and writes the result.
                if (!x_two) begin
                    req = pair_step == 0 ? split_cross : x_store;
                    req_wdata = tmp_d;
                    req_size = !x_store || pair_step == 0 ? WORD : split_byte ? BYTE : HALF;
                    req_dest = x_store ? M_NONE : M_JOIN;
                    step_ok = !split_fault && (x_store || pair_step != 2 || !m_valid);
                    finish = x_store ? pair_step != 0 && split_last : pair_step == 3;
                end
            end
            // The second line of a vector access. A load reads it in
            // clock 0 and writes the base in clock 1.
            X_VTAIL: begin
                req = pair_step == 0;
                req_write = x_store;
                req_size = 2'd3;
                req_dest = x_store ? M_NONE : M_VECTOR;
                step_ok = !split_fault;
                finish = pair_step[0];
                xs_next = x_store ? X_VSTORE : X_VTAIL;
            end
            // Both lines are checked. Store the bytes of each.
            X_VSTORE: begin
                req = 1;
                req_write = 1;
                req_size = 2'd3;
                step_ok = !split_fault;
                finish = pair_step[0] || !split_cross;
            end
            X_COPY_TAIL: begin
                req = 1;
                req_size = wide_copy ? 2'd3 : BYTE;
                xs_next = X_COPY_WRITE;
            end
            X_COPY_READ: begin
                req = 1;
                req_size = x_copyu ? BYTE : WORD;
                req_dest = M_TMP;
                xs_next = X_COPY_WRITE;
            end
            X_COPY_WRITE: begin
                req = 1;
                req_write = 1;
                req_size = wide_copy ? 2'd3 : x_copyu ? BYTE : WORD;
                req_wdata = tmp_d;
                // L1 captures a line on the same edge that accepts
                // its store. A word store needs tmp_d one cycle later.
                step_ok = !m_valid || wide_copy;
                finish = wide_copy ||
                         (x_copyu ? copy_bytes && byte_pos == 0 : &ag_offset[3:2]);
                xs_next = X_COPY_READ;
            end
            X_JUMP: begin
                step_ok = overlap_return || jump_redir || (!m_valid && ret_hit);
                finish = 1;
            end
            default: step_ok = 0;
        endcase
        if (xs == X_RUN) begin
            // A delayed transfer waits for the slot, which is checked with it.
            if (slot_check && (!q_valid[0] || slot_wait || slot_invalid))
                step_ok = 0;
            // tlbi, fence and the PTBR and MMUCR writes wait for earlier
            // accesses to reach the L2, then jump to the next instruction.
            if (x_serial) begin
                if (m_valid || !mem_idle)
                    step_ok = 0;
                finish = 0;
                xs_next = X_JUMP;
            end
        end
        if (finish)
            xs_next = X_RUN;
    end

    // Select the permission and micro-TLB bank when entering a
    // memory step, alongside its address. This keeps the decode of
    // push, read-modify-write and exception steps off the tag path.
    wire d_store_access = d_store || d_push || d_op[OP_CALL] || d_op[OP_CALL_D] || d_op[OP_BRK];
    assign d_soon = d_valid && d_store_access;
    wire d_rmw = d_op[OP_BSET] || d_op[OP_BCLR] || d_op[OP_BNOT];
    wire [1:0] d_first_access = d_rmw ? ACC_RMW : d_store_access ? ACC_STORE : ACC_LOAD;
`ifdef VERILATOR
    wire [1:0] expected_access = d_cls == C_BIT && !d_op[OP_BTST] ? ACC_RMW :
                          ((d_cls == C_MEM && d_store) || d_cls == C_CALL ||
                           (d_cls == C_STACK && d_push) || d_cls == C_BRK) ? ACC_STORE : ACC_LOAD;
    always @(posedge clk)
        if (!reset && d_valid && expected_access != d_first_access)
            $fatal(1, "incorrect access at %h: %h", d_pc, d_insn);
`endif
    // Select access for the following step from the current one.
    // This keeps the physical line-width check out of the next TLB
    // bank. On the final step d_advance supplies the new access type.
    wire follow_store = (xs == X_RUN && ((x_cls == C_MEM && (x_line ? !copy_tail : x_store)) ||
                         (x_cls == C_STACK && push) || x_cls == C_BRK || x_cls == C_BIT)) ||
                        (xs == X_STACK && push) || (xs == X_PAIR && x_store) || xs == X_COPY_READ ||
                        (xs == X_VTAIL && x_store) || xs == X_VSTORE ||
                        xs == X_COPY_TAIL || xs == X_FILL || xs == X_EXC0 ||
                        xs == X_EXCP1 || xs == X_EXCPH || xs == X_EXC1;
    wire [1:0] follow_access = xs == X_EXCP2 ? ACC_FETCH :
                               follow_store ? ACC_STORE : ACC_LOAD;
    reg [1:0] ag_access;
    wire exception_step = xs == X_EXC0 || xs == X_EXC1 || xs == X_EXC2 ||
                          xs == X_EXCP1 || xs == X_EXCP2 || xs == X_EXCPH;
    // LL and SC have a bare base register. Compare its line offset
    // directly and use the translated page number only when needed.
    // This keeps the general address adder off the reservation check.
    wire [27:0] access_line = {d_phys ? x_b[31:12] : d_paddr[31:12], x_b[11:4]};
    wire resv_lost = snoop[28] && snoop[27:0] == resv_line;
    wire sc_held = resv_valid && !resv_lost && resv_line == access_line;
    assign d_access = ag_access;

`ifdef VERILATOR
    // Check permission selection for every request, including probes
    // and stalls, against the current execution step.
    wire step_store = (xs == X_RUN && ((x_cls == C_MEM && x_store) || x_cls == C_CALL ||
                                       (x_cls == C_STACK && push) || x_cls == C_BRK)) ||
                      xs == X_FILL || xs == X_COPY_WRITE || (xs == X_VTAIL && x_store) || xs == X_VSTORE ||
                      (xs == X_STACK && push) || (xs == X_PAIR && x_store) ||
                      (xs == X_BIT && !x_op[OP_BTST]) || xs == X_BRK1 ||
                      xs == X_EXC1 || xs == X_EXC2 || xs == X_EXCP1 || xs == X_EXCP2;
    wire [1:0] checked_access = xs == X_EXCPH ? ACC_FETCH :
                                xs == X_RUN && x_cls == C_BIT && !x_op[OP_BTST] ? ACC_RMW :
                                step_store ? ACC_STORE : ACC_LOAD;
    always @(posedge clk)
        if (d_req && d_access !== checked_access)
            $fatal(1, "access mismatch at pc %08x, step %d, got %d, expected %d",
                   pc, xs, d_access, checked_access);
`endif

`ifdef VERILATOR
    always @(posedge clk)
        if (!reset && EXTENDED && (xs == X_EXC1 || xs == X_EXC2 ||
            xs == X_EXCP1 || xs == X_EXCP2) && x_b !== (user ? sp_other : sp))
            $fatal(1, "supervisor stack mismatch");
`endif

    // A probe checks an access without making it.
    assign d_user = user && !exception_step;
    assign d_probe = copy_probe || probe_slot ||
                     (xs == X_RUN && ((x_cls == C_STACK && x_stack_probe) || (x_sc && (x_two || !sc_held)))) ||
                     (xs == X_PAIR && x_two && x_store && !(pair_step[0] ? pair_held : sc_held)) ||
                     (xs == X_RUN && loose && (outside || (crossing && x_store))) ||
                     (xs == X_RUN && x_vmem && (outside || x_store)) ||
                     (xs == X_VTAIL && (x_store || split_bad || outside)) ||
                     (split_step && pair_step == 0 && (x_store || split_bad || outside)) ||
                     xs == X_EXCP1 || xs == X_EXCP2 || xs == X_EXCPH;

    // The address of a step's transfer is a registered base choice plus a
    // registered offset, both set when the step is entered.
    (* max_fanout = 8 *) reg [1:0] ag_base;
    reg [31:0] ag_base_value;
    always @* begin
        case (ag_base)
            B_SP: ag_base_value = sp;
            B_XB: ag_base_value = x_b;
            // Absolute physical addresses and the virtual handler
            // probe both carry the full address in ag_offset.
            B_PHYS, B_HANDLER: ag_base_value = 0;
        endcase
    end
    assign d_phys = !xlat_on || ag_base == B_PHYS;
    reg [1:0] step_base, d_base;
    reg [31:0] step_offset, d_offset;
    // From the address to the second line, then from one part of a
    // store to the next.
    wire [2:0] split_step_bytes = xs == X_RUN ? {1'b0, -data_low[1:0]} : split_byte ? 3'd1 : 3'd2;
    wire [31:0] split_offset = ag_offset + (x_vmem ? {28'b0, v_cross || xs == X_VSTORE ? -data_low : 4'd0} :
                                                     {29'b0, split_step_bytes});
    always @* begin
        step_base = B_SP;
        step_offset = 0;
        // Set up the next memory step from the current one. Whether a
        // stack transfer finishes needn't gate the address registers:
        // the next instruction supplies its own address on d_advance.
        case (xs)
            X_RUN: case (x_cls)
                C_MEM: begin
                    step_base = x_sprel ? B_SP : B_XB;
                    step_offset = copy_tail ? 32'd15 : x_copy ? x_a :
                                  x_two && x_sc ? 32'd0 : x_two || x_line ? 32'd4 : split_offset;
                end
                C_STACK: step_offset = push ? -32'd4 : 32'd0;
                C_BRK: begin
                    step_base = B_PHYS;
                    step_offset = DBBR + 32'd12;
                end
                C_RETD: begin
                    step_base = B_PHYS;
                    step_offset = DBBR + 32'd8;
                end
                default: begin end
            endcase
            X_PAIR: begin
                step_base = x_sprel ? B_SP : B_XB;
                step_offset = !x_two ? (pair_step != 0 ? split_offset : x_postinc ? 32'd0 : x_imm) :
                              !x_store && pair_step[0] ? 32'd0 : 32'd4;
            end
            X_VTAIL: begin
                step_base = x_sprel ? B_SP : B_XB;
                step_offset = x_postinc ? 32'd0 : x_imm;
            end
            X_VSTORE: begin
                step_base = x_sprel ? B_SP : B_XB;
                step_offset = split_offset;
            end
            X_COPY_TAIL: begin
                step_base = B_XB;
                step_offset = x_a;
            end
            X_COPY_READ: begin
                step_base = B_XB;
                step_offset = x_copyu ? x_a + {28'b0, ag_offset[3:0]} : {x_a[31:4], ag_offset[3:0]};
            end
            X_FILL, X_COPY_WRITE: begin
                step_base = B_XB;
                step_offset = x_copyu ? {28'b0, byte_pos ^ {4{copy_backward}}} :
                              {28'b0, ag_offset[3:2] + 2'd1, 2'b0};
            end
            X_STACK: step_offset = push ? -32'd4 : 32'd0;
            X_BRK1: begin
                step_base = B_PHYS;
                step_offset = DBBR;
            end
            X_EXC0, X_EXCPH: begin
                step_base = EXTENDED ? B_XB : B_SP;
                step_offset = -32'd4;
            end
            X_EXCP1, X_EXC1: begin
                step_base = EXTENDED ? B_XB : B_SP;
                step_offset = -32'd8;
            end
            // The vector read must complete before X_EXCP1 can
            // advance. Register the handler address for X_EXCPH.
            X_EXCP2: begin
                step_base = B_HANDLER;
                step_offset = EXTENDED ? tmp_pc : 32'b0;
            end
            default: begin end
        endcase
        d_base = (d_op[OP_BRK] || d_op[OP_RETD]) ? B_PHYS :
                 d_form[F_R_LRB] || d_form[F_R_LRBP] || d_form[F_LRB_I] ||
                 d_form[F_LRB_R] || d_form[F_LRBP_R] || d_fill || d_copy_op ||
                 d_copyu_op || d_ll || d_sc || (d_vmem && !d_vstack) ? B_XB : B_SP;
        d_offset = 0;
        case (d_cls)
            C_MEM, C_BIT: begin
                d_offset = d_postinc ? 32'b0 : d_imm;
            end
            C_CALL: d_offset = -32'd4;
            C_STACK: d_offset = !d_stack_probe ? (d_push ? -32'd4 : 32'd0) :
                                d_push ? -{25'b0, {1'b0, d_stack_span} + 5'd1, 2'b0} : {26'b0, d_stack_span, 2'b0};
            C_RETI: d_offset = 32'd4;
            C_BRK: begin
                d_offset = DBBR + 32'd8;
            end
            C_RETD: begin
                d_offset = DBBR + 32'd12;
            end
            default: begin end
        endcase
    end
`ifdef VERILATOR
    wire [1:0] expected_base = d_cls == C_BRK || d_cls == C_RETD ? B_PHYS :
                   (d_cls == C_MEM || d_cls == C_BIT) && !d_sprel ? B_XB : B_SP;
    always @(posedge clk)
        if (!reset && d_valid && expected_base != d_base)
            $fatal(1, "incorrect base at %h: %h %d want %d", d_pc, d_insn, d_base, expected_base);
`endif
    reg [7:0] exc_vector_next;
    always @* begin
        if (take_nmi) exc_vector_next = 8'd7;
        else if (take_irq) exc_vector_next = irq_vector_q;
        else if (split_fault) exc_vector_next = 8'd6;
        else if (late_fault || x_ifault) exc_vector_next = 8'd4;
        else if (x_privileged || x_disabled) exc_vector_next = 8'd5;
        else if (x_exc == E_PREFIX) exc_vector_next = 8'd2;
        else if (x_exc == E_INT) exc_vector_next = 8'd12 + {6'b0, x_insn[1:0]};
        else if (x_cls == C_EXC) exc_vector_next = 8'd3;
        else if (misaligned) exc_vector_next = 8'd6;
        else if (run_fault) exc_vector_next = 8'd4;
        else exc_vector_next = q_insn[0][18] ? 8'd4 : 8'd5;
    end
    assign d_req = !reset && req && (step_ok || probe_slot);
    assign d_write = req_write;
    // Use the register read in decode to predict the micro-TLB slot.
    // A pending write, SP adjustment or a carry into the page number
    // can cost a miss. Every lookup still checks the complete VPN.
    // Capture the slot when entering the step and hold it on a stall.
    function automatic [5:0] page_hint(input [31:0] addr);
        reg [5:0] h;
        begin
            // Index the kernel direct map by 4 MiB leaves. Use 4 KiB
            // pages elsewhere, including vmalloc and highmem mappings.
            h = addr[31] && addr[30:28] != 7 ? addr[27:22] ^ {3'b0, addr[30:28]} :
                addr[17:12] ^ {addr[21:18], addr[23:22]} ^ addr[29:24] ^
                {addr[30], {5{addr[31]}}};
            // Reserve four slots for the top 32 MiB of user space. This
            // keeps hot stack pages from evicting the heap or libraries.
            page_hint = addr[31:25] == 7'b0111111 ? {4'hf, addr[13:12]} :
                        {h[5] && !(&h[4:2]), h[4:0]};
        end
    endfunction
    // Round small signed displacements toward the base page. A
    // larger offset perturbs the index without another base decode.
    function automatic [5:0] offset_hint(input [31:0] offset);
        offset_hint = offset[17:12] ^ {6{offset[31]}};
    endfunction
    reg [5:0] slot_hint;
    assign d_hint = slot_hint;
    // A multiple stack transfer probes the last word's page. Only FAR
    // needs the first word reached on that page. The transfer spans at
    // most 64 bytes, so bit 12 alone distinguishes the two pages.
    assign d_addr = ag_base_value + ag_offset;
    wire [12:0] stack_first = push ? sp[12:0] - 13'd4 : sp[12:0];
    wire stack_probe_now = xs == X_RUN && x_cls == C_STACK && x_stack_probe;
    wire [11:0] stack_fault_offset = d_addr[12] == stack_first[12] ? stack_first[11:0] :
                                     push ? 12'hffc : 12'h000;
    assign d_size = req_size;
    assign d_wdata = req_wdata;
    assign d_wide = xs == X_PAIR && x_store && pair_wide;
    assign d_upper = tmp_d;
    wire issue = d_req && !d_busy && advance;
    wire fire = step_ok && advance && (!req || !d_busy);
    wire x_finish = fire && finish;
    always @(posedge clk)
        split_fault <= !reset && fire &&
                       ((split_step && pair_step == 0 && (split_bad || (split_cross && outside))) ||
                        (xs == X_RUN && x_vmem && outside && !v_cross) ||
                        (xs == X_VTAIL && pair_step == 0 && (split_bad || outside)));
    // Every exception-frame check requires the data port. A denied
    // probe holds it busy, so the double fault can follow the fire
    // case without feeding the fault path into all execution enables.
`ifdef VERILATOR
    always @(posedge clk)
        if (!reset && frame_fault && fire)
            $fatal(1, "denied exception probe advanced at %08x", x_pc);
`endif

    // Events the translation unit follows.
    // A serial instruction in execute cannot itself issue a data
    // request. It waits for the previous operation and the memory
    // system instead. Keep the data address decoder off the TLB reset.
    wire serial_commit = x_exec && x_serial && !m_valid && mem_idle;
    assign tlb_flush = serial_commit && x_tlbi;
    assign walk_abort = serial_commit && (x_tlbi || x_form[F_TO_SPECIAL]);
`ifdef VERILATOR
    always @(posedge clk)
        if (!reset && serial_commit !== (fire && xs == X_RUN && x_serial))
            $fatal(1, "serial retirement mismatch at %08x", x_pc);
`endif
    assign fault_clear = take_exc || (fire && xs == X_RETI2);
    assign fetch_restart = x_redir || take_exc;

    // Consecutive copyu.w instructions with the same postincrement
    // register share a source line. A previous destination with the
    // same page offset could have overwritten it through an alias.
    // Never skip the first translation of a page-spanning source.
    // The ARM window holds d_busy, cancelling reuse on interference.
    // For a byte offset k, a store to the tail has displacement
    // 16-k modulo 4096, and a store to the head has -k. A paired
    // subtract of 32 changes the net stride from +16 to -16.
    wire keep_tail = x_a[11:4] != 0 && x_b[11:4] != 8'hfe;
    wire stride_back = y_insn[14] ? y_insn[9:4] == 32 : y_b == 32;
    wire keep_head = stride_back && x_a[11:4] != 8'hff && x_b[11:4] != 0;
    wire reuse = CHAIN_COPY && source_live && xs == X_COPY_WRITE && !copy_bytes &&
                 d_copyu_op && rs == first[7:4];
    always @(posedge clk) begin
        x_reuse <= !reset && d_advance && reuse;
        x_reverse <= x_second;
        if (reset || d_advance || take_exc || d_busy)
            source_live <= 0;
        else if (fire && ((xs == X_COPY_TAIL && wide_copy) || x_reuse))
            source_live <= x_second ? keep_head : keep_tail;
    end

    // Register file write ports. Execute writes results and base updates,
    // and the memory stage writes load data.
    wire run_fire = fire && xs == X_RUN;
`ifdef VERILATOR
    always @(posedge clk)
        if (!reset && run_fire && (x_ll || x_sc) &&
            access_line != (d_phys ? d_addr[31:4] : d_paddr[31:4]))
            $fatal(1, "invalid reservation line at %08x", x_pc);
`endif
    wire w1_select = (xs == X_RUN && (((x_cls == C_SIMPLE || x_cmp) && x_wr1) || (x_cls == C_MEM && x_postinc && !x_copy && !split && !v_multi) ||
                                      (x_cls == C_SHIFT && !SHIFT_REGISTERED))) || xs == X_SHIFT ||
                     xs == X_DSP || xs == X_LOW || (xs == X_COPY_WRITE && finish) ||
                     ((xs == X_VTAIL || xs == X_VSTORE) && finish && x_postinc) ||
                     // The base and then the result of a split load, unless they
                     // are the same register, or the base of a split store.
                     (split_step && (x_store ? x_postinc && finish :
                                     pair_step == 1 ? x_postinc : finish && split_result));
    wire w1_en = fire && w1_select;
    wire [3:0] w1_idx = x_cls == C_MEM ? rs : rd;
    wire [31:0] w1_data = xs == X_SHIFT || x_cls == C_SHIFT ? shift_out : x_result;
    wire w2_en /* verilator public_flat_rd */ = m_done && m_dest == M_GPR;
    wire [3:0] w2_idx = m_idx;

    // A push with several registers reads each one through decode's left
    // port, which is idle while execute holds the instruction.
    wire borrow = x_valid && ((xs == X_RUN && ((x_cls == C_STACK && push && !special_stack && !stack_final &&
                                                !x_stack_probe) ||
                                               x_cls == C_BRK)) ||
                              (xs == X_STACK && push && !special_stack && !stack_final));
    // Look up the upper instruction speculatively on every prefix.
    // Both inputs can depend on the move, e.g. ld.w r0,r1 / add r0,r0.
    wire [3:0] rhs_op = q_two[0] ? upper[7:4] : q_insn[1][7:4];
    wire [3:0] moved_rhs = rhs_op == first[3:0] ? first[7:4] : rhs_op;
    wire [7:0] d_indices = cross_prefix ? q_insn[1][7:0] :
                           d_move ? {moved_rhs, first[7:4]} :
                           WIDE_FETCH ? q_indices[0] : d_insn[7:0];
    wire [3:0] left_index = !borrow ? d_indices[3:0] : x_cls == C_BRK ? 4'd0 : stack_next;
    wire [3:0] right_index = d_indices[7:4];
    // Register and immediate ALU opcodes share bits 12:10. Both
    // operands are read independently of the main register ports.
    wire [2:0] y_op = y_insn[15] ? 3'd3 : y_insn[12:10];
    wire y_sub = y_op == 1 || y_op == 2;
    wire [31:0] y_imm = {{26{y_insn[9] && |y_op[2:1]}}, y_insn[9:4]};
    reg [1:0] scale_left, scale_right;
    wire [31:0] y_lhs = y_a << scale_left;
    wire [31:0] y_rhs = y_insn[14] ? y_imm : y_b << scale_right;
    wire [32:0] y_sum = {1'b0, y_lhs} + {1'b0, y_rhs ^ {32{y_sub}}} + {32'b0, y_sub};
    wire y_overflow = (y_lhs[31] ^ y_rhs[31] ^ !y_sub) && (y_lhs[31] ^ y_sum[31]);
    // In the second lane only short_shift uses the 100 group.
    // Reuse the indexed-add scaler for SLL and wire SRL by a byte.
    wire y_shift = y_insn[15:13] == 3'b100;
    wire [31:0] y_bits = y_insn[10] ? y_lhs : {8'd0, y_a[31:8]};
    reg y_byte;
    reg [31:0] y_data;
    always @* begin
        case (y_op)
            3: y_data = y_shift ? y_bits : y_insn[15] ?
                        extend_load(y_b, y_insn[11] ? HALF : BYTE, !y_insn[10]) : y_rhs;
            4: y_data = y_a & y_rhs;
            5: y_data = y_a | y_rhs;
            6: y_data = y_a ^ y_rhs;
            7: y_data = ~y_rhs;
            default: y_data = y_sum[31:0];
        endcase
        if (y_byte)
            y_data = {24'b0, logic_result[7:0]};
    end
    wire y_write = x_second && y_op != 2;
    wire y_step = xs == X_RUN || xs == X_COPY_WRITE || xs == X_PAIR;
    wire y_finish = x_second && y_step && finish;
    wire y_we = fire && y_finish && y_op != 2;
    wire [3:0] y_idx = y_insn[3:0];
    wire [3:0] other_a = other[3:0], other_b = other[7:4];
    wire [31:0] left_port, right_port, other_left, other_right, left_pair, right_pair;
    c33_regfile #(.SECOND_LANE(SECOND_LANE), .PAIR_PORTS(EXTENDED)) regfile (
        .clk(clk), .x_we(w1_en), .x_idx(w1_idx), .x_data(w1_data),
        .m_we(w2_en), .m_idx(w2_idx), .m_data(m_data),
        .y_we(y_we), .y_idx(y_idx), .y_data(y_data),
        .c_idx(other_a), .d_idx(other_b), .c_data(other_left), .d_data(other_right),
        .e_idx({rd[3:1], 1'b1}), .f_idx({rs[3:1], 1'b1}), .e_data(left_pair), .f_data(right_pair),
        .a_idx(left_index), .b_idx(right_index), .a_data(left_port), .b_data(right_port)
    );
    assign v_dispatch = x_vmem ? issue && !d_probe && req_dest == M_VECTOR : run_fire && x_vec;
    assign d_vector = xs == X_VSTORE || (x_vmem && (xs == X_RUN || xs == X_VTAIL));
    assign d_lanes = pair_step[0] ? v_second : v_first;
    if (VECTOR != 0) begin : vectors
        c33_vector unit (
            .clk(clk), .reset(reset),
            .d_load(d_advance), .d_insn(d_insn), .d_prefix(immediate_bits[12:0]),
            .active(x_valid && x_vec), .sample(xs == X_RUN), .dispatch(v_dispatch),
            .source(x_b), .busy(v_busy), .scalar(v_scalar),
            .low(data_low), .store_data(d_line_out), .store_first(v_first), .store_second(v_second),
            .load_done(m_done && m_dest == M_VECTOR), .load_idx(m_idx), .load_shift(m_vshift),
            .load_size(m_vsize), .line(d_line_in));
    end else begin : no_vectors
        assign v_busy = 0;
        assign v_scalar = 0;
        assign d_line_out = 0;
        assign v_first = 0;
        assign v_second = 0;
    end
    // Decode captures operands only on a cycle in which the older stages
    // advance, so the bypass selects can ignore the stall.
    wire w1_bypass = step_ok && w1_select;
    wire w2_bypass = m_valid && m_dest == M_GPR;
    // The transfer in execute leaves the registers unchanged.
    always @(posedge clk) begin
        slot_source <= right_port;
        slot_sampled <= !reset && !take_exc && x_go && slot_check && q_valid[0] &&
                        !m_valid && slot_psr;
    end
    wire y_bypass = y_step && x_valid && y_write;
    // An instruction in execute can depend only on a load still in the
    // memory stage. Both older lanes have written their results.
    assign left_high = w2_bypass && w2_idx == {rd[3:1], 1'b1} ? m_data : left_pair;
    assign right_high = w2_bypass && w2_idx == {rs[3:1], 1'b1} ? m_data : right_pair;
    assign left_value = y_bypass && y_idx == left_index ? y_data :
                             w1_bypass && w1_idx == left_index ? w1_data :
                             w2_bypass && w2_idx == left_index ? m_data : left_port;
    assign right_value = y_bypass && y_idx == right_index ? y_data :
                              w1_bypass && w1_idx == right_index ? w1_data :
                              w2_bypass && w2_idx == right_index ? m_data : right_port;

    // The micro-TLB compares the full VPN even if this guess is
    // wrong. Form the index on each source before forwarding so
    // a cache response doesn't pass through the load extender and
    // register bypass first. Narrow loads rarely supply page bases.
    (* keep = "true" *) wire [5:0] load_page = page_hint(d_rdata);
    wire [5:0] address_page = y_bypass && y_idx == right_index ? page_hint(y_data) :
                               w1_bypass && w1_idx == right_index ? page_hint(w1_data) :
                               w2_bypass && w2_idx == right_index ? load_page : page_hint(right_port);
    wire [31:0] y_next_a = y_bypass && y_idx == other_a ? y_data :
                           w1_bypass && w1_idx == other_a ? w1_data :
                           w2_bypass && w2_idx == other_a ? m_data : other_left;
    wire [31:0] y_next_b = y_bypass && y_idx == other_b ? y_data :
                           w1_bypass && w1_idx == other_b ? w1_data :
                           w2_bypass && w2_idx == other_b ? m_data : other_right;

    // Normally a register can't be read in the cycle its load issues.
    // Decode advances only behind a finishing step, and a step that
    // finishes with a load into a register loads rd.
    wire loads_register = xs == X_RUN ? (x_cls == C_MEM && !x_store && !x_copy && !x_vmem && !(x_postinc && rd == rs)) ||
                                        (x_cls == C_STACK && !push && !special_stack) :
                          xs == X_STACK && !push && !special_stack;
    // Only stall on fields that can be sources. For example, an SP-relative
    // load reads neither GPR, and a register-relative load reads only the
    // base register. A move or sign extension only reads its source.
    // Keep both checks on unrecognized opcodes for extensions like LL/SC.
    // Defined zero-operand instructions, including RET, can follow a
    // load of r0 or r4 without waiting for a register they never read.
    function automatic [1:0] source_mask(input [15:0] word);
        reg [OP_COUNT-1:0] op;
        reg [FORM_COUNT-1:0] form;
        {op, form} = decode_onehot(word);
        source_mask[0] = form[F_R] || (op[OP_INVALID] && word[15:12] != 4'hf) ||
                    ((form[F_R_R] || form[F_R_I]) &&
                     !(op[OP_LD_W] || op[OP_LD_B] || op[OP_LD_UB] || op[OP_LD_H] || op[OP_LD_UH])) ||
                    form[F_LRB_R] || form[F_LRBP_R] || form[F_LSPPIB_R];
        source_mask[1] = form[F_R_R] || form[F_TO_SPECIAL] ||
                    (op[OP_INVALID] && word[15:5] != 11'b0000_0010_111) ||
                    form[F_R_LRB] || form[F_R_LRBP] || form[F_LRB_I] ||
                    form[F_LRB_R] || form[F_LRBP_R];
    endfunction
    // Select the operand mask in parallel with the instruction.
    // A following compare or branch always uses the first mask.
    wire [1:0] d_sources = d_aligned || move_same ? q_sources[0][3:2] :
                           d_cross || move_cross ? q_sources[1][1:0] : q_sources[0][1:0];
    wire reads_rd = d_sources[0];
    wire reads_rs = d_sources[1];
`ifdef VERILATOR
    always @(posedge clk)
        if (!reset && d_valid && d_sources != source_mask(d_insn))
            $fatal(1, "source mask mismatch at %08x", d_pc);
`endif
    wire depends_on_load = x_valid && loads_register &&
                    ((reads_rd && rd == d_indices[3:0]) || (reads_rs && rd == d_indices[7:4]));
    // CMP writes only flags. Take either or both operands directly
    // from the load, with the same extension as a register read.
    // Exclude extended register forms with a different left input.
    assign overlap_compare = PAIR_COMPARE && ext_mode && WIDE_FETCH && depends_on_load &&
                           !d_slot && xs == X_RUN && x_cls == C_MEM &&
                           d_ext_count == 0 && compare_op(primary);
`ifdef VERILATOR
    always @(posedge clk)
        if (!reset && d_valid && overlap_compare && (!d_op[OP_CMP] || d_lhs_b || d_second))
            $fatal(1, "invalid bypass at %08x %04x %04x %b %b %b", d_pc, primary, other, d_op[OP_CMP],d_lhs_b,d_second);
`endif
    wire load_use = depends_on_load && !overlap_compare;
    wire equality_branch = x_insn[12:11] == 3;
    wire expect_eq = x_pred ^ x_insn[9];
    wire expect_order = x_pred ^ !x_insn[10];
    always @(posedge clk) begin
        if (d_advance) begin
            x_late <= overlap_compare || (take_cmp && issue_insn[12:11] != 3);
            x_from_a <= overlap_compare && rd == d_indices[3:0];
            x_from_b <= overlap_compare && rd == d_indices[7:4] && reads_rs;
        end
        late_cmp <= !reset && run_fire && x_late;
        late_branch <= !reset && run_fire && x_late && x_cmp;
        late_a <= x_from_a ? m_data : x_a;
        late_b <= x_from_b ? m_data : alu_rhs;
        check_return <= !reset && fire && overlap_return;
        late_slot <= xs == X_JUMP ? jump_keep : delayed;
        // For an ordered branch, equality satisfies <= but fails <.
        miss_equal <= equality_branch ? !expect_eq : equal_counts != expect_order;
        miss_less <= equality_branch ? expect_eq : !expect_order;
        miss_greater <= equality_branch ? expect_eq : expect_order;
        late_unsigned <= x_insn[12];
        late_pc <= x_pred ? fall_through : x_target;
    end

    // Split the pair instead of stalling the first instruction
    // when a load's destination is an input to the second lane.
    assign other_wait = x_valid && loads_register &&
                        (rd == other_a || (!other_immediate && rd == other_b));
    // Separate decode eligibility from the late memory-port
    // and load-response checks. An empty execute stage can accept
    // an instruction regardless of its previous request fields.
    wire x_empty = xs == X_RUN && !x_valid;
    wire x_free = x_empty || x_finish;
    wire d_kill = take_exc || (x_redir && !x_redir_keep);
    (* keep = "true" *) wire offer = d_valid && (x_empty || (step_ok && finish)) && !load_use;
    (* keep = "true" *) wire issue_ok = offer && !d_kill;
    wire wants_bus = !x_empty && req;
    wire d_consume = offer && advance && !(wants_bus && d_busy);
    assign d_advance = issue_ok && advance && !(wants_bus && d_busy);
`ifdef VERILATOR
    always @(posedge clk)
        if (!reset && (d_consume != (d_valid && x_free && advance && !load_use) ||
                       d_advance != (d_consume && !d_kill)))
            $fatal(1, "bad issue at %08x", x_pc);
`endif

`ifdef VERILATOR
    // What execute did with this cycle, for the board model's profile:
    // 0 ran a step, 1 held a register push or pop, 2 jump, 3 multiply or
    // shift, 4 another sequence, 5 waited for memory, 6 waited for the data
    // port, 7 waited to redirect, 8 empty behind a load, 9 empty with
    // decode empty after a redirect, 10 empty with decode empty otherwise,
    // 11 asleep.
    reg empty_load, empty_redirect;
    always @(posedge clk) begin
        if (x_redir || take_exc)
            empty_redirect <= 1;
        else if (d_advance)
            empty_redirect <= 0;
        empty_load <= d_valid && x_free && advance && load_use;
    end
    wire [3:0] profile_step /* verilator public_flat_rd */ =
        sleeping ? 4'd11 :
        xs == X_RUN && !x_valid ? (empty_load ? 4'd8 : empty_redirect ? 4'd9 : 4'd10) :
        !advance ? 4'd5 :
        req && step_ok && d_busy ? 4'd6 :
        !step_ok ? (xs == X_JUMP ? 4'd2 : 4'd7) :
        xs == X_RUN ? 4'd0 : xs == X_STACK ? 4'd1 : xs == X_JUMP ? 4'd2 :
        xs == X_MUL || xs == X_SHIFT || xs == X_SCALE || xs == X_WAIT_DSP || xs == X_DSP || xs == X_LOW || xs == X_COMPARE ? 4'd3 : 4'd4;
`endif

    // ------------------------------------------------------------------
    // Fetch control
    // ------------------------------------------------------------------
    // A taken cross-fetch pair without a delay slot discards both
    // entries on issue. Keep both words together during a stall.
    wire hold_cross = cross_branch && !d_delayed && d_pred_taken && !q0_done && !d_consume;
    wire d_act = d_valid && !q0_done && !take_exc && !x_redir && !hold_cross;
    wire d_take = d_act && d_pred_taken;
    wire slot_queued = q_valid[1] || (WIDE_FETCH && q_two[0] && !high_branch);
    // The target follows the delay slot. Issue it once the slot is queued
    // or in flight, and otherwise make it the successor of the slot.
    wire a_linear = a_valid && !a_target;
    wire d_issue_target = d_take && (!d_delayed || slot_queued || a_linear);
    wire d_defer_target = d_take && d_delayed && !slot_queued && !a_linear;
    wire d_stop = d_act && d_register_transfer;
    // A speculative fetch can stand in for a decode redirect only if
    // decode requests the very same address. A stale target (including
    // after a context switch or code modification) and its fault are
    // both discarded. pc_n still holds the sequential restart address.
    // A delayed transfer can accept a target if the queue already
    // holds its slot. The slot stays at the front until it issues.
    wire accept_early = !d_delayed || slot_queued;
    wire use_target = EARLY_TARGET && a_target && accept_early;
    // A stalled branch can fill all three entries with the branch,
    // slot and anticipated target. Save the successor for the next
    // request as the queue drains.
    wire slot_in_next = d_delayed && (!q_two[0] || high_branch);
    wire save_successor = a_target && d_take && slot_queued && slot_in_next;
    wire target_match = d_goal == pc_a;
    wire squash_response = take_exc || x_redir || d_stop ||
                           (a_target ? !(d_take && use_target) : d_take && (!d_delayed || slot_queued));
    wire response_ready = i_ready && (!a_target || target_match);
    wire response_ok = a_valid && response_ready && !squash_response;
    wire response_failed = a_valid && !response_ready && !squash_response;
    wire [1:0] q_count = {1'b0, q_valid[0]} + {1'b0, q_valid[1]} + {1'b0, q_valid[2]};
    wire fe_room = {1'b0, q_count} + {2'b0, a_linear} <= 3'd2;

    // Predict two cycles ahead. Register the table lookup separately
    // from the fetch address. The first cycle looks up a candidate by the
    // current decode PC (or the in-flight address during a bubble).
    // The next can issue the fetch. Decode verifies it one cycle later.
    wire [31:0] early_addr;
    wire early_valid;
    if (EARLY_TARGET) begin : targets
        // A block RAM holds the addresses. Register the tag in
        // distributed RAM alongside it to leave time for validation.
        (* ram_style = "block" *) reg [30:0] destinations [0:2047];
        (* ram_style = "distributed" *) reg [9:0] tags [0:2047];
        integer k;
        initial for (k = 0; k < 2048; k = k + 1)
            tags[k] = 0;
        wire [19:1] lookup = d_valid ? d_pc[19:1] : pc_a[19:1];
        wire [10:0] index = {lookup[11] ^ d_valid, lookup[10:1]};
        wire [8:0] tag = {lookup[19:12], d_valid};
        reg [10:0] lookup_index, prev_index, index_q;
        reg [8:0] lookup_tag, prev_tag;
        reg [40:0] entry, entry_q;
        reg update, prev_valid, lookup_valid;
        always @(posedge clk) begin
            entry <= {tags[index], destinations[index]};
            lookup_index <= index;
            lookup_tag <= tag;
            lookup_valid <= !reset && (d_valid || a_valid);
            prev_valid <= lookup_valid && !a_target;
            prev_index <= lookup_index;
            prev_tag <= lookup_tag;
            update <= !reset && prev_valid && ((d_act && (d_direct || cross_branch) && accept_early) ||
                     (a_target && !d_take && !take_exc && !x_redir));
            index_q <= prev_index;
            entry_q <= {d_take, prev_tag, d_goal[31:1]};
            if (update) begin
                tags[index_q] <= entry_q[40:31];
                destinations[index_q] <= entry_q[30:0];
            end
        end
        assign early_valid = lookup_valid && entry[40] && entry[39:31] == lookup_tag;
        assign early_addr = {entry[30:0], 1'b0};
    end else begin : no_targets
        assign early_valid = 0;
        assign early_addr = 0;
    end
    wire early_try = early_valid && !a_target && !nn_valid && !a_single &&
                     (q_two[0] || q_valid[1] || a_valid) && !(d_valid && !q0_done && d_pred_taken);
    wire early_issue = early_try && !x_redir;
    // The address is unused in a cycle that takes an exception.
    wire d_issue_select = d_valid && !q0_done && d_pred_taken && (!d_delayed || slot_queued || a_linear);
    assign i_addr = (run_select || jump_redir || slot_prefix_select || late_miss) ? x_redir_target :
                    d_issue_select ? (use_target ? target_next : d_goal) :
                    early_try ? early_addr : pc_n;
    // A prefix gives a long branch's displacement a cycle early.
    // When it trails an ordinary instruction, use its own PC and
    // immediate. The estimate only matters if the next instruction
    // actually consumes the prefix as a branch. A missed translation
    // retries through pc_n with the exact page index.
    reg [3:0] prefix_page;
    always @(posedge clk)
        if (d_advance)
            prefix_page <= !prefix_head ?
                (q_two[0] ? d_pc[15:12] : q_pc[1][15:12]) + other[6:3] + {3'b0, other[2]} :
                issue_pc[15:12] + d_insn[6:3] + {3'b0, d_insn[2]};
    wire hint_branch = d_valid && !q0_done && q_branch[0][2] && d_ext_count != 0;
    wire hint_return = d_valid && !q0_done && d_ret;
    wire [3:0] run_page = !x_direct ? x_a[15:12] : x_pred ? x_pc[15:12] : x_target[15:12];
    // Don't wait for a full-width register comparison to address
    // the instruction TLB. On a fused compare use the same hint as
    // for a correct prediction. Recovery across pages can retry with
    // the exact index, just as for a short predicted branch.
    // Predict using registered flags. A comparison forwarded from
    // a load can change the decision, in which case the instruction
    // TLB checks the full VPN and may retry on the new page.
    wire flag_taken = x_insn[12:11] == 3 ? x_insn[10] || (psr_q[Z] ^ x_insn[9]) :
                      x_insn[12:11] == 0 || flag_order == x_insn[10];
    wire hint_redirect = x_issued && xs == X_RUN && transfer && !x_cmp && !x_redir_done &&
                         (!needs_slot || q_valid[0]) && (!x_direct || flag_taken != x_pred);
    // Prefer the in-flight target's page to an estimate from a
    // prefix. Decode still verifies the full target address.
    // Load-dependent branches also use the predicted page until
    // recovery. Use x_issued here so a late annulment can't drive
    // the TLB read port. A stale guess costs a retry on a page change.
    wire hint_slot = x_issued && xs == X_RUN && x_slot && x_op[OP_EXT] && !x_redir_done;
    assign i_hint = hint_slot ? x_pc[15:12] : jump_redir ? tmp_pc[15:12] :
                    hint_redirect ? run_page : hint_return ? ras_value[15:12] :
                    a_target ? pc_a[15:12] : hint_branch ? prefix_page :
                    early_try ? early_addr[15:12] : pc_n[15:12];
    assign i_req = !reset && !take_exc && !d_stop && !save_successor &&
                   (x_redir || d_issue_target || (!hold_cross && !fe_wait && (fe_room || early_try)));

    reg [2:0] v;
    wire fetched_return = i_rdata[15:9] == 7'b0000011 && i_rdata[7:0] == 8'h40;
    wire fetched_call = i_rdata[15:9] == 7'b0001110 || (i_rdata[15:9] == 7'b0000011 && i_rdata[7:4] == 4'h0);
    // A faulting fetch is queued as a nop that raises the fault in execute.
    wire [22:0] fetched_word = i_fault ? {i_cause, 1'b1, 18'b0} :
                               {5'b0, fetched_call, fetched_return, i_rdata};
    wire upper_return = i_upper[15:9] == 7'b0000011 && i_upper[7:0] == 8'h40;
    wire upper_call = i_upper[15:9] == 7'b0001110 ||
                      (i_upper[15:9] == 7'b0000011 && i_upper[7:4] == 4'h0);
    wire [22:0] fetched_upper = i_fault ? {i_cause, 1'b1, 18'b0} :
                                {5'b0, upper_call, upper_return, i_upper};
    wire prefix_lo = i_rdata[15:13] == 3'b110;
    wire consumer_hi = ext_consumer(i_upper);
    wire prefix_hi = i_upper[15:13] == 3'b110;
    wire high_prefix = pc_a[1] && prefix_lo && !i_fault;
    wire low_consumer = ext_consumer(i_rdata) && !i_fault;
    function automatic compare_op(input [15:0] word);
        compare_op = word[15:8] == 8'h2a || word[15:10] == 6'b011010;
    endfunction
    // AND also produces Z, while writing its destination. Only pair it
    // with an equality branch. A load-dependent AND still interlocks.
    function automatic mask_op(input [15:0] word);
        mask_op = word[15:8] == 8'h32 || word[15:10] == 6'b011100;
    endfunction
    function automatic branch_partner(input [15:0] word);
        branch_partner = compare_op(word) || mask_op(word) || mem_op(word);
    endfunction
    wire cmp_lo = compare_op(i_rdata) && !i_fault;
    wire mask_lo = mask_op(i_rdata) && !i_fault;
    wire mem_lo = mem_op(i_rdata) && !i_fault;
    // Ordinary loads, stores, ALU operations and shifts cannot fail
    // the slot privilege check. A data fault is handled in the slot.
    function automatic simple_slot(input [15:0] word);
        simple_slot = word[15:13] == 3'b001 || word[15:14] == 2'b01 ||
                      word[15:13] == 3'b100 || word == 0;
    endfunction
    function automatic conditional_op(input [15:0] word);
        conditional_op = word[15:13] == 0 && word[12:11] != 0 && word[12:10] != 3'b111;
    endfunction
    wire test_hi = conditional_op(i_upper);
    wire test_lo = conditional_op(i_rdata) && !i_fault &&
                   (!i_rdata[8] || simple_slot(i_upper));
    wire slot_ok = !i_fault && simple_slot(i_rdata);
    wire [1:0] fetched_privilege = slot_permissions(fetched_word[15:0]);
    wire [SNAP_BITS-1:0] fetched_history;
    function automatic move_consumer(input [15:0] word);
        // add, sub, and, or and xor, then shifts and rotates.
        casez (word[15:8])
            8'h22, 8'h26, 8'h32, 8'h36, 8'h3a,
            8'b01100???, 8'b011100??, 8'b011101??, 8'b011110??,
            8'h23, 8'h27, 8'h2b, 8'h2f, 8'h33, 8'h37,
            8'b10001?0?, 8'b1001??0?: move_consumer = 1;
            default: move_consumer = 0;
        endcase
    endfunction
    wire move_pair = PAIR_MOVE && !i_fault && i_rdata[15:8] == 8'h2e &&
                     i_rdata[3:0] == i_upper[3:0] && move_consumer(i_upper);
    wire branch_pair = PAIR_BRANCH && prefix_lo && !i_fault && i_upper[15:13] == 3'b000 &&
                       i_upper[12:11] != 0;
    wire [7:0] eligible = {branch_pair, PAIR_MOVE && !i_fault && move_consumer(i_rdata), move_pair,
                           PAIR_COMPARE && test_lo,
                           PAIR_COMPARE && (cmp_lo || mask_lo || mem_lo) && pc_a[1],
                           PAIR_COMPARE && test_hi &&
                              (cmp_lo || (mask_lo && i_upper[12:11] == 3) || (mem_lo && !i_upper[8])),
                           prefix_lo && !i_fault ? {consumer_hi, prefix_hi} : 2'b00};
    wire [3:0] fetched_sources = {source_mask(fetched_upper[15:0]), source_mask(fetched_word[15:0])};
    wire [7:0] indices = prefix_lo ? i_upper[7:0] : i_rdata[7:0];
    function automatic [2:0] predict_bits(input [15:0] word);
        predict_bits = {word[15:13] == 3'b000 && word[12:11] != 2'b00,
                        word[12:10] == 3'b111, word[8]};
    endfunction
    wire [2:0] fetched_branch = predict_bits(fetched_word[15:0]);
    wire resolved_branch = run_fire && (x_cls == C_BRANCH || x_mem_branch) &&
                           x_direct && x_insn[12:10] != 3'b111;
    if (BRANCH_HISTORY) begin : history
        // A PC counter learns simple biases. A second counter
        // distinguishes paths into the same branch by XORing the
        // recent outcomes into the PC (gshare). A chooser learns
        // which prediction to trust when the two disagree. Both
        // counters predict disagreement with the displacement sign.
        // Read the four counters in parallel with the instruction
        // word. Every valid pc_a is the previous cycle's i_addr.
        localparam BIAS_BITS = 14, PATH_BITS = 14;
        localparam [COUNT_BITS-1:0] WEAK = {1'b0, {(COUNT_BITS-1){1'b1}}};
        typedef reg [COUNT_BITS-1:0] counter_t;
        typedef reg [2*COUNT_BITS-1:0] bias_t;
        (* ram_style = "block" *) bias_t even [0:(1<<BIAS_BITS)-1], odd [0:(1<<BIAS_BITS)-1];
        (* ram_style = "block" *) counter_t g_even [0:(1<<PATH_BITS)-1], g_odd [0:(1<<PATH_BITS)-1];
        reg [9:0] past, pattern, fetched_past;
        integer k;
        initial begin
            for (k = 0; k < (1<<BIAS_BITS); k = k + 1) begin
                even[k] = {WEAK, WEAK};
                odd[k] = {WEAK, WEAK};
            end
            for (k = 0; k < (1<<PATH_BITS); k = k + 1) begin
                g_even[k] = WEAK;
                g_odd[k] = WEAK;
            end
        end
        function automatic [BIAS_BITS-1:0] bias_index(input [31:0] addr);
            bias_index = addr[2 +: BIAS_BITS] ^ addr[2+BIAS_BITS +: BIAS_BITS];
        endfunction
        function automatic [PATH_BITS-1:0] path_index(input [31:0] addr, input [9:0] path);
            path_index = addr[2 +: PATH_BITS] ^ addr[3+PATH_BITS +: PATH_BITS] ^ {path, 4'b0};
        endfunction
        function automatic [PRED_BITS-1:0] predict(input bias_t b, input counter_t global_count);
            predict = {b[2*COUNT_BITS-1] ? global_count[COUNT_BITS-1] : b[COUNT_BITS-1], global_count, b};
        endfunction
        function automatic counter_t train(input counter_t count, input up);
            train = up ? (&count ? count : count + 1'b1) :
                         (|count ? count - 1'b1 : count);
        endfunction

        wire [BIAS_BITS-1:0] bias = bias_index(i_addr);
        wire [PATH_BITS-1:0] path = path_index(i_addr, past);
        bias_t bias_odd, bias_even;
        counter_t path_odd, path_even;
        always @(posedge clk) begin
            fetched_past <= past;
            bias_odd <= odd[bias];
            bias_even <= even[bias];
            path_odd <= g_odd[path];
            path_even <= g_even[path];
        end
        assign fetched_history = {fetched_past, predict(bias_odd, path_odd),
                                                predict(bias_even, path_even)};
        // Train at the same indices the fetch used, even if older
        // branches have retired since. A read/write collision can
        // only change a prediction.
        reg [STATE_BITS-1:0] state_q;
        reg backward, update;
        reg [BIAS_BITS+1:1] index_q;
        reg [PATH_BITS-1:0] path_q;
        // Precompute both updates. A paired compare may
        // resolve one clock after it retires, reversing the training
        // decision. Correct the newest history bit on the same edge
        // that annuls the mispredicted path.
        function automatic [STATE_BITS-1:0] trained(input [STATE_BITS-1:0] old, input outcome);
            counter_t path_count, choice, pc_count;
            begin
                {path_count, choice, pc_count} = old;
                if (path_count[COUNT_BITS-1] != pc_count[COUNT_BITS-1])
                    choice = train(choice, path_count[COUNT_BITS-1] == outcome);
                trained = {train(path_count, outcome), choice, train(pc_count, outcome)};
            end
        endfunction
        reg [STATE_BITS-1:0] next_q, opposite_q;
        wire [STATE_BITS-1:0] result = late_miss ? opposite_q : next_q;
        always @(posedge clk) begin
            if (d_advance) begin
                state_q <= cross_branch ? q_history[1][STATE_BITS-1:0] : d_history[STATE_BITS-1:0];
                pattern <= cross_branch ? q_history[1][SNAP_BITS-1 -: 10] : q_history[0][SNAP_BITS-1 -: 10];
                backward <= cross_branch ? cross_high[22] : d_backward;
            end
            if (reset)
                past <= 0;
            else if (resolved_branch)
                past <= {past[8:0], branch_taken};
            else if (late_miss)
                past[0] <= !past[0];
            update <= !reset && resolved_branch;
            index_q <= {bias_index(x_pc), x_pc[1]};
            path_q <= path_index(x_pc, pattern);
            next_q <= trained(state_q, branch_taken != backward);
            opposite_q <= trained(state_q, branch_taken == backward);
            if (update && index_q[1]) begin
                odd[index_q[BIAS_BITS+1:2]] <= result[2*COUNT_BITS-1:0];
                g_odd[path_q] <= result[STATE_BITS-1 -: COUNT_BITS];
            end
            if (update && !index_q[1]) begin
                even[index_q[BIAS_BITS+1:2]] <= result[2*COUNT_BITS-1:0];
                g_even[path_q] <= result[STATE_BITS-1 -: COUNT_BITS];
            end
        end
    end else begin : static_history
        assign fetched_history = 0;
    end
    wire two = WIDE_FETCH && !pc_a[1] && !a_single && !(d_take && d_delayed && !a_target);
    wire [31:0] sequential_pc = WIDE_FETCH ? {i_addr[31:2] + 30'd1, 2'b00} : i_addr + 32'd2;
    reg [2:0] halves;
    // Redirects discard entries on the right. Move the payloads as if
    // every fetch succeeded and apply squashes only to the valid bits.
    // A surviving entry either stays put or comes from its right-hand
    // neighbor. An empty neighbor supplies the incoming fetch instead.
    // This keeps exceptions and tag hits off the wide queue enables.
    // Bypass discarded payloads with the anticipated target. The
    // comparison only qualifies the response's valid bit.
    wire replace_tail = a_target && !q0_done && d_pred_taken && accept_early && !hold_cross;
    wire use_upper = WIDE_FETCH && q_two[0] && !take_two && !(replace_tail && !d_delayed);
    wire keep_slot = slot_in_next && !(d_consume && d_second);
    wire [2:0] keep_next = q_valid & { !replace_tail, !replace_tail || keep_slot, 1'b1 };
`ifdef VERILATOR
    always @(posedge clk) begin
        if (!reset && d_valid && d_xvalid != (ext_mode && d_op[OP_INVALID] && immediate_count == 0))
            $fatal(1, "prefix changed extension decode at %08x", d_pc);
        if (!reset && x_go && slot_check && d_valid && (d_pair || take_branch || d_move || d_second || d_trailing))
            $fatal(1, "paired delay slot at %08x", d_pc);
    end
    always @(posedge clk)
        if (!reset && d_advance && take_next &&
            (!q_valid[1] || q_two[0] || q_pc[1] != d_pc + 2 || q_insn[1][18]))
            $fatal(1, "nonsequential instruction pair");
    always @(posedge clk) begin
        if (!reset && d_advance && (long_branch || long_cross) &&
            (!d_pair || first[15:13] != 3'b110 || !d_form[F_I] ||
             !(d_cls == C_BRANCH || d_cls == C_CALL) || issue_pc != d_pc + 2 ||
             d_call != (d_cls == C_CALL) || d_delayed != d_insn[8]))
            $fatal(1, "invalid paired transfer at %08x", d_pc);
        if (!reset && d_advance && take_mem_branch &&
            (d_cls != C_MEM || d_width == 3 || !conditional_op(issue_insn) ||
             issue_insn[8] || d_pair || d_slot || d_move || d_second || d_trailing ||
             d_ext_count != 0 || issue_pc != d_pc + 2 || q_insn[0][18] ||
             (q_two[0] ? q_upper[0][18] : q_insn[1][18])))
            $fatal(1, "invalid memory and branch pair at %08x", d_pc);
        if (!reset && d_advance && take_cmp &&
            ((!(d_op[OP_CMP] && d_flag == FL_ARITH && !d_wr1) &&
              !(d_op[OP_AND] && d_flag == FL_LOGIC && d_wr1 && issue_insn[12:11] == 3)) ||
             d_pair || d_slot))
            $fatal(1, "invalid cmp pair at %08x", d_pc);
        if (!reset && run_fire && x_carry && carry_in != psr[C])
            $fatal(1, "stale arithmetic carry at %08x", x_pc);
        if (!reset && run_fire && x_late && (!x_cmp || x_insn[12:11] == 3) &&
            (!x_op[OP_CMP] || !m_done || m_dest != M_GPR || (!x_from_a && !x_from_b) ||
             (x_cmp && delayed && !d_advance)))
            $fatal(1, "invalid load compare at %08x", x_pc);
        if (!reset && run_fire && x_late && x_cmp &&
            (!conditional_op(x_insn) || (delayed && !d_advance)))
            $fatal(1, "invalid fused comparison at %08x", x_pc);
        if (!reset && fire && overlap_return && (!m_done || (jump_keep && !d_advance)))
            $fatal(1, "unfinished return at %08x", x_pc);
        if (!reset && (late_miss || return_miss) && x_valid && (!x_slot || transfer || x_op[OP_EXT]))
            $fatal(1, "wrong-path instruction at %08x", x_pc);
        if (!reset && x_go && x_cmp && !x_late &&
            (!x_direct || x_insn[15:10] != 6'b000110 ||
             (delayed && (!q_valid[0] || slot_invalid || !d_slot)) ||
             (x_op[OP_AND] && (!w1_select || w1_idx != x_prefix[3:0] || w1_data != (x_a & alu_rhs))) ||
             cmp_taken != ((x_op[OP_AND] ? logic_result == 0 : x_a == alu_rhs) ^ x_insn[9])))
            $fatal(1, "bad cmp branch at %08x", x_pc);
    end
    always @(posedge clk)
        if (!reset && WIDE_FETCH && d_valid && !d_op[OP_EXT] && !q_insn[0][18] &&
                !d_move && d_insn[7:0] != d_indices)
            $fatal(1, "register selection mismatch");
    always @(posedge clk)
        if (!reset && d_advance && d_move &&
            (first[15:8] != 8'h2e || first[3:0] != d_insn[3:0] ||
             d_slot || d_pair || take_branch || immediate_count != 0 ||
             !((d_cls == C_SIMPLE && d_wr1) || d_cls == C_SHIFT) ||
             !(d_form[F_R_R] || d_form[F_R_I]) || d_indices[3:0] != first[7:4] ||
             (d_form[F_R_R] && d_indices[7:4] !=
                 (d_insn[7:4] == first[3:0] ? first[7:4] : d_insn[7:4]))))
            $fatal(1, "invalid paired move at %08x", d_pc);
`endif
    // A killed decode clears all valid bits and squashes the incoming
    // response. Keep that late decision off the payload enables.
    wire shift_queue = d_consume && !use_upper;
    integer i;
    always @(posedge clk) begin
        for (i = 0; i < 2; i = i + 1) begin
            if (shift_queue || !q_valid[i] || (i == 1 && replace_tail && !keep_slot)) begin
                q_branch[i] <= keep_next[i+1] ? q_branch[i+1] : fetched_branch;
                q_history[i] <= keep_next[i+1] ? q_history[i+1] : fetched_history;
                q_pc[i] <= keep_next[i+1] ? q_pc[i+1] : pc_a;
                q_insn[i] <= keep_next[i+1] ? q_insn[i+1] : fetched_word;
                q_sources[i] <= keep_next[i+1] ? q_sources[i+1] : fetched_sources;
                q_indices[i] <= keep_next[i+1] ? q_indices[i+1] : indices;
                q_eligible[i] <= keep_next[i+1] ? q_eligible[i+1] : eligible;
                q_high_prefix[i] <= keep_next[i+1] ? q_high_prefix[i+1] : high_prefix;
                q_low_consumer[i] <= keep_next[i+1] ? q_low_consumer[i+1] : low_consumer;
                q_privilege[i] <= keep_next[i+1] ? q_privilege[i+1] : fetched_privilege;
                q_slot_ok[i] <= keep_next[i+1] ? q_slot_ok[i+1] : slot_ok;
                q_upper[i] <= keep_next[i+1] ? q_upper[i+1] : fetched_upper;
            end
        end
        if (shift_queue || !q_valid[2] || replace_tail) begin
            q_pc[2] <= pc_a;
            q_branch[2] <= fetched_branch;
            q_history[2] <= fetched_history;
            q_insn[2] <= fetched_word;
            q_upper[2] <= fetched_upper;
            q_sources[2] <= fetched_sources;
            q_indices[2] <= indices;
            q_eligible[2] <= eligible;
            q_high_prefix[2] <= high_prefix;
            q_low_consumer[2] <= low_consumer;
            q_privilege[2] <= fetched_privilege;
            q_slot_ok[2] <= slot_ok;
        end
        if (d_consume && use_upper) begin
            q_pc[0][1] <= 1;
            q_insn[0] <= q_upper[0];
            q_privilege[0] <= slot_permissions(q_upper[0][15:0]);
            q_branch[0] <= predict_bits(q_upper[0][15:0]);
            q_indices[0] <= q_upper[0][7:0];
            q_sources[0][1:0] <= q_sources[0][3:2];
            q_high_prefix[0] <= q_upper[0][15:13] == 3'b110;
            q_eligible[0][3] <= PAIR_COMPARE && branch_partner(q_upper[0][15:0]);
        end else if (d_consume && take_next && !(replace_tail && !keep_slot)) begin
            q_pc[0][1] <= 1;
            q_insn[0] <= q_upper[1];
            q_privilege[0] <= slot_permissions(q_upper[1][15:0]);
            q_branch[0] <= predict_bits(q_upper[1][15:0]);
            q_indices[0] <= q_upper[1][7:0];
            q_sources[0][1:0] <= q_sources[1][3:2];
            q_high_prefix[0] <= q_upper[1][15:13] == 3'b110;
            q_eligible[0][3] <= PAIR_COMPARE && branch_partner(q_upper[1][15:0]);
        end
    end

    always @(posedge clk) begin
        if (reset) begin
            a_valid <= 0;
            a_target <= 0;
            nn_valid <= 0;
            fe_wait <= 1;
            pc_a <= 0;
            pc_n <= 0;
            q_valid <= 0;
            q_two <= 0;
            a_single <= 0;
            retry_single <= 0;
            q0_done <= 0;
            q0_pred <= 0;
            ras_top <= 0;
            ras_count <= 0;
        end else begin
            // A retry records i_addr. A deferred branch target always
            // arrives with an empty request slot. Both leave a_valid
            // clear while nn_valid holds the saved address for pc_n.
            // Write speculative values while the slot is busy to keep
            // the response and stop decisions off the wide enable.
            if (a_valid || d_defer_target)
                pc_nn <= d_defer_target ? d_goal : early_issue ? pc_n : i_addr;
            a_target <= 0;
            if (take_exc || d_stop) begin
                a_valid <= 0;
                nn_valid <= 0;
                fe_wait <= 1;
            end else if (response_failed) begin
                a_valid <= 0;
                // A target mismatch retries the real target as a miss.
                // Keep the full-width comparison off the address bus.
                pc_n <= a_target ? d_goal : pc_a;
                retry_single <= a_single || (d_take && d_delayed);
                nn_valid <= !a_target;
            end else begin
                if (x_redir)
                    fe_wait <= 0;
                a_valid <= i_req;
                if (i_req) begin
                    pc_a <= i_addr;
                    a_target <= early_issue;
                    target_next <= sequential_pc;
                    a_single <= slot_prefix_redirect ||
                                (!(x_redir || d_issue_target) && (d_defer_target || (nn_valid && retry_single)));
                    pc_n <= slot_prefix_redirect ? delay_target : x_redir || d_issue_target ? sequential_pc :
                            d_defer_target ? d_goal : nn_valid ? pc_nn :
                            early_issue ? pc_n : sequential_pc;
                    nn_valid <= 0;
                end else if (save_successor) begin
                    pc_n <= target_next;
                    nn_valid <= 0;
                end else if (d_defer_target) begin
                    retry_single <= 1;
                    nn_valid <= 1;
                end
            end

            v = q_valid;
            halves = q_two;
            if (take_exc)
                v = 0;
            else if (x_redir || d_stop || (d_take && !d_delayed)) begin
                v = !x_redir || x_redir_keep ? {2'b0, v[0]} : 3'b0;
                // Keep a stalled branch with its compare or prefix.
                halves = {2'b00, d_take && high_branch};
            end else if (d_take && slot_queued) begin
                v[2] = 0;
                if ((WIDE_FETCH && halves[0] && !high_branch) || (d_advance && d_second))
                    v[1] = 0;
                // A stalled pair across fetches still needs both
                // halves of the next fetch, the branch and its slot.
                halves[1] = cross_branch;
            end
            if (d_advance && WIDE_FETCH && halves[0] && !take_two) begin
                halves[0] = 0;
            end else if (d_advance) begin
                halves = {1'b0, halves[2:1]};
                if (take_next)
                    halves[0] = 0;
                v = {1'b0, v[2:1]};
            end
            if (response_ok) begin
                if (!v[0])
                    halves[0] = two;
                else if (!v[1])
                    halves[1] = two;
                else
                    halves[2] = two;
                v = {v[1:0], 1'b1};
            end
            q_valid <= v;
            q_two <= WIDE_FETCH ? halves & v : 3'b0;

            if (d_advance || take_exc || (x_redir && !x_redir_keep))
                q0_done <= 0;
            else if (d_act)
                q0_done <= 1;
            if (d_act)
                q0_pred <= d_pred_taken;
            if (d_act) begin
                q0_goal <= ras_value;
                if (d_call) begin
                    ras[ras_top + 4'd1] <= (long_cross ? q_pc[1] : branch_pc) +
                                           (d_delayed ? 32'd4 : 32'd2);
                    ras_top <= ras_top + 4'd1;
                    if (!ras_count[4])
                        ras_count <= ras_count + 5'd1;
                end else if (d_ret_pred) begin
                    ras_top <= ras_top - 4'd1;
                    ras_count <= ras_count - 5'd1;
                end
            end
        end
    end

    // ------------------------------------------------------------------
    // Pipeline and architectural state
    // ------------------------------------------------------------------
    task automatic trace_finish(input [31:0] target, input use_delay_slot);
        begin
            pc_q <= delay_pending ? delay_target : use_delay_slot ? x_pc + 32'd2 : target;
            delay_target_q <= target;
            delay_pending <= !delay_pending && use_delay_slot;
            ext_count <= 0;
        end
    endtask

    always @(posedge clk) begin
        if (reset) begin
            psr_q <= 0;
            sp <= 0;
            alr_q <= 0;
            ahr_q <= 0;
            mul_low <= 0;
            mul_high <= 0;
            ttbr <= {RESET_TTBR[31:10], 10'b0};
            idir <= 32'h0600_0000;
            sp_initialized <= 0;
            debug_mode <= 0;
            nmi_active <= 0;
            nmi_previous <= 0;
            nmi_pending <= 0;
            pc_q <= 0;
            delay_pending <= 0;
            delay_target_q <= 0;
            ext_count <= 0;
            d_ext_count <= 0;
            d_ext_bits <= 0;
            d_slot <= 0;
            x_issued <= 0;
            x_redir_done <= 0;
            xs_q <= X_RESET[4:0];
            stack_reg <= 0;
            tmp_pc <= 0;
            tmp_d <= 0;
            jump_keep <= 0;
            in_exception <= 0;
            exc_vector <= 0;
            ret_predicted <= 0;
            irq_above <= 0;
            irq_hold <= 0;
            ag_base <= B_PHYS;
            slot_hint <= page_hint(RESET_VECTOR);
            ag_access <= ACC_LOAD;
            ag_offset <= RESET_VECTOR;
            exc_return <= 0;
            exc_irq <= 0;
            exc_level <= 0;
            ext_mode_q <= extended;
            sp_other <= 0;
            ptbr <= 0;
            far <= 0;
            fsr <= 0;
            mmucr <= 0;
            tp <= 0;
            resv_valid <= 0;
            resv_line <= 0;
            double_fault <= 0;
            df_pc <= 0;
            df_psr <= 0;
            df_address <= 0;
            df_vector <= 0;
            df_stage <= 0;
            m_valid <= 0;
            m_dest <= M_NONE;
            sleeping <= 0;
            fault <= 0;
            irq_ack <= 0;
            retire_valid <= 0;
            retire_pair <= 0;
            retire_pc <= 0;
            retire_insn <= 0;
            retire_prefix <= 0;
            x_pair <= 0;
            x_second <= 0;
            x_trailing <= 0;
            x_cmp <= 0;
            x_mem_branch <= 0;
        end else begin
            retire_valid <= 0;
            retire_pair <= 0;
            irq_ack <= 0;
            if (resv_lost)
                resv_valid <= 0;
            if (late_cmp)
                psr_q[3:0] <= late_flags;
            if (late_miss && !late_slot)
                pc_q <= late_pc;
            if (late_miss)
                delay_target_q <= late_pc;
            irq_above <= irq_valid && irq_level > psr[11:8];
            irq_vector_q <= irq_vector;
            irq_level_q <= irq_level;
            irq_hold <= fire && ((xs == X_RUN && x_cls == C_SIMPLE && x_form[F_TO_SPECIAL]) ||
                                 xs == X_RETI2 || xs == X_EXC2);
            nmi_previous <= nmi;
            if (nmi_arrived)
                nmi_pending <= 1;
            if (sleeping && (wake || irq_valid || nmi_pending))
                sleeping <= 0;
            mul_low <= 0;
            mul_high <= 0;
            if (mul_low)
                alr_q <= mul_q[31:0];
            if (mul_high)
                ahr_q <= mul_q[63:32];
            mul_q <= product;
            shift_q <= shift_result;
            // Try the shortcut for one clock. If held, retry the
            // ordinary head read. A successful step sets its own
            // offset below, as does entry to an exception.
            if (x_reuse)
                ag_offset[3:0] <= 0;

            // Both source fragments and the destination must have a
            // line interface. Byte fallback starts after a store probe.
            if (fire) begin
                copy_bank <= next_line_addr[31:28];
                copy_line <= !split_line && (xs == X_RUN || (xs == X_COPY_TAIL && copy_line));
                copy_bytes <= xs == X_COPY_READ;
                if (xs == X_RUN)
                    byte_pos <= 0;
                else if (xs == X_COPY_READ)
                    byte_pos <= byte_pos + 1'b1;
            end
            // Memory stage
            if (issue && !d_probe) begin
                m_valid <= 1;
                m_dest <= req_dest;
                m_idx <= req_idx;
                m_whole <= req_size != BYTE && req_size != HALF;
                m_middle <= req_size != BYTE;
                m_sign_byte <= req_signed && req_size == BYTE;
                m_sign_half <= req_signed && req_size == HALF;
                // The second line arrives merged, with the first byte in place.
                m_vshift <= xs == X_RUN ? data_low : 4'd0;
                m_vsize <= x_vlast[3] ? 2'd0 : x_vlast[2] ? 2'd1 : 2'd2;
`ifdef VERILATOR
                m_size <= req_size;
                m_signed <= req_signed;
`endif
            end else if (advance) begin
                m_valid <= 0;
            end
            if (m_done) begin
                case (m_dest)
                    M_ALR: alr_q <= d_rdata;
                    M_AHR: ahr_q <= d_rdata;
                    M_PC: begin
                        tmp_pc <= return_pc;
                        ret_predicted <= x_valid && x_cls == C_RET && x_pred && !in_exception;
                        for (int i = 0; i < 4; i++)
                            ret_match[i] <= return_pc[i*8 +: 8] == x_target[i*8 +: 8];
                    end
                    M_TMP: tmp_d <= d_rdata;
                    // The first bytes of the second line follow the last
                    // bytes of the first one.
                    M_JOIN: if (EXTENDED) begin
                        case (split_low)
                            1: tmp_d[31:24] <= d_rdata[7:0];
                            2: tmp_d[31:16] <= d_rdata[15:0];
                            default: tmp_d[31:8] <= d_rdata[23:0];
                        endcase
                    end
                    default: begin end
                endcase
            end

            // Execute
            if (run_redir || slot_prefix_redirect)
                x_redir_done <= 1;
            if (take_exc) begin
                xs_q <= X_EXC0[4:0];
                // The interrupted instruction cannot use its operands
                // again. Keep the supervisor stack base in x_b for
                // both frame probes and both writes.
                if (EXTENDED)
                    x_b <= user ? sp_other : sp;
                ret_predicted <= 0;
                ag_base <= B_PHYS;
                slot_hint <= page_hint(ttbr);
                ag_access <= ACC_LOAD;
                ag_offset <= {ttbr[31:10], exc_vector_next, 2'b0};
                exc_vector <= exc_vector_next;
                in_exception <= 1;
                jump_keep <= 0;
                exc_irq <= take_irq;
                exc_level <= irq_level_q;
                if (take_nmi) begin
                    nmi_pending <= 0;
                    nmi_active <= 1;
                    exc_return <= interrupt_pc;
                    x_issued <= 0;
                end else if (take_irq) begin
                    irq_ack <= 1;
                    exc_return <= interrupt_pc;
                    x_issued <= 0;
                end else if (EXTENDED && !split_fault && (late_fault || x_ifault || x_privileged || x_disabled ||
                                          (x_cls != C_EXC && !misaligned))) begin
                    // A page fault or privilege violation restarts the
                    // instruction from the first prefix, or a delayed
                    // transfer whose slot faults from the transfer.
                    exc_return <= unit_start;
                    if (late_fault || (!x_ifault && !x_privileged && !x_disabled && run_fault)) begin
                        far <= {d_addr[31:12], stack_probe_now ? stack_fault_offset : d_addr[11:0]};
                        fsr <= {d_user, d_access, fault_cause_q};
                    end else if (x_ifault) begin
                        far <= x_pc;
                        fsr <= {user, ACC_FETCH, x_icause};
                    end else if (x_privileged) begin
                        far <= x_pc;
                        fsr <= {1'b1, 2'b00, CAUSE_PRIVILEGED};
                    end else if (x_disabled) begin
                        far <= x_pc;
                        fsr <= {user, 2'b00, CAUSE_VECTOR};
                    end else begin
                        far <= q_pc[0];
                        fsr <= q_insn[0][18] ? {user, ACC_FETCH, q_insn[0][22:19]} :
                                               {1'b1, 2'b00, CAUSE_PRIVILEGED};
                    end
                end else if (misaligned || split_fault) begin
                    exc_return <= x_mem_branch ? unit_start : x_pc;
                end else if (x_exc == E_PREFIX) begin
                    exc_return <= x_pc - 32'd4;
                end else if (x_exc == E_INT) begin
                    exc_return <= x_pc + 32'd2;
                end else begin
                    idir[15:0] <= x_insn;
                    exc_return <= x_pc + 32'd2;
                end
            end else if (x_exec && x_cls == C_FAULT) begin
                fault <= 1;
                xs_q <= X_STOP[4:0];
            end else if (fire) begin
                xs_q <= xs_next[4:0];
                ag_access <= follow_access;
                // A bit operation writes the same byte it just read.
                if (!(xs == X_RUN && x_cls == C_BIT)) begin
                    ag_base <= step_base;
                    slot_hint <= step_base == B_HANDLER ? page_hint(tmp_pc) :
                                 page_hint(step_base == B_XB ? x_b : sp) ^ offset_hint(step_offset);
                    ag_offset <= step_offset;
                end
                case (xs)
                    X_RUN: case (x_cls)
                        C_SIMPLE, C_BRANCH: begin
                            if (x_flag == FL_ARITH)
                                psr_q[3:0] <= {arithmetic_carry, overflow,
                                            arithmetic_result[31:0] == 0, arithmetic_result[31]};
                            if (x_flag == FL_LOGIC) begin
                                psr_q[N] <= logic_result[31];
                                psr_q[Z] <= logic_result == 0;
                                psr_q[V] <= 1'b0;
                            end
                            if (x_form[F_TO_SPECIAL]) begin
                                case (rd)
                                    // ld.w %psr leaves U alone (MMU.md 3.1).
                                    0: psr_q <= (x_b & PSR_MASK) | (psr & 32'h0000_1000) |
                                                (32'((user ? psr[VE] : x_b[VE]) && VECTOR != 0 && ext_mode) << VE);
                                    1: begin
                                        sp <= {x_b[31:2], 2'b0};
                                        sp_initialized <= 1'b1;
                                    end
                                    2: alr_q <= x_b;
                                    3: ahr_q <= x_b;
                                    4: if (ext_mode) ptbr <= x_b & 32'hffff_f0ff;
                                    7: if (ext_mode) mmucr <= x_b[0];
                                    8: ttbr <= {x_b[31:10], 10'b0};
                                    9: if (ext_mode) tp <= x_b;
                                    13: if (ext_mode) begin
                                        if (user)
                                            sp <= {x_b[31:2], 2'b0};
                                        else
                                            sp_other <= {x_b[31:2], 2'b0};
                                    end
                                    14: if (ext_mode) begin
                                        if (user) begin
                                            sp_other <= {x_b[31:2], 2'b0};
                                        end else begin
                                            sp <= {x_b[31:2], 2'b0};
                                            sp_initialized <= 1'b1;
                                        end
                                    end
                                    default: begin end
                                endcase
                            end
                            if (x_serial) begin
                                tmp_pc <= x_pc + 32'd2;
                                jump_keep <= 0;
                            end
                            if (x_form[F_SP_I])
                                sp <= adjusted_sp;
                            // Decode the five writable bits separately. A variable
                            // index into all 32 bits keeps the reserved bits and
                            // the user stack bank live even in the PE build.
                            if (x_op[OP_PSRSET] || x_op[OP_PSRCLR])
                                for (integer bit_idx = 0; bit_idx <= IE; bit_idx = bit_idx + 1)
                                    if (x_insn[4:0] == bit_idx[4:0])
                                        psr_q[bit_idx] <= x_op[OP_PSRSET];
                        end
                        C_HALT: sleeping <= 1;
                        C_JPR: begin
                            tmp_pc <= x_pc + aligned_pc(x_a);
                            jump_keep <= delayed;
                        end
                        C_CALL: sp <= adjusted_sp;
                        C_RET: begin
                            sp <= adjusted_sp;
                            jump_keep <= delayed;
                        end
                        C_MEM: begin
                            if (x_ll) begin
                                resv_valid <= 1;
                                resv_line <= access_line;
                            end
                            if (x_sc && !x_two) begin
                                psr_q[Z] <= sc_held;
                                resv_valid <= 0;
                            end
                            // The high word of sc.d. The page is checked.
                            if (x_store && !x_line)
                                tmp_d <= x_two ? left_high : x_a;
                            split_cross <= x_vmem ? v_cross : crossing;
                            split_bad <= outside;
                            split_low <= data_low[1:0];
                            split_left <= x_size == WORD ? 2'd3 : 2'd1;
                            split_result <= !(x_postinc && rd == rs);
                            pair_step <= 0;
                            pair_wide <= DOUBLE_STORE != 0 && x_two && LINE_STORE_BANKS[line_bank];
                        end
                        C_STACK: if (!stack_noop && !x_stack_probe) begin
                            sp <= adjusted_sp;
                            stack_reg <= stack_next;
                            stack_final <= stack_next == stack_last;
                        end
                        C_SHIFT: if (!SHIFT_REGISTERED) begin
                            psr_q[N] <= shift_result[31];
                            psr_q[Z] <= shift_result == 0;
                        end
                        C_DSP: if (FAST_MULTIPLY && x_res != R_DSP) begin
                            mul_low <= 1;
                            mul_high <= !half_multiply;
                        end
                        C_RETI, C_BRK, C_RETD: jump_keep <= 0;
                        default: begin end
                    endcase
                    X_STACK: begin
                        sp <= adjusted_sp;
                        stack_reg <= stack_next;
                        stack_final <= stack_next == stack_last;
                    end
                    X_BIT: if (x_op[OP_BTST])
                        psr_q[Z] <= (tmp_d[7:0] & bit_mask) == 0;
                    X_COMPARE: psr_q[3:0] <= double_flags;
                    X_DSP: if (x_insn[10] && !x_insn[15])
                        alr_q <= div_remainder;
                    X_MUL: begin
                        alr_q <= mul_q[31:0];
                        if (!half_multiply)
                            ahr_q <= mul_q[63:32];
                    end
                    X_SHIFT: begin
                        psr_q[N] <= shift_q[31];
                        psr_q[Z] <= shift_q == 0;
                    end
                    X_RETI2: begin
                        // In extended mode U comes from the frame, and a return
                        // to user mode switches to the user stack.
                        psr_q <= (tmp_d & PSR_MASK) | (ext_mode ? tmp_d & 32'h0000_1000 : 32'b0) |
                                 (VECTOR != 0 && ext_mode ? tmp_d & 32'h0000_2000 : 32'b0);
                        if (ext_mode && tmp_d[U]) begin
                            sp <= sp_other;
                            sp_other <= adjusted_sp;
                        end else begin
                            sp <= adjusted_sp;
                        end
                        nmi_active <= 0;
                        resv_valid <= 0;
                    end
                    X_PAIR: begin
                        pair_step <= x_two && pair_step == 2 ? 2'd0 : pair_step + 2'd1;
                        if (!x_two && x_store && pair_step != 0) begin
                            tmp_d <= split_byte ? {8'b0, tmp_d[31:8]} : {16'b0, tmp_d[31:16]};
                            split_low[0] <= 0;
                            split_left <= split_left - (split_byte ? 2'd1 : 2'd2);
                        end
                        // The joined word leaves through the sign extension of
                        // the ALU and the write port of the base register.
                        if (!x_two && !x_store && pair_step == 2) begin
                            x_b <= tmp_d;
                            x_res <= R_EXTEND;
                        end
                        if (x_two && x_store && !pair_step[0]) begin
                            psr_q[Z] <= sc_held;
                            pair_held <= sc_held;
                            resv_valid <= 0;
                        end
                        if (x_two && !x_store && pair_step[1]) begin
                            resv_valid <= 1;
                            resv_line <= access_line;
                        end
                    end
                    X_VTAIL: pair_step[0] <= !x_store;
                    X_VSTORE: pair_step[0] <= 1;
                    X_BRK2: debug_mode <= 1;
                    X_RETD1: debug_mode <= 0;
                    X_EXC2: begin
                        if (user) begin
                            sp_other <= sp;
                            sp <= sp_other - 32'd8;
                        end else begin
                            sp <= adjusted_sp;
                        end
                        psr_q[U] <= 1'b0;
                        psr_q[VE] <= 1'b0;
                        resv_valid <= 0;
                        psr_q[IE] <= 1'b0;
                        if (exc_irq)
                            psr_q[11:8] <= exc_level;
                    end
                    X_JUMP: begin
                        ret_predicted <= 0;
                        in_exception <= 0;
                        if (!x_valid || in_exception) begin
                            pc_q <= tmp_pc;
                            delay_pending <= 0;
                            ext_count <= 0;
                        end
                    end
                    default: begin end
                endcase
                // The line store can fault after both reads. Delay
                // the subtraction and all its flags until the store.
                if (xs == X_RUN && x_cls == C_MEM && x_copy && x_second)
                    y_a <= x_result;
                // The younger instruction owns any flags it writes.
                // Logic preserves carry, including a new carry from X.
                if (y_finish) begin
                    if (y_op < 3)
                        psr_q[3:0] <= {y_sum[32] ^ y_sub, y_overflow, y_sum[31:0] == 0, y_sum[31]};
                    if (y_op[2])
                        psr_q[2:0] <= {1'b0, y_data == 0, y_data[31]};
                    // Shifts preserve carry and overflow from X.
                    if (y_shift)
                        psr_q[1:0] <= {y_bits == 0, y_bits[31]};
                end
                if (borrow)
                    x_a <= left_value;
                if (finish && x_valid) begin
                    retire_valid <= 1;
                    retire_pc <= y_finish || x_trailing ? y_pc : x_pc;
                    retire_pair <= x_pair || y_finish || x_trailing;
                    retire_prefix <= x_prefix;
                    retire_insn <= y_finish || x_trailing ? y_insn : x_insn;
                    if (xs == X_JUMP) begin
                        if (!in_exception)
                            trace_finish(overlap_return ? return_pc : tmp_pc, jump_keep);
                    end else if (transfer) begin
                        trace_finish(branch_taken ? transfer_target : fall_through, needs_slot);
                    end else if (x_trailing) begin
                        pc_q <= x_pc + 32'd4;
                        ext_count <= 1;
                    end else if (x_op[OP_EXT]) begin
                        pc_q <= x_pc + 32'd2;
                        ext_count <= x_pair ? 2'd2 : x_ext_count + 2'd1;
                    end else begin
                        trace_finish(x_pc + (x_second ? 32'd4 : 32'd2), 1'b0);
                    end
                end
            end else if (frame_fault) begin
                // MMU.md 4.5: the core stops with every register, both stack
                // pointers and memory as they were before the entry.
                double_fault <= 1;
                df_pc <= exc_return;
                df_psr <= psr;
                df_vector <= exc_vector;
                df_stage <= xs == X_EXCPH ? 2'd3 : 2'd1;
                df_address <= d_addr;
                xs_q <= X_STOP[4:0];
            end

            if (d_advance) begin
                x_issued <= 1;
                stack_reg <= d_stack_first;
                stack_final <= d_stack_first == d_stack_last;
                ag_base <= d_base;
                slot_hint <= (d_base == B_XB ? address_page : page_hint(sp)) ^ offset_hint(d_offset);
                ag_access <= d_first_access;
                ag_offset <= d_offset;
                if (reuse && !x_second)
                    ag_offset[3:0] <= 4'd15;
                x_pc <= issue_pc;
                x_pair <= d_pair || take_branch || d_move;
                x_cmp <= take_cmp;
                x_mem_branch <= take_mem_branch;
                x_second <= d_second;
                x_trailing <= d_trailing;
                y_pc <= q_two[0] ? {d_pc[31:2], 2'b10} : q_pc[1];
                y_insn <= other;
                y_byte <= logic_byte;
                scale_left <= short_shift ? other[5:4] :
                              index_add && primary[3:0] == other_a ? primary[5:4] : 0;
                scale_right <= index_add && primary[3:0] == other_b ? primary[5:4] : 0;
                y_a <= y_next_a;
                y_b <= y_next_b;
                x_prefix <= q_insn[0][12:0];
                x_insn <= issue_insn;
                x_op <= d_op;
                x_form <= d_form;
                x_ext_count <= d_ext_count;
                x_slot <= d_slot;
                x_pred <= q0_done ? q0_pred : d_pred_taken && d_act;
                x_redir_done <= 0;
                x_a <= left_value;
                x_b <= right_value;
                x_imm <= d_imm;
                x_target <= cross_branch ? cross_goal : !d_ret ? d_target : q0_done ? q0_goal : ras_value;
                x_cls <= d_cls;
                x_res <= d_res;
                x_flag <= d_flag;
                x_logic <= d_logic;
                x_size <= d_width;
                x_exc <= d_exc;
                x_wr1 <= d_wr1;
                x_rhs_imm <= d_rhs_imm;
                x_lhs_b <= d_lhs_b;
                x_sub <= d_sub;
                x_carry <= d_carry;
                x_store <= d_store;
                x_copyu <= EXTENDED && d_copyu_op;
                x_postinc <= d_postinc;
                x_sprel <= d_sprel;
                x_signed <= d_signed;
                x_ifault <= q_insn[0][18] || (d_aligned && q_upper[0][18]);
                x_icause <= q_insn[0][18] ? q_insn[0][22:19] : q_upper[0][22:19];
                x_tlbi <= d_tlbi;
                x_serial <= d_serial;
                x_ll <= d_ll;
                x_sc <= d_sc;
                x_strict <= !ext_mode || d_ll || d_sc;
                x_two <= EXTENDED && d_two;
                x_vec <= d_vec;
                x_vmem <= d_vmem;
                x_vread <= d_vec && d_insn[11:8] == 3 && immediate_bits[6:4] > 4;
                x_vlast <= d_insn[9:8] == 1 ? 4'd7 : d_insn[9:8] == 2 ? 4'd3 : 4'd15;
                x_stack_probe <= d_stack_probe;
                push <= d_push;
                special_stack <= d_special_stack;
                d_slot <= d_delayed_transfer && !d_second;
                // EXT can also be the second half of an EXT pair.
                // Capture a trailing prefix independently of issue
                // eligibility. The count tells decode when to use it.
                if (d_op[OP_EXT] && d_ext_count != 2) begin
                    d_ext_count <= d_pair ? 2'd2 : d_ext_count + 2'd1;
                    d_ext_bits <= {d_pair ? primary[12:0] :
                                   d_ext_count == 0 ? 13'b0 : d_ext_bits[12:0], d_insn[12:0]};
                end else begin
                    d_ext_count <= {1'b0, d_trailing};
                    if (SECOND_LANE)
                        d_ext_bits <= {13'b0, other[12:0]};
                end
            end else if (x_finish || annul) begin
                x_issued <= 0;
            end
            // Words behind a discarded instruction take their prefixes and
            // slot marking with them.
            if (slot_prefix_redirect) begin
                d_slot <= 1;
            end else if (d_kill) begin
                d_ext_count <= 0;
                d_slot <= 0;
            end
        end
    end

`ifdef VERILATOR
    always @(posedge clk) begin
        if (!reset && x_reuse &&
            (!x_go || xs != X_RUN || !x_copyu || !x_copy || x_b[3:0] == 0 ||
             x_b[11:4] == 8'hff || d_addr != (x_reverse ? x_b : x_b + 15)))
            $fatal(1, "invalid copy continuation at %08x", x_pc);
    end

    // Count the request only once it reaches the response stage.
    // A rejected target is retried at the address computed in decode.
    wire [3:0] profile_target /* verilator public_flat_rd */ =
        {d_take && accept_early, d_take && use_target && !target_match,
         a_target && response_ok, a_target};
    wire [1:0] profile_alu /* verilator public_flat_rd */ =
        {run_fire && x_second && x_cls == C_BRANCH, fire && y_finish};
    wire [1:0] profile_branch /* verilator public_flat_rd */ =
        {late_miss || (resolved_branch && x_pred != branch_taken), resolved_branch};
    wire [1:0] profile_return /* verilator public_flat_rd */ = {return_miss, check_return};
    // Only charge a load overlap to compares that actually used one.
    reg compared_load;
    always @(posedge clk)
        compared_load <= x_from_a || x_from_b;
    wire [3:0] profile_compare /* verilator public_flat_rd */ =
        compared_load ? {late_miss && late_slot, late_miss, late_branch, late_cmp} : 4'd0;
    wire [2:0] profile_mem_branch /* verilator public_flat_rd */ =
        x_mem_branch ? {x_go && take_exc, run_fire && !x_pc[1], run_fire} : 3'd0;
    always @(posedge clk) begin
        if (!reset && response_ok && q_valid[2] && !(d_advance && !use_upper) &&
            !replace_tail && !d_take)
            $fatal(1, "fetch queue overflow at %08x", pc_a);
        if (!reset && hold_cross && !take_exc && !x_redir && (d_act || replace_tail || i_req))
            $fatal(1, "stalled cross-fetch branch lost its second word at %08x", d_pc);
        if (!reset && EARLY_TARGET && x_go && x_pc != pc + (x_pair ? 32'd2 : 32'd0))
            $fatal(1, "execute PC %08x disagrees with retirement PC %08x", x_pc, pc);
        if (!reset && a_target && (!a_valid || a_single || nn_valid))
            $fatal(1, "inconsistent early request at %08x", pc_a);
        if (!reset && a_target && response_ok && (!d_take || !accept_early || pc_a != d_goal))
            $fatal(1, "unverified early target at %08x", pc_a);
    end

    always @(posedge clk) begin
        if (!reset && d_advance && d_trailing &&
            (d_pair || d_move || take_branch || d_slot || d_second ||
             q_insn[0][18] || (!q_two[0] && q_insn[1][18]) || d_serial || d_delayed_transfer ||
             !(d_cls == C_SIMPLE || d_cls == C_MEM || d_cls == C_SHIFT)))
            $fatal(1, "illegal prefix pair at %08x", d_pc);
        if (!reset && d_advance && d_second &&
            (d_pair || d_move || take_branch || d_slot || d_ext_count != 0 ||
             q_insn[0][18] || (!q_two[0] && q_insn[1][18]) ||
             !(d_cls == C_SIMPLE || d_cls == C_MEM || d_cls == C_SHIFT ||
               (d_cls == C_BRANCH && d_delayed && d_direct))))
            $fatal(1, "invalid dual issue at %08x", d_pc);
        if (!reset && d_req && d_phys && x_size == 3 &&
            ((xs == X_RUN && x_cls == C_MEM) ||
             ((xs == X_COPY_TAIL || xs == X_COPY_WRITE) && copy_line)) &&
            direct_bank !== d_addr[31:28])
            $fatal(1, "bad physical line bank at %08x, address %08x", x_pc, d_addr);
        if (!reset && fire && y_finish && xs == X_COPY_WRITE &&
            (y_op != 1 || y_idx != rs || y_lhs != x_b + 16 ||
             (!y_insn[14] && y_insn[7:4] == rs)))
            $fatal(1, "invalid copy adjustment at %08x", x_pc);
        if (!reset && x_go && x_second && y_shift &&
            !((y_insn[15:4] == 12'h888 && y_data == (y_a >> 8)) ||
              (y_insn[15:6] == 10'b1000_1100_00 && y_data == (y_a << y_insn[5:4]))))
            $fatal(1, "invalid auxiliary shift at %08x", x_pc);
        if (!reset && x_go && x_second && y_byte &&
            (!w1_select || y_insn[15:8] != 8'ha5 || y_insn[7:4] != w1_idx ||
             y_data != {24'b0, w1_data[7:0]}))
            $fatal(1, "invalid byte forwarding at %08x", x_pc);
        if (!reset && x_go && x_second &&
            (x_pair || x_slot || y_pc != x_pc + 2 || x_ifault ||
             (w1_select && !y_byte && w1_idx == y_idx && (x_cls != C_SHIFT || y_lhs != shift_result)) ||
             (w1_select && !y_byte && !y_shift && !y_insn[14] && w1_idx == y_insn[7:4] &&
              (x_cls != C_SHIFT || y_rhs != shift_result)) ||
             (loads_register && (rd == y_idx || (!y_shift && !y_insn[14] && rd == y_insn[7:4])))))
            $fatal(1, "invalid auxiliary operands at %08x", x_pc);
    end
    // The register file's current contents for the full-system simulator.
    reg [31:0] gpr [0:15] /* verilator public_flat_rd */;
    always @(posedge clk) begin
        if (w2_en)
            gpr[w2_idx] <= m_data;
        if (w1_en)
            gpr[w1_idx] <= w1_data;
        if (y_we)
            gpr[y_idx] <= y_data;
    end
`endif
endmodule

// Register-only pixel operations for the extended core. Execute holds
// the operands until writeback. A stall just repeats the calculation.
module c33_pixel (
    input  wire        clk, active, sat,
    input  wire [31:0] dst, src,
    output reg  [31:0] result
);
    // Round each product to the nearest integer. If p = 256h + l then
    // round(p / 255) = h + floor((h + l + 127) / 255).
    function automatic [1:0] correction(input [15:0] product);
        reg [8:0] sum;
        begin
            sum = {1'b0, product[7:0]} + {1'b0, product[15:8]};
            correction = sum >= 383 ? 2'd2 : sum >= 128 ? 2'd1 : 2'd0;
        end
    endfunction

    wire [31:0] scaled, added;
    for (genvar i = 0; i < 4; i = i + 1) begin : lane
        (* use_dsp = "yes" *) reg [15:0] product;
        always @(posedge clk) if (active && !sat)
            product <= dst[i*8+:8] * src[7:0];
        assign scaled[i*8+:8] = product[15:8] + {6'b0, correction(product)};
        wire [8:0] sum = {1'b0, dst[i*8+:8]} + {1'b0, src[i*8+:8]};
        assign added[i*8+:8] = sum[8] ? 8'hff : sum[7:0];
    end
    always @(posedge clk) if (active)
        result <= sat ? added : scaled;
endmodule

// A LUT RAM per write port. Each read selects the newest copy.
// The optional integer lane has its own bank and two read ports.
// Ports e and f supply the high words of binary64 operands.
module c33_regfile #(
    // 0 leaves out the bank of the second integer lane, which then never
    // writes.
    parameter SECOND_LANE = 1,
    parameter PAIR_PORTS = 1
) (
    input  wire        clk,
    input  wire        x_we, m_we, y_we,
    input  wire [3:0]  x_idx, m_idx, y_idx, a_idx, b_idx, c_idx, d_idx, e_idx, f_idx,
    input  wire [31:0] x_data, m_data, y_data,
    output wire [31:0] a_data, b_data, c_data, d_data, e_data, f_data
);
    reg [31:0] bank_x [0:15], bank_m [0:15], bank_y [0:15];
    reg [15:0] newest_m, newest_y;
    integer i;
    initial begin
        newest_m = 0;
        newest_y = 0;
        for (i = 0; i < 16; i = i + 1) begin
            bank_x[i] = 0;
            bank_m[i] = 0;
            bank_y[i] = 0;
        end
    end
    always @(posedge clk) begin
        if (m_we) begin
            bank_m[m_idx] <= m_data;
            newest_m[m_idx] <= 1;
            newest_y[m_idx] <= 0;
        end
        if (x_we) begin
            bank_x[x_idx] <= x_data;
            newest_m[x_idx] <= 0;
            newest_y[x_idx] <= 0;
        end
        if (SECOND_LANE && y_we) begin
            bank_y[y_idx] <= y_data;
            newest_y[y_idx] <= 1;
        end
    end
    wire [15:0] lane_newest = SECOND_LANE ? newest_y : 16'b0;
    assign a_data = lane_newest[a_idx] ? bank_y[a_idx] :
                    newest_m[a_idx] ? bank_m[a_idx] : bank_x[a_idx];
    assign b_data = lane_newest[b_idx] ? bank_y[b_idx] :
                    newest_m[b_idx] ? bank_m[b_idx] : bank_x[b_idx];
    assign c_data = lane_newest[c_idx] ? bank_y[c_idx] :
                    newest_m[c_idx] ? bank_m[c_idx] : bank_x[c_idx];
    assign d_data = lane_newest[d_idx] ? bank_y[d_idx] :
                    newest_m[d_idx] ? bank_m[d_idx] : bank_x[d_idx];
    assign e_data = PAIR_PORTS == 0 ? 32'b0 : lane_newest[e_idx] ? bank_y[e_idx] :
                    newest_m[e_idx] ? bank_m[e_idx] : bank_x[e_idx];
    assign f_data = PAIR_PORTS == 0 ? 32'b0 : lane_newest[f_idx] ? bank_y[f_idx] :
                    newest_m[f_idx] ? bank_m[f_idx] : bank_x[f_idx];
endmodule

// Unsigned C33 division. Align the divisor once, then emit one quotient
// bit per clock. The comparison on entry handles zero divisors and small
// numerators with the same result as the C33 libgcc routine.
// The caller may repeat start while execute waits on an older access.
// Once done, both outputs stay valid until the next start.
module c33_divrem (
    input  wire        clk,
    input  wire        reset,
    input  wire        start,
    input  wire [31:0] num,
    input  wire [31:0] den,
    output wire        done,
    output reg  [31:0] quotient,
    output reg  [31:0] remainder,
    output reg  [5:0]  leading
);
    // Index of the highest set bit. Handle zero separately.
    function automatic [4:0] top_bit(input [31:0] v);
        reg [15:0] h;
        reg [7:0] b;
        reg [3:0] n;
        reg [1:0] p;
        begin
            h = |v[31:16] ? v[31:16] : v[15:0];
            b = |h[15:8] ? h[15:8] : h[7:0];
            n = |b[7:4] ? b[7:4] : b[3:0];
            p = |n[3:2] ? n[3:2] : n[1:0];
            top_bit = {|v[31:16], |h[15:8], |b[7:4], |n[3:2], p[1]};
        end
    endfunction

    wire [4:0] top = top_bit(num);
    always @(posedge clk)
        leading <= |num ? {1'b0, ~top} : 6'd32;

    reg busy, aligning;
    reg [4:0] shift;
    reg [31:0] divisor;
    wire [32:0] difference = {1'b0, remainder} - {1'b0, divisor};
    assign done = !busy;
    always @(posedge clk) begin
        if (reset) begin
            busy <= 0;
        end else if (start) begin
            busy <= den != 0 && num >= den;
            aligning <= 1;
            shift <= top - top_bit(den);
            quotient <= 0;
            remainder <= num;
            divisor <= den;
        end else if (busy && aligning) begin
            aligning <= 0;
            divisor <= divisor << shift;
        end else if (busy) begin
            if (!difference[32])
                remainder <= difference[31:0];
            quotient <= {quotient[30:0], !difference[32]};
            divisor <= divisor >> 1;
            shift <= shift - 1'b1;
            busy <= shift != 0;
        end
    end
endmodule
