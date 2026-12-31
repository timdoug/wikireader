// The vector unit of the extended core (kv260/MMU.md 8.12): sixteen
// registers of 128 bits, integer and binary32 lanes and a byte crossbar.
//
// The execute stage of c33_core dispatches one instruction a clock. All
// exceptions are found before the dispatch, so an instruction always
// completes here while the core continues. The instruction in decode is
// presented with d_load. In the next clock and until the dispatch, busy is
// high while an operand or the destination is still to be written.
//
//   clock 0  dispatch: read the registers or forward a result
//   clock 1  lanes, crossbar, shifter; first half of a multiplication
//   clock 2  write back and forward; second half of a multiplication
//   clock 3  write back a product
//
// Loads, floating-point arithmetic and conversions write a second bank.
// Scalar arithmetic holds execute until writeback. Scalar moves use the
// short SIMD pipeline, including its normal forwarding and hazards.
module c33_vector (
    input  wire         clk, reset,

    // The instruction entering execute: the halfword and the prefix.
    input  wire         d_load,
    input  wire [15:0]  d_insn,
    input  wire [12:0]  d_prefix,
    input  wire         d_fp, d_fp_write, d_fmov,
    input  wire         x_fp, fp_commit,
    output wire [31:0]  fp_integer,
    output wire [3:0]   fp_flags,
    output wire         fp_done,

    // active is high while the instruction is in execute, sample in the first
    // step there, and dispatch in the clock in which that step ends. For a
    // load dispatch is high in the clock of the last request, which can no
    // longer fault.
    input  wire         active, sample, dispatch,
    input  wire [31:0]  source,         // the general register %ra
    output wire         busy,
    output reg  [31:0]  scalar,         // vget.w and vmsk.b, after sample

    // A store: the unrotated register and the lane of its first byte.
    input  wire [3:0]   low,
    output reg  [127:0] store_data,
    output reg  [3:0]   store_offset,
    output reg  [15:0]  store_first, store_second,

    // A load completes. The line follows in the next clock.
    input  wire         load_wait, load_done,
    input  wire [3:0]   load_idx,
    input  wire [1:0]   load_size,      // 0 16 bytes, 1 8 bytes, 2 4 bytes
    input  wire [127:0] line
);
    // ------------------------------------------------------------------
    // Decode
    // ------------------------------------------------------------------
    wire [3:0] group = d_insn[11:8], fa = d_insn[7:4], fd = d_insn[3:0];
    wire [8:0] op = d_prefix[12:4];
    wire [3:0] fb = d_prefix[3:0], fc = d_prefix[7:4];
    wire three = group == 0, four = group == 1, shifts = group == 2, moves = group == 3;
    wire memory = group[3] && !d_fmov;
    wire is_vtbl = four && d_prefix[12:8] == 1;
    wire is_valign = four && d_prefix[12:8] == 2;
    wire is_vsel = four && d_prefix[12:8] == 0;
    wire is_vdup = moves && op[2:0] < 3;
    wire is_vdupl = moves && op[2:0] == 3;
    wire is_vins = moves && op[2:0] == 4;
    wire to_scalar = d_fmov ? group == 12 : moves && op[2:0] > 4;
    wire from_scalar = d_fmov && group == 11;
    wire fp_gpr = d_insn[15:8] == 8'he6 || d_insn[15:9] == 7'b1110_100;
    wire fp_binary = d_insn[12] || group < 6;
    wire is_mul = three && !op[6] && op[5] && (op[4:0] == 2 || op[4:0] == 3 || op[4:0] == 12);
    wire is_float = three && op[6] && (op[3:0] < 3 || op[3:2] == 3);
    wire is_perm = is_vtbl || is_valign || is_vdup || is_vdupl || is_vins ||
                   (three && !op[6] && (op[5:3] == 3 || (op[5] && op[4:1] == 4)));

    // The byte that the crossbar places in byte i of the result. The bytes
    // of the first operand are 0 to 15 and those of the second 16 to 31.
    function automatic [4:0] pick(input integer i, input [1:0] kind, input [9:0] p);
        reg [3:0] n, lane, from;
        begin
            n = i[3:0];
            lane = n >> p[5:4];
            from = (lane >> 1) + (p[6] ? 4'd8 >> p[5:4] : 4'd0);
            if (kind[0] == 0)                       // vzipl, vziph, vuzp
                pick = p[9] ? (p[4] ? {n[3:1], 1'b0, n[0]} : {n, 1'b0}) :
                       {lane[0], (from << p[5:4]) | (n & ~(4'hf << p[5:4]))};
            else if (!kind[1])                      // valign
                pick = {1'b0, n} + {1'b0, p[7:4]};
            else case (p[6:4])                      // moves
                0: pick = 0;
                1: pick = {4'b0, n[0]};
                2: pick = {3'b0, n[1:0]};
                3: pick = {1'b0, p[1:0], n[1:0]};
                default: pick = n[3:2] == p[1:0] ? {3'b100, n[1:0]} : {1'b0, n};
            endcase
        end
    endfunction

    reg [3:0] ra, rb, rc, rd;
    reg use_a, use_b, use_c, writes;
    reg x_mul, x_float, x_short, x_vtbl, x_vsel, x_gpr_a, x_gpr_b, x_mask;
    reg x_single, x_fp_gpr, x_fp_single_convert;
    reg [3:0] x_fp_op;
    reg [1:0] x_group, x_bytes;
    reg [9:0] x_prefix;
    // Scalar binary arithmetic reads the old destination on port B and
    // the source on port A. Unary operations only need the source.
    wire [3:0] next_a = is_vins && !d_fp ? fd : fa;
    wire [3:0] next_b = d_fp ? fd : fb;
    wire [3:0] next_c = memory ? fd : fc;
    wire next_use_a = d_fp ? !fp_gpr : d_fmov ? !from_scalar :
                      three || four || shifts || is_vdupl || is_vins || to_scalar;
    wire next_use_b = d_fp ? fp_binary : (three && !(op[6] && op[3:2] == 3)) || four;
    wire next_use_c = !d_fp && (is_vsel || is_vtbl || (memory && group[2]));
    wire next_writes = d_fp ? d_fp_write : !to_scalar && !(memory && group[2]);

    // Controls of the first pipeline stage, prepared in decode.
    typedef struct packed {
        logic [1:0] size;                   // lanes of 8, 16 or 32 bits
        logic sub, flip;
        logic sum, clamp_up, clamp_down, gt, eq, minmax, larger;
        logic [2:0] logical;                // output bits for a:b = 11, 10, 01
        logic pack, fminmax, flt, fgt, feq;
        logic [1:0] move_word;             // low words to copy for fmov.s/d
        logic perm;
        logic shift, left, arithmetic, wide;
        logic [4:0] count;
        logic product_half, product_plus;
        logic [2:0] float_op;
    } control_t;
    control_t c_next, c_x, c_1, c_2;
    wire plain = three && !op[6] && !op[5];
    always @* begin
        c_next = '0;
        c_next.size = op[1:0];
        c_next.sub = !(plain && op[4:2] == 0) && op != 32;
        c_next.flip = op[1:0] != 0;
        c_next.sum = (plain && op[4:3] == 0) || (three && op == 32) || (three && op == 33);
        c_next.clamp_up = three && op == 32;
        c_next.clamp_down = three && op == 33;
        if (three && (op == 32 || op == 33)) begin
            c_next.size = 0;
            c_next.flip = 0;
        end
        c_next.gt = plain && op[4:2] == 2;
        c_next.eq = plain && op[4:2] == 3;
        c_next.minmax = plain && op[4:3] == 2;
        c_next.larger = op[2];
        if (three && op[8:2] == 9) begin
            case (op[1:0])
                0: c_next.logical = 3'b100; // and
                1: c_next.logical = 3'b111; // or
                2: c_next.logical = 3'b011; // xor
                3: c_next.logical = 3'b010; // and not
            endcase
        end
        if (is_vsel)
            c_next.logical = 3'b101;        // b where the mask is clear
        c_next.pack = three && (op == 42 || op == 43);
        if (three && op[6] && !is_float) begin
            // Use the word subtraction for the magnitude comparison.
            c_next.size = 2;
            c_next.fminmax = op == 68 || op == 69;
            c_next.flt = op == 68;
            c_next.fgt = op == 69 || op == 73 || op == 74;
            c_next.feq = op == 72 || op == 74;
        end
        c_next.move_word = {d_fmov && group == 14, d_fmov};
        c_next.perm = is_perm;
        c_next.shift = shifts;
        c_next.left = d_prefix[8:6] == 0;
        c_next.arithmetic = d_prefix[7];
        c_next.wide = d_prefix[5];
        c_next.count = d_prefix[4:0];
        c_next.product_half = op[1:0] == 3;
        c_next.product_plus = op[3];
        c_next.float_op = op[3] ? {2'b10, op[0]} : {1'b0, op[1:0]};
    end
    always @(posedge clk)
        if (d_load) begin
            ra <= next_a;
            rb <= next_b;
            rc <= next_c;
            rd <= fd;
            use_a <= next_use_a;
            use_b <= next_use_b;
            use_c <= next_use_c;
            writes <= next_writes;
            x_mul <= !d_fp && is_mul;
            x_float <= !d_fp && is_float;
            x_short <= !d_fp && !memory && !to_scalar && !is_mul && !is_float;
            x_single <= d_insn[12] || group[3:1] == 3;
            x_fp_single_convert <= d_insn[15:9] == 7'b1110_011;
            x_fp_op <= group;
            x_fp_gpr <= fp_gpr;
            x_vtbl <= is_vtbl;
            x_vsel <= is_vsel;
            x_gpr_a <= is_vdup || from_scalar;
            x_gpr_b <= is_vins;
            x_mask <= op[1] && !d_fmov;
            // Expand the byte selectors alongside the register reads.
            // Decode's late enable only has to hold the encoding.
            x_group <= group[1:0];
            x_prefix <= {d_prefix[9:2], d_fmov ? 2'b0 : d_prefix[1:0]};
            x_bytes <= group[1:0] == 3 ? fa[1:0] : group[1:0];
            c_x <= c_next;
        end

    // ------------------------------------------------------------------
    // Registers, results and the scoreboard
    // ------------------------------------------------------------------
    // Bank s holds the results of the pipeline and bank l loads and
    // FP results. newest selects the bank of each register.
    (* ram_style = "distributed" *) reg [127:0] bank_s [0:15];
    (* ram_style = "distributed" *) reg [127:0] bank_l [0:15];
    reg [15:0] newest;
    initial begin
        newest = 0;
        for (integer i = 0; i < 16; i = i + 1) begin
            bank_s[i] = 0;
            bank_l[i] = 0;
        end
    end

    reg e1_valid, e1_mul, e1_float, e2_valid, w_valid;
    reg [3:0] e1_idx, e2_idx, w_idx;
    reg [127:0] r_lane, r_perm, r_shift, r_product;
    wire [127:0] w_data = r_lane | r_perm | r_shift | r_product;

    reg lw_valid;
    reg [3:0] lw_idx;
    reg [1:0] lw_size;
    wire [127:0] float_data;
    wire [63:0] double_data;
    wire [63:0] fp_result = x_single ? {32'b0, float_data[31:0]} : double_data;
    assign fp_integer = fp_result[31:0];
    reg float_busy, float_run;
    reg [3:0] float_idx;
    wire float_done;
    wire float_write = float_run && float_done && !lw_valid;
    // The cache aligns both single-line and split loads to lane zero.
    wire [127:0] loaded = {lw_size == 0 ? line[127:64] : 64'b0,
                           lw_size == 2 ? 32'b0 : line[63:32], line[31:0]};
    wire l_valid = lw_valid || float_write;
    wire [3:0] l_idx = lw_valid ? lw_idx : float_idx;
    wire [127:0] l_data = lw_valid ? loaded : float_data;

    // Choose the long bank's address and data from registered state.
    // Scalar commit is just a write enable. Its successor reads RAM in
    // the next cycle, so the scalar result doesn't need forwarding.
    wire [3:0] long_idx = lw_valid ? lw_idx : float_run ? float_idx : rd;
    wire [127:0] long_data = lw_valid ? loaded : float_run ? float_data : {64'b0, fp_result};
    always @(posedge clk) begin
        if (w_valid) begin
            bank_s[w_idx] <= w_data;
            newest[w_idx] <= 0;
        end
        if (l_valid || fp_commit) begin
            bank_l[long_idx] <= long_data;
            newest[long_idx] <= 1;
        end
    end

    function automatic [127:0] forward(
        input at_w, at_l, input latest, input [127:0] w, l, s_ram, l_ram
    );
        forward = at_w ? w : at_l ? l : latest ? l_ram : s_ram;
    endfunction
    wire [127:0] port_a = forward(w_valid && w_idx == ra, l_valid && l_idx == ra, newest[ra],
                                  w_data, l_data, bank_s[ra], bank_l[ra]);
    wire [127:0] port_b = forward(w_valid && w_idx == rb, l_valid && l_idx == rb, newest[rb],
                                  w_data, l_data, bank_s[rb], bank_l[rb]);
    wire [127:0] port_c = forward(w_valid && w_idx == rc, l_valid && l_idx == rc, newest[rc],
                                  w_data, l_data, bank_s[rc], bank_l[rc]);

    // Check both source and destination hazards for the next clock.
    // A short result forwards after one intervening clock. Only a
    // multiply in its first stage, the single binary32 operation and
    // the memory stage can keep an older destination busy longer.
    function automatic uses_next(input [3:0] idx);
        uses_next = (next_use_a && next_a == idx) || (next_use_b && next_b == idx) ||
                    (next_use_c && next_c == idx) || (next_writes && fd == idx);
    endfunction
    function automatic uses_held(input [3:0] idx);
        uses_held = (use_a && ra == idx) || (use_b && rb == idx) ||
                    (use_c && rc == idx) || (writes && rd == idx);
    endfunction

    wire e1_ends = e1_valid && !e1_mul && !e1_float;
    wire wait_mul = e1_valid && e1_mul;
    wire wait_float = float_busy && !float_write;
    // Decode can't advance while a load waits. Check its index in
    // parallel with the cache tag so ready only gates the final match.
    wire stall_next = (active && writes && uses_next(rd)) ||
                      (wait_mul && uses_next(e1_idx)) || (wait_float && uses_next(float_idx));
    wire stall_held = (load_wait && uses_held(load_idx)) ||
                      (wait_mul && uses_held(e1_idx)) || (wait_float && uses_held(float_idx));
    reg stall;
    always @(posedge clk)
        stall <= d_load ? stall_next : stall_held;
    // A product takes the write port one clock later than other results.
    assign busy = stall || (x_short && e1_valid && e1_mul) || ((x_float || x_fp) && float_busy);

    always @(posedge clk) begin
        if (reset) begin
            e1_valid <= 0;
            e2_valid <= 0;
            w_valid <= 0;
            lw_valid <= 0;
            float_busy <= 0;
            float_run <= 0;
        end else begin
            e1_valid <= dispatch && (x_short || x_mul || x_float);
            e2_valid <= e1_valid && e1_mul;
            w_valid <= e1_ends || e2_valid;
            lw_valid <= load_done;
            if (float_write) float_busy <= 0;
            if (dispatch && x_float) float_busy <= 1;
            float_run <= (float_run && !float_write) || (e1_valid && e1_float);
        end
        e1_mul <= x_mul;
        e1_float <= x_float;
        e1_idx <= rd;
        e2_idx <= e1_idx;
        w_idx <= e2_valid ? e2_idx : e1_idx;
        // The index is live only while busy. Capture it on every idle
        // clock, including dispatch, to keep issue off the clock enable.
        if (!float_busy)
            float_idx <= rd;
        lw_idx <= load_idx;
        lw_size <= load_size;
    end
`ifdef VERILATOR
    always @(posedge clk)
        if (!reset && e1_ends && e2_valid)
            $fatal(1, "two vector results in one clock");
    always @(posedge clk)
        if (!reset && fp_commit && (lw_valid || float_busy || (w_valid && w_idx == rd)))
            $fatal(1, "conflicting scalar FP writeback");
    always @(posedge clk)
        if (!reset && dispatch && x_float && float_busy)
            $fatal(1, "overlapping vector floating-point operations");
    always @(posedge clk)
        if (!reset && e1_valid && e1_float && !float_busy)
            $fatal(1, "vector FP start without ownership of lane zero");
`endif

    // ------------------------------------------------------------------
    // Clock 0: operands
    // ------------------------------------------------------------------
    reg [127:0] va, vb, vc;
    reg [5:0] route [0:15];                 // the high bit selects zero
    wire [15:0] mask = x_bytes == 0 ? 16'hffff : x_bytes == 1 ? 16'h00ff : 16'h000f;
    wire [31:0] wide_mask = {16'b0, mask} << low;
    always @(posedge clk) begin
        // The crossbar duplicates or inserts bytes from the low word.
        va <= {port_a[127:32], x_gpr_a ? source : port_a[31:0]};
        vb <= {port_b[127:32], x_gpr_b ? source : port_b[31:0]};
        vc <= x_vsel ? port_c : 128'b0;
        for (integer i = 0; i < 16; i = i + 1)
            route[i] <= x_vtbl ? {|port_c[8*i+5 +: 3], port_c[8*i +: 5]} :
                                {1'b0, pick(i, x_group, x_prefix)};
        c_1 <= c_x;
        c_2 <= c_1;
        if (sample) begin
            store_data <= port_c;
            store_offset <= low;
            store_first <= wide_mask[15:0];
            store_second <= wide_mask[31:16];
            scalar <= port_a[32*x_prefix[1:0] +: 32];
            if (x_mask) begin
                scalar <= 0;
                for (integer i = 0; i < 16; i = i + 1)
                    scalar[i] <= port_a[8*i+7];
            end
        end
    end

    // ------------------------------------------------------------------
    // Clock 1: lanes
    // ------------------------------------------------------------------
    wire [127:0] lanes, moved, shifted;
    for (genvar j = 0; j < 4; j = j + 1) begin : word
        wire [31:0] a = va[32*j +: 32], b = vb[32*j +: 32], m = vc[32*j +: 32];
        // One carry chain for the word, with a bit between bytes that
        // either passes the carry on or starts a new lane. Signed
        // comparisons change the sign bits and use the unsigned borrow.
        wire [3:1] cut = c_1.size == 0 ? 3'b111 : c_1.size == 1 ? 3'b010 : 3'b000;
        wire order = c_1.gt || c_1.minmax;
        wire [31:0] signs = !(order && c_1.flip) ? 32'b0 : c_1.size[1] ? 32'h8000_0000 : 32'h8000_8000;
        wire [31:0] p = a ^ signs, q = b ^ signs ^ {32{c_1.sub}};
        wire [3:1] ga = ~cut | {3{c_1.sub}}, gb = cut & {3{c_1.sub}};
        wire [35:0] total = {1'b0, p[31:24], ga[3], p[23:16], ga[2], p[15:8], ga[1], p[7:0]} +
                            {1'b0, q[31:24], gb[3], q[23:16], gb[2], q[15:8], gb[1], q[7:0]} +
                            {35'b0, c_1.sub};
        wire [31:0] sum = {total[34:27], total[25:18], total[16:9], total[7:0]};
        wire [3:0] carry = {total[35], total[26] ^ !cut[3], total[17] ^ !cut[2], total[8] ^ !cut[1]};
        wire [3:0] same = {a[31:24] == b[31:24], a[23:16] == b[23:16], a[15:8] == b[15:8], a[7:0] == b[7:0]};
        // When the signs agree the unsigned word carry orders the
        // magnitudes. Negative numbers reverse that order. NaNs never
        // match, and fp min/max take b for ties, including signed zeros.
        wire nan = (&a[30:23] && |a[22:0]) || (&b[30:23] && |b[22:0]);
        wire zeros = a[30:0] == 0 && b[30:0] == 0;
        wire less = a[31] != b[31] ? a[31] : (a[31] == carry[3]);
        wire test = !nan && (zeros || &same ? c_1.feq : less ? c_1.flt : c_1.fgt);
        wire select_lane = c_1.minmax || c_1.fminmax;
        wire move_word = j == 0 ? c_1.move_word[0] : j == 1 && c_1.move_word[1];

        for (genvar k = 0; k < 4; k = k + 1) begin : byte_lane
            wire no_borrow = c_1.size == 0 ? carry[k] : c_1.size == 1 ? carry[k | 1] : carry[3];
            wire equal = c_1.size == 0 ? same[k] : c_1.size == 1 ? same[k & 2] && same[k | 1] : &same;
            wire take_a = c_1.fminmax ? test : (no_borrow == c_1.larger);
            // All the bit operations and min/max return zero for 00.
            // Three truth bits and a mask give a six-input LUT per bit.
            // Only vsel has a mask, which selects a where set.
            // A scalar move selects A (110) or clears the word (000).
            wire common_bit = c_1.logical[2] || select_lane || move_word;
            wire only_a = c_1.logical[1] || (select_lane && take_a) || move_word;
            wire only_b = c_1.logical[0] || (select_lane && !take_a);
            wire [7:0] x = a[8*k +: 8], y = b[8*k +: 8], sel = m[8*k +: 8];
            wire [7:0] bits = (x & y & {8{common_bit}}) |
                              (x & ~y & ({8{only_a}} | sel)) |
                              (~x & y & ({8{only_b}} & ~sel));
            wire ones = (c_1.clamp_up && carry[k]) || (c_1.gt && no_borrow && !equal) ||
                        (c_1.eq && equal) || (!c_1.fminmax && test);
            assign lanes[32*j + 8*k +: 8] = bits | {8{ones}} |
                ({8{c_1.sum && !(c_1.clamp_down && !carry[k])}} & sum[8*k +: 8]);
        end

        // Shifts go right. A left shift reverses the word before and after.
        wire [31:0] mirrored, value;
        for (genvar k = 0; k < 32; k = k + 1) begin : mirror
            assign value[k] = c_1.left ? a[31-k] : a[k];
            assign shifted[32*j + k] = c_1.shift && (c_1.left ? mirrored[31-k] : mirrored[k]);
        end
        wire fill_high = c_1.arithmetic && a[31], fill_low = c_1.arithmetic && a[15];
        wire [15:0] top = 16'({{16{fill_high}}, value[31:16]} >> c_1.count[3:0]);
        wire [15:0] bottom = 16'({c_1.wide ? value[31:16] : {16{fill_low}}, value[15:0]} >> c_1.count[3:0]);
        assign mirrored = c_1.wide && c_1.count[4] ? {{16{fill_high}}, top} : {top, bottom};
    end

    // Narrowing with saturation.
    wire [127:0] packed_h, packed_b;
    wire [255:0] both = {vb, va};
    for (genvar i = 0; i < 8; i = i + 1) begin : narrow_h
        wire [31:0] v = both[32*i +: 32];
        assign packed_h[16*i +: 16] = v[31:15] == 0 || &v[31:15] ? v[15:0] : v[31] ? 16'h8000 : 16'h7fff;
    end
    for (genvar i = 0; i < 16; i = i + 1) begin : narrow_b
        wire [15:0] v = both[16*i +: 16];
        assign packed_b[8*i +: 8] = v[15] ? 8'h00 : |v[14:8] ? 8'hff : v[7:0];
        assign moved[8*i +: 8] = route[i][5] || !c_1.perm ? 8'h00 : both[8*route[i][4:0] +: 8];
    end
    always @(posedge clk) begin
        if (e1_ends) begin
            r_lane <= lanes | (!c_1.pack ? 128'b0 : c_1.size[0] ? packed_b : packed_h);
            r_perm <= moved;
            r_shift <= shifted;
        end else begin
            r_lane <= 0;
            r_perm <= 0;
            r_shift <= 0;
        end
    end

    // ------------------------------------------------------------------
    // Clocks 1 and 2: products
    // ------------------------------------------------------------------
    wire [127:0] product;
    for (genvar i = 0; i < 16; i = i + 1) begin : multiply_b
        c33_byte_product multiply (
            .clk(clk), .enable(1'b1), .plus(c_1.product_plus),
            .a(va[8*i +: 8]), .b(vb[8*i +: 8]), .result(product[8*i +: 8])
        );
    end
    wire [127:0] product_h;
    for (genvar i = 0; i < 8; i = i + 1) begin : multiply_h
        (* use_dsp = "yes" *) reg [31:0] full;
        always @(posedge clk)
            full <= va[16*i +: 16] * vb[16*i +: 16];
        assign product_h[16*i +: 16] = full[15:0];
    end
    always @(posedge clk)
        r_product <= !e2_valid ? 128'b0 : c_2.product_half ? product_h : product;

    // ------------------------------------------------------------------
    // Share lane zero, including its divider, with scalar binary32.
    // A scalar start can repeat while execute waits on an older result.
    // Never restart a vector operation that's still using the lanes.
    // ------------------------------------------------------------------
    wire [3:0] lane_done;
    wire scalar_start = sample && x_fp && !float_busy;
    wire single_start = scalar_start && x_single;
    wire [2:0] single_op = x_fp_single_convert ? {2'b10, x_fp_op[0]} : {1'b0, x_fp_op[1:0]};
    wire [31:0] single_a = x_fp_gpr ? source : single_op[2] ? port_a[31:0] : port_b[31:0];
    for (genvar j = 0; j < 4; j = j + 1) begin : binary32
        // Ownership selects the inputs before the core asserts start.
        wire use_scalar = j == 0 && !float_busy;
        c33_float #(.DIVIDER(j == 0)) lane (
            .clk(clk), .reset(reset), .start((e1_valid && e1_float) || (j == 0 && single_start)),
            .op(use_scalar ? single_op : c_1.float_op),
            .a(use_scalar ? single_a : va[32*j +: 32]),
            .b(use_scalar ? port_a[31:0] : vb[32*j +: 32]),
            .done(lane_done[j]), .result(float_data[32*j +: 32]));
    end
    wire double_done;
    c33_double binary64 (
        .clk(clk), .reset(reset), .start(scalar_start && !x_single),
        .op(x_fp_op), .a(port_b[63:0]), .b(x_fp_gpr ? {32'b0, source} : port_a[63:0]),
        .done(double_done), .result(double_data), .flags(fp_flags));
    assign float_done = &lane_done;
    assign fp_done = x_single ? lane_done[0] : double_done;
endmodule
