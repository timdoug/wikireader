// Binary32 operations on ordinary C33 registers. Round to nearest even,
// gradual underflow, with the same NaNs and conversions as C33 soft-fp.
// The caller can repeat start while execute stalls. Hold the completed
// result through writeback, until the next start.
module c33_float #(
    // 0 leaves out the divider.
    parameter DIVIDER = 1
) (
    input  wire        clk, reset, start,
    input  wire [2:0]  op,
    input  wire [31:0] a, b,
    output wire        done,
    output reg  [31:0] result
);
    localparam [2:0] ADD = 0, SUB = 1, MUL = 2, DIV = 3, FLOAT = 4, FIX = 5;
    localparam [3:0] IDLE = 0, CLASSIFY = 1, UNPACK = 2, SORT = 3, ALIGN = 4,
                     SUM = 5, PRODUCT = 6, DIVIDE = 7, NORMALIZE = 8, TINY = 9,
                     ROUND = 10, TRUNCATE = 11, NEGATE = 12, COMPLETE = 13;
    reg [3:0] phase;
    assign done = phase == COMPLETE;

    // The exponents keep their bias of 127. Allow for normalization of
    // subnormals, a product of two of them, and an overflowing quotient.
    reg [2:0] fn;
    reg [31:0] x, y;
    wire [7:0] ex = x[30:23], ey = y[30:23];
    wire zero_x = x[30:0] == 0, zero_y = y[30:0] == 0;
    wire nan_x = &ex && |x[22:0], nan_y = &ey && |y[22:0];
    wire inf_x = &ex && !nan_x, inf_y = &ey && !nan_y;
    wire sy = y[31] ^ (fn == SUB);
    wire sign_xy = x[31] ^ y[31];
    reg sign;
    reg [23:0] mx, my;
    reg signed [9:0] ax, ay, exponent;
    reg [31:0] value;
    reg [4:0] distance;

    // Alignment, gradual underflow and conversion to integer share a
    // barrel shifter. Register its input alongside the distance so the
    // operand mux stays out of the shift path. Only TRUNCATE discards
    // the low bits without folding them into the sticky bit.
    reg [31:0] big, shift_in, aligned;
    wire [31:0] shifted = shift_in >> distance;
    wire [31:0] discarded = shift_in & ~(32'hffff_ffff << distance);
    wire [31:0] jammed = shifted | {31'b0, |discarded};
    // One conditional negation for both conversion directions. FLOAT
    // needs the input magnitude, FIX the signed, truncated result.
    wire [31:0] word_in = phase == CLASSIFY ? x : aligned;
    wire negate = phase == CLASSIFY ? x[31] : sign;
    wire [31:0] converted = (word_in ^ {32{negate}}) + {31'b0, negate};
    reg subtract;
    wire [9:0] gap = ax >= ay ? ax - ay : ay - ax;
    wire larger_y = ax < ay || (ax == ay && mx < my);

    // Keep both operands registered at the multiplier. A single extra
    // stage lets synthesis use the DSP output registers.
    reg [47:0] product;
    always @(posedge clk)
        product <= mx * my;

    // Two quotient bits per cycle. With normalized arguments the
    // ratio lies in (1/2, 2). Double the partial dividend and subtract
    // the three possible nonzero multiples in parallel. The remainder
    // is below my, so the next partial is again below twice my.
    reg [24:0] partial;
    reg [25:0] triple;
    reg [23:0] quotient;
    reg [3:0] remaining;
    wire [26:0] trial1 = {1'b0, partial, 1'b0} - {3'b0, my};
    wire [26:0] trial2 = {1'b0, partial, 1'b0} - {2'b0, my, 1'b0};
    wire [26:0] trial3 = {1'b0, partial, 1'b0} - {1'b0, triple};
    wire [1:0] digit = {!trial2[26], !trial3[26] || (trial2[26] && !trial1[26])};
    wire [23:0] residual = !trial3[26] ? trial3[23:0] :
                           !trial2[26] ? trial2[23:0] :
                           !trial1[26] ? trial1[23:0] : {partial[22:0], 1'b0};

    // Use one carry chain for both positions of the leading one.
    // A one-bit normalization subtracts one from the exponent in the
    // same addition. ROUND follows a right shift and never normalizes.
    wire shift_one = phase == NORMALIZE && !value[31];
    wire [22:0] fraction = shift_one ? value[29:7] : value[30:8];
    wire increment = shift_one ? value[6] && (value[7] || |value[5:0]) :
                                 value[7] && (value[8] || |value[6:0]);
    wire [30:0] rounded = {exponent[7:0], fraction} + {{8{shift_one}}, 22'b0, increment};

    always @(posedge clk) begin
        if (reset) begin
            phase <= IDLE;
        end else if (start) begin
            x <= a;
            y <= b;
            fn <= op;
            phase <= CLASSIFY;
        end else case (phase)
            CLASSIFY: begin
                mx <= {|ex, x[22:0]};
                my <= {|ey, y[22:0]};
                ax <= ex == 0 ? 10'sd1 : {2'b0, ex};
                ay <= ey == 0 ? 10'sd1 : {2'b0, ey};
                sign <= x[31];
                phase <= COMPLETE;
                if (fn == FLOAT) begin
                    value <= converted;
                    exponent <= 10'sd158;
                    phase <= NORMALIZE;
                end else if (fn == FIX) begin
                    if (ex < 127)
                        result <= 0;
                    else if (ex >= 158)
                        result <= x[31] ? 32'h8000_0000 : 32'h7fff_ffff;
                    else begin
                        shift_in <= {2'b01, x[22:0], 7'b0};
                        distance <= 5'd29 - ex[4:0]; // 157 - ex, modulo 32
                        phase <= TRUNCATE;
                    end
                end else if (nan_x || nan_y) begin
                    // Quiet the chosen payload without flipping a NaN
                    // sign for subtraction. A signaling NaN takes priority.
                    result <= (nan_x && !(nan_y && x[22] && !y[22]) ? x : y) | 32'h0040_0000;
                end else if (fn == ADD || fn == SUB) begin
                    if (inf_x && inf_y && x[31] != sy)
                        result <= 32'h7fc0_0000;
                    else if (inf_x)
                        result <= x;
                    else if (inf_y)
                        result <= {sy, y[30:0]};
                    else if (zero_x && zero_y)
                        result <= {x[31] && sy, 31'b0};
                    else if (zero_x)
                        result <= {sy, y[30:0]};
                    else if (zero_y)
                        result <= x;
                    else
                        phase <= (|ex && |ey) ? SORT : UNPACK;
                end else begin
                    sign <= sign_xy;
                    if (fn == MUL ? (inf_x && zero_y) || (zero_x && inf_y) :
                                    (inf_x && inf_y) || (zero_x && zero_y))
                        result <= 32'h7fc0_0000;
                    else if (inf_x || (fn == MUL ? inf_y : zero_y))
                        result <= {sign_xy, 8'hff, 23'b0};
                    else if (zero_x || (fn == MUL ? zero_y : inf_y))
                        result <= {sign_xy, 31'b0};
                    else
                        phase <= UNPACK;
                end
            end
            UNPACK: begin
                if (!mx[23]) begin
                    mx <= mx << 1;
                    ax <= ax - 10'sd1;
                end
                if (!my[23]) begin
                    my <= my << 1;
                    ay <= ay - 10'sd1;
                end
                if (mx[23] && my[23]) case (fn)
                    MUL: begin
                        exponent <= ax + ay - 10'sd126;
                        phase <= PRODUCT;
                    end
                    DIV: if (DIVIDER != 0) begin
                        exponent <= ax - ay + 10'sd127;
                        remaining <= 12;
                        triple <= {2'b0, my} + {1'b0, my, 1'b0};
                        partial <= {1'b0, mx};
                        quotient <= 0;
                        phase <= DIVIDE;
                    end
                    default: phase <= SORT;
                endcase
            end
            SORT: begin
                sign <= larger_y ? sy : x[31];
                subtract <= x[31] != sy;
                big <= {1'b0, larger_y ? my : mx, 7'b0};
                shift_in <= {1'b0, larger_y ? mx : my, 7'b0};
                exponent <= (larger_y ? ay : ax) + 1'b1;
                distance <= |gap[9:5] ? 31 : gap[4:0];
                phase <= ALIGN;
            end
            ALIGN: begin
                aligned <= jammed;
                phase <= SUM;
            end
            SUM: begin
                value <= big + (aligned ^ {32{subtract}}) + {31'b0, subtract};
                phase <= NORMALIZE;
            end
            PRODUCT: begin
                value <= {product[47:17], |product[16:0]};
                phase <= NORMALIZE;
            end
            DIVIDE: if (DIVIDER != 0) begin
                partial <= {residual, 1'b0};
                quotient <= {quotient[21:0], digit};
                remaining <= remaining - 1'b1;
                if (remaining == 0) begin
                    // 26 bits cover a left shift and the guard bit.
                    value <= {quotient, digit, 5'b0, |residual};
                    phase <= NORMALIZE;
                end
            end
            NORMALIZE: begin
                // Every path puts the leading bit at bit 31. The
                // low byte then holds guard, round and sticky bits.
                if (value == 0) begin
                    result <= 0; // exact cancellation or integer zero
                    phase <= COMPLETE;
                end else if (value[31:30] == 2'b01 && exponent >= 10'sd2 &&
                             exponent <= 10'sd255) begin
                    result <= {sign, rounded};
                    phase <= COMPLETE;
                end else if (!value[31]) begin
                    if (value[31:24] == 0) begin
                        value <= value << 8;
                        exponent <= exponent - 10'sd8;
                    end else if (value[31:28] == 0) begin
                        value <= value << 4;
                        exponent <= exponent - 10'sd4;
                    end else if (value[31:30] == 0) begin
                        value <= value << 2;
                        exponent <= exponent - 10'sd2;
                    end else begin
                        value <= value << 1;
                        exponent <= exponent - 10'sd1;
                    end
                end else if (exponent >= 10'sd255) begin
                    result <= {sign, 8'hff, 23'b0};
                    phase <= COMPLETE;
                end else if (exponent < -10'sd23) begin
                    result <= {sign, 31'b0};
                    phase <= COMPLETE;
                end else if (exponent <= 0) begin
                    shift_in <= value;
                    distance <= 5'd1 - exponent[4:0];
                    phase <= TINY;
                end else begin
                    result <= {sign, rounded};
                    phase <= COMPLETE;
                end
            end
            TINY: begin
                value <= jammed;
                exponent <= 0;
                phase <= ROUND;
            end
            ROUND: begin
                result <= {sign, rounded};
                phase <= COMPLETE;
            end
            TRUNCATE: begin
                aligned <= shifted;
                phase <= NEGATE;
            end
            NEGATE: begin
                result <= converted;
                phase <= COMPLETE;
            end
            default: begin end
        endcase
    end
endmodule

// Binary64 operations on pairs of C33 registers, the comparisons of both
// formats and the conversions between them. Rounding, NaNs and conversions
// follow the binary32 unit. The start and completion rules are the same.
// result holds the low word. `next` replaces it with the high word.
module c33_double (
    input  wire        clk, reset, start, next,
    input  wire [3:0]  op,       // bits 11-8 of the instruction
    input  wire [63:0] a, b,     // the unary operations read b
    output wire        done,
    output wire [31:0] result,
    output reg  [3:0]  flags     // C, V, Z, N
);
    localparam [3:0] ADD = 0, SUB = 1, MUL = 2, DIV = 3, CMPD = 4, CMPS = 5,
                     ITOF = 8, UTOF = 9, FTOI = 10, FTOU = 11, WIDEN = 12, NARROW = 13;
    localparam [3:0] IDLE = 0, CLASSIFY = 1, UNPACK = 2, SORT = 3, COARSE = 4,
                     FINE = 5, SUM = 6, PRODUCT = 7, DIVIDE = 8, NORMALIZE = 9,
                     SETTLE = 10, ROUND = 11, TRUNCATE = 12, NEGATE = 13,
                     COMPARE = 14, COMPLETE = 15;
    reg [3:0] phase;
    assign done = phase == COMPLETE;
    reg [63:0] out;
    assign result = out[31:0];

    reg [3:0] fn;
    reg [63:0] x, y;
    wire [10:0] ex = x[62:52], ey = y[62:52];
    wire zero_x = x[62:0] == 0, zero_y = y[62:0] == 0;
    wire nan_x = &ex && |x[51:0], nan_y = &ey && |y[51:0];
    wire inf_x = &ex && !(|x[51:0]), inf_y = &ey && !(|y[51:0]);
    wire sy = y[63] ^ (fn == SUB);
    wire sign_xy = x[63] ^ y[63];
    // A single operand sits in the low word.
    wire [7:0] es = y[30:23];
    wire signed_int = fn == ITOF || fn == FTOI;

    reg sign;
    reg [52:0] mx, my;
    reg signed [12:0] ax, ay, exponent;
    reg [63:0] value;
    reg [5:0] distance;

    // As in binary32, both conversions share a conditional negation.
    wire [31:0] word_in = phase == CLASSIFY ? y[31:0] : value[31:0];
    wire negate = phase == CLASSIFY ? signed_int && y[31] : sign;
    wire [31:0] converted = (word_in ^ {32{negate}}) + {31'b0, negate};

    // Shift right in two steps and jam the discarded bits into the low bit.
    reg [63:0] big, aligned;
    reg subtract, tiny;
    wire [63:0] coarse = aligned >> {distance[5:4], 4'b0};
    wire coarse_lost = (distance[4] && |aligned[15:0]) || (distance[5] && |aligned[31:0]) ||
                       (&distance[5:4] && |aligned[47:32]);
    wire [63:0] fine = aligned >> distance[3:0];
    wire fine_lost = |(aligned[14:0] & ~(15'h7fff << distance[3:0]));
    wire signed [12:0] gap = ax >= ay ? ax - ay : ay - ax;
    wire larger_y = ax < ay || (ax == ay && mx < my);

    // Split the fractions into 26 by 13 bit products, one DSP each, with
    // the output registers of the DSP. The leading ones add mx plus the
    // fraction of y, shifted left by 52.
    reg [38:0] low_m [0:3], high_m [0:3], low_p [0:3], high_p [0:3];
    reg [64:0] part [0:3];
    reg [78:0] half_low, half_high;
    reg [53:0] lead;
    reg [105:0] product;
    integer k;
    always @(posedge clk) begin
        for (k = 0; k < 4; k = k + 1) begin
            low_m[k] <= mx[25:0] * my[13*k +: 13];
            high_m[k] <= mx[51:26] * my[13*k +: 13];
            low_p[k] <= low_m[k];
            high_p[k] <= high_m[k];
            part[k] <= {26'b0, low_p[k]} + {high_p[k], 26'b0};
        end
        half_low <= {14'b0, part[0]} + {1'b0, part[1], 13'b0};
        half_high <= {14'b0, part[2]} + {1'b0, part[3], 13'b0};
        lead <= {1'b0, mx} + {2'b0, my[51:0]};
        product <= {27'b0, half_low} + {1'b0, half_high, 26'b0} + {lead, 52'b0};
    end

    // Two quotient bits per cycle, as in the binary32 unit.
    reg [53:0] partial;
    reg [54:0] triple;
    reg [53:0] quotient;
    reg [4:0] remaining;
    wire [55:0] trial1 = {1'b0, partial, 1'b0} - {3'b0, my};
    wire [55:0] trial2 = {1'b0, partial, 1'b0} - {2'b0, my, 1'b0};
    wire [55:0] trial3 = {1'b0, partial, 1'b0} - {1'b0, triple};
    wire [1:0] digit = {!trial2[55], !trial3[55] || (trial2[55] && !trial1[55])};
    wire [52:0] residual = !trial3[55] ? trial3[52:0] :
                           !trial2[55] ? trial2[52:0] :
                           !trial1[55] ? trial1[52:0] : {partial[51:0], 1'b0};

    // As in binary32, select the fraction before the rounding adder.
    wire shift_one = phase == NORMALIZE && !value[63];
    wire [51:0] fraction = shift_one ? value[61:10] : value[62:11];
    wire increment = shift_one ? value[9] && (value[10] || |value[8:0]) :
                                 value[10] && (value[11] || |value[9:0]);
    wire [62:0] rounded = {exponent[10:0], fraction} + {{11{shift_one}}, 51'b0, increment};
    // The leading one of a narrowed value is already at bit 63.
    wire narrow_increment = value[39] && (value[40] || |value[38:0]);
    wire [30:0] narrowed = {exponent[7:0], value[62:40]} + {30'b0, narrow_increment};
    wire single = fn == NARROW;

    // Compare magnitudes by halves. A single occupies only the high half.
    wire [31:0] cx = fn == CMPS ? x[31:0] : x[63:32];
    wire [31:0] cy = fn == CMPS ? y[31:0] : y[63:32];
    reg sx_q, sy_q, less_high, same_high, less_low, same_low, unordered, both_zero;
    wire magnitude_less = less_high || (same_high && less_low);
    wire magnitude_same = same_high && same_low;

    always @(posedge clk) begin
        sx_q <= cx[31];
        sy_q <= cy[31];
        less_high <= cx[30:0] < cy[30:0];
        same_high <= cx[30:0] == cy[30:0];
        less_low <= fn != CMPS && x[31:0] < y[31:0];
        same_low <= fn == CMPS || x[31:0] == y[31:0];
        unordered <= fn == CMPS ? x[30:0] > 31'h7f80_0000 || y[30:0] > 31'h7f80_0000 :
                                  nan_x || nan_y;
        both_zero <= fn == CMPS ? x[30:0] == 0 && y[30:0] == 0 : zero_x && zero_y;

        if (next)
            out[31:0] <= out[63:32];
        if (reset) begin
            phase <= IDLE;
        end else if (start) begin
            x <= a;
            y <= b;
            fn <= op;
            phase <= CLASSIFY;
        end else case (phase)
            CLASSIFY: begin
                mx <= {|ex, x[51:0]};
                my <= {|ey, y[51:0]};
                ax <= ex == 0 ? 13'sd1 : {2'b0, ex};
                ay <= ey == 0 ? 13'sd1 : {2'b0, ey};
                sign <= x[63];
                tiny <= 0;
                phase <= COMPLETE;
                case (fn)
                    CMPD, CMPS: phase <= COMPARE;
                    ITOF, UTOF: begin
                        sign <= signed_int && y[31];
                        value <= {converted, 32'b0};
                        exponent <= 13'sd1054;
                        phase <= NORMALIZE;
                    end
                    FTOI, FTOU: begin
                        sign <= signed_int && y[63];
                        distance <= {1'b0, 5'd30 - ey[4:0]}; // 1054 - ey, modulo 32
                        if (ey < 1023 || (!signed_int && y[63]))
                            out <= 0;
                        else if (ey >= (signed_int ? 1054 : 1055))
                            out <= !signed_int ? 64'hffff_ffff :
                                   y[63] ? 64'h8000_0000 : 64'h7fff_ffff;
                        else
                            phase <= TRUNCATE;
                    end
                    WIDEN: begin
                        sign <= y[31];
                        value <= {|es, y[22:0], 40'b0};
                        exponent <= {5'b0, es} + (es == 0 ? 13'sd897 : 13'sd896);
                        if (&es)
                            out <= {y[31], 11'h7ff, |y[22:0], y[21:0], 29'b0};
                        else if (y[30:0] == 0)
                            out <= {y[31], 63'b0};
                        else
                            phase <= NORMALIZE;
                    end
                    NARROW: begin
                        sign <= y[63];
                        value <= {1'b1, y[51:0], 11'b0};
                        exponent <= {2'b0, ey} - 13'sd896;
                        if (&ey)
                            out <= {32'b0, y[63], 8'hff, nan_y, y[50:29]};
                        else if (ey == 0)
                            out <= {32'b0, y[63], 31'b0};
                        else
                            phase <= NORMALIZE;
                    end
                    default: if (nan_x || nan_y) begin
                        out <= (nan_x && !(nan_y && x[51] && !y[51]) ? x : y) |
                               64'h0008_0000_0000_0000;
                    end else if (fn == ADD || fn == SUB) begin
                        if (inf_x && inf_y && x[63] != sy)
                            out <= 64'h7ff8_0000_0000_0000;
                        else if (inf_x)
                            out <= x;
                        else if (inf_y)
                            out <= {sy, y[62:0]};
                        else if (zero_x && zero_y)
                            out <= {x[63] && sy, 63'b0};
                        else if (zero_x)
                            out <= {sy, y[62:0]};
                        else if (zero_y)
                            out <= x;
                        else
                            // Subnormals need no normalization before a sum.
                            phase <= SORT;
                    end else begin
                        sign <= sign_xy;
                        if (fn == MUL ? (inf_x && zero_y) || (zero_x && inf_y) :
                                        (inf_x && inf_y) || (zero_x && zero_y))
                            out <= 64'h7ff8_0000_0000_0000;
                        else if (inf_x || (fn == MUL ? inf_y : zero_y))
                            out <= {sign_xy, 11'h7ff, 52'b0};
                        else if (zero_x || (fn == MUL ? zero_y : inf_y))
                            out <= {sign_xy, 63'b0};
                        else
                            phase <= UNPACK;
                    end
                endcase
            end
            UNPACK: begin
                if (mx[52:45] == 0) begin
                    mx <= mx << 8;
                    ax <= ax - 13'sd8;
                end else if (!mx[52]) begin
                    mx <= mx << 1;
                    ax <= ax - 13'sd1;
                end
                if (my[52:45] == 0) begin
                    my <= my << 8;
                    ay <= ay - 13'sd8;
                end else if (!my[52]) begin
                    my <= my << 1;
                    ay <= ay - 13'sd1;
                end
                // The first product stage samples the operands here too.
                remaining <= fn == MUL ? 5'd4 : 5'd27;
                exponent <= fn == MUL ? ax + ay - 13'sd1022 : ax - ay + 13'sd1023;
                triple <= {2'b0, my} + {1'b0, my, 1'b0};
                partial <= {1'b0, mx};
                if (mx[52] && my[52])
                    phase <= fn == MUL ? PRODUCT : DIVIDE;
            end
            SORT: begin
                sign <= larger_y ? sy : x[63];
                subtract <= x[63] != sy;
                big <= {1'b0, larger_y ? my : mx, 10'b0};
                aligned <= {1'b0, larger_y ? mx : my, 10'b0};
                exponent <= (larger_y ? ay : ax) + 13'sd1;
                distance <= |gap[12:6] ? 6'd63 : gap[5:0];
                phase <= COARSE;
            end
            COARSE: begin
                aligned <= {coarse[63:1], coarse[0] || coarse_lost};
                phase <= FINE;
            end
            FINE: begin
                aligned <= {fine[63:1], fine[0] || fine_lost};
                phase <= tiny ? SETTLE : SUM;
            end
            SUM: begin
                value <= big + (aligned ^ {64{subtract}}) + {63'b0, subtract};
                phase <= NORMALIZE;
            end
            PRODUCT: begin
                remaining <= remaining - 1'b1;
                value <= {product[105:43], |product[42:0]};
                if (remaining == 0)
                    phase <= NORMALIZE;
            end
            DIVIDE: begin
                partial <= {residual, 1'b0};
                quotient <= {quotient[51:0], digit};
                remaining <= remaining - 1'b1;
                value <= {quotient, digit, 7'b0, |residual};
                if (remaining == 0)
                    phase <= NORMALIZE;
            end
            NORMALIZE: begin
                aligned <= value;
                distance <= 6'd1 - exponent[5:0];
                if (value == 0) begin
                    out <= 0;
                    phase <= COMPLETE;
                end else if (value[63:62] == 2'b01 && exponent >= 13'sd2 &&
                             exponent <= 13'sd2047) begin
                    out <= {sign, rounded};
                    phase <= COMPLETE;
                end else if (!value[63]) begin
                    if (value[63:32] == 0) begin
                        value <= value << 32;
                        exponent <= exponent - 13'sd32;
                    end else if (value[63:48] == 0) begin
                        value <= value << 16;
                        exponent <= exponent - 13'sd16;
                    end else if (value[63:56] == 0) begin
                        value <= value << 8;
                        exponent <= exponent - 13'sd8;
                    end else if (value[63:60] == 0) begin
                        value <= value << 4;
                        exponent <= exponent - 13'sd4;
                    end else if (value[63:62] == 0) begin
                        value <= value << 2;
                        exponent <= exponent - 13'sd2;
                    end else begin
                        value <= value << 1;
                        exponent <= exponent - 13'sd1;
                    end
                end else if (exponent >= (single ? 13'sd255 : 13'sd2047)) begin
                    out <= single ? {32'b0, sign, 8'hff, 23'b0} : {sign, 11'h7ff, 52'b0};
                    phase <= COMPLETE;
                end else if (exponent < (single ? -13'sd23 : -13'sd52)) begin
                    out <= single ? {32'b0, sign, 31'b0} : {sign, 63'b0};
                    phase <= COMPLETE;
                end else if (exponent <= 0) begin
                    tiny <= 1;
                    phase <= COARSE;
                end else begin
                    phase <= ROUND;
                    if (!single) begin
                        out <= {sign, rounded};
                        phase <= COMPLETE;
                    end
                end
            end
            SETTLE: begin
                value <= aligned;
                exponent <= 0;
                phase <= ROUND;
            end
            ROUND: begin
                out <= single ? {32'b0, sign, narrowed} : {sign, rounded};
                phase <= COMPLETE;
            end
            TRUNCATE: begin
                value <= {32'b0, {1'b1, my[51:21]} >> distance[4:0]};
                phase <= NEGATE;
            end
            NEGATE: begin
                out[31:0] <= converted;
                phase <= COMPLETE;
            end
            // An unordered result sets only C: the ordered branches are
            // jrlt, jrle, jrugt and jruge, and none of them is taken.
            COMPARE: begin
                flags <= 0;
                if (unordered)
                    flags <= 4'b1000;
                else if (both_zero || (sx_q == sy_q && magnitude_same))
                    flags <= 4'b0010;
                else if (sx_q != sy_q ? sx_q : magnitude_less != sx_q)
                    flags <= 4'b1001;
                phase <= COMPLETE;
            end
            default: begin end
        endcase
    end
endmodule
