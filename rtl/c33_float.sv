// Binary32 operations on ordinary C33 registers. Round to nearest even,
// gradual underflow, with the same NaNs and conversions as C33 soft-fp.
// The caller can repeat start while execute stalls. Hold the completed
// result through writeback, until the next start.
module c33_float (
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

    // An alignment shift jams the discarded bits into the low bit.
    // Leave enough guard bits for a borrow and a normalization shift.
    function automatic [31:0] right_jam(input [31:0] v, input [4:0] n);
        reg [31:0] mask;
        begin
            mask = ~(32'hffff_ffff << n);
            right_jam = (v >> n) | {31'b0, |(v & mask)};
        end
    endfunction
    reg [31:0] big, small_mag, aligned;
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

    // Add the increment to the packed exponent and fraction. This also
    // carries the largest subnormal into the smallest normal, or a maximum
    // finite number into infinity.
    wire increment = value[7] && (value[8] || |value[6:0]);
    wire [30:0] rounded = {exponent[7:0], value[30:8]} + {30'b0, increment};

    // Common products, quotients and sums need at most one left
    // shift. In that case the exponent decrement and the rounding
    // increment share one carry chain.
    wire shift_increment = value[6] && (value[7] || |value[5:0]);
    wire [30:0] shift_rounded = {exponent[7:0], value[29:7]} +
                                {8'hff, 22'b0, shift_increment};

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
                    value <= x[31] ? -x : x;
                    exponent <= 10'sd158;
                    phase <= NORMALIZE;
                end else if (fn == FIX) begin
                    if (ex < 127)
                        result <= 0;
                    else if (ex >= 158)
                        result <= x[31] ? 32'h8000_0000 : 32'h7fff_ffff;
                    else begin
                        distance <= 5'd29 - ex[4:0]; // 157 - ex, modulo 32
                        phase <= TRUNCATE;
                    end
                end else if (nan_x || nan_y) begin
                    // Quiet the chosen payload without flipping a NaN
                    // sign for subtraction. A signaling NaN takes priority.
                    result <= (nan_x && !(nan_y && x[22] && !y[22]) ? x : y) | 32'h0040_0000;
                end else if (fn == ADD || fn == SUB) begin
                    if (inf_x && inf_y && x[31] != sy)
                        result <= 32'h7fff_ffff;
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
                        result <= 32'h7fff_ffff;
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
                    DIV: begin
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
                small_mag <= {1'b0, larger_y ? mx : my, 7'b0};
                exponent <= (larger_y ? ay : ax) + 1'b1;
                distance <= |gap[9:5] ? 31 : gap[4:0];
                phase <= ALIGN;
            end
            ALIGN: begin
                aligned <= right_jam(small_mag, distance);
                phase <= SUM;
            end
            SUM: begin
                value <= subtract ? big - aligned : big + aligned;
                phase <= NORMALIZE;
            end
            PRODUCT: begin
                value <= {product[47:17], |product[16:0]};
                phase <= NORMALIZE;
            end
            DIVIDE: begin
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
                    result <= {sign, shift_rounded};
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
                    distance <= 5'd1 - exponent[4:0];
                    phase <= TINY;
                end else begin
                    result <= {sign, rounded};
                    phase <= COMPLETE;
                end
            end
            TINY: begin
                value <= right_jam(value, distance);
                exponent <= 0;
                phase <= ROUND;
            end
            ROUND: begin
                result <= {sign, rounded};
                phase <= COMPLETE;
            end
            TRUNCATE: begin
                value <= {1'b0, mx, 7'b0} >> distance;
                phase <= NEGATE;
            end
            NEGATE: begin
                result <= sign ? -value : value;
                phase <= COMPLETE;
            end
            default: begin end
        endcase
    end
endmodule
