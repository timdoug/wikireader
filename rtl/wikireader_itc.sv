// S1C33 interrupt registers for the board's timers, serial interfaces and
// port and key inputs.
module wikireader_itc #(
    // Read registers back from a RAM outside the block, as in
    // wikireader_lcdc.
    parameter SHARED_STORAGE = 0,
    // The fabric can align the read with its other byte-addressed words.
    parameter WORD_READ = 0
) (
    input wire clk, reset, write,
    input wire [5:0] offset,
    input wire [1:0] size,
    input wire [31:0] wdata,
    output wire [31:0] rdata,
    output wire [3:0] storage_lanes,
    output wire [31:0] storage_wdata,
    input wire [31:0] storage_word,
    input wire [5:0] timer_a, timer_b, serial_flags,
    // Key input 0, and port inputs 0-3 and key input 1 (vectors 16-19, 21).
    input wire key_event,
    input wire [4:0] input_events,
    output wire irq_valid, wake,
    output wire [7:0] irq_vector,
    output wire [3:0] irq_level
);
    // Offsets within the register area starting at 0x260. Flip-flops hold
    // the flag bytes with a source on this board and the bytes that select
    // or rank a request; every other byte is read back from the register
    // RAM.
    reg [7:0] regs [0:63];
    wire [5:0] base = {offset[5:2], 2'b0};
    wire [31:0] stored_word;
    wire [31:0] word;
    wire [31:0] write_data = wdata << {offset[1:0], 3'b0};
    wire [3:0] lanes = (size == 0 ? 4'b0001 : size == 1 ? 4'b0011 : 4'b1111) << offset[1:0];
    wire w1c = regs[63][0];
    assign rdata = WORD_READ ? word : word >> {offset[1:0], 3'b0};

    // Byte 58 is read-only zero.
    wire [3:0] stored_lanes = {4{write}} & lanes & ~{1'b0, base[5:2] == 4'd14, 2'b0};
    wire [31:0] stored_data = base[5:4] == 2'b10 && w1c ? stored_word & ~write_data : write_data;
    assign storage_lanes = SHARED_STORAGE ? stored_lanes : 4'b0;
    assign storage_wdata = stored_data;
    generate if (SHARED_STORAGE) begin : shared
        assign stored_word = storage_word;
    end else begin : local_ram
        wikireader_reg_ram #(.ADDR_BITS(4), .INITIAL(512'h01 << 8*63)) storage (
            .clk(clk), .reset(reset), .lanes(stored_lanes),
            .waddr(base[5:2]), .raddr(base[5:2]), .wdata(stored_data), .rdata(stored_word)
        );
    end endgenerate

    function automatic in_logic(input integer n);
        in_logic = n <= 2 || (n >= 6 && n <= 10) || n == 16 || (n >= 18 && n <= 20) ||
                   n == 22 || n == 32 || (n >= 34 && n <= 36) || n == 38 || n == 63;
    endfunction

    genvar i;
    generate for (i = 0; i < 64; i = i + 1) begin : register_byte
        localparam [5:0] ADDRESS = 6'(i);
        wire byte_write = write && base[5:2] == ADDRESS[5:2] && lanes[i%4];
        wire [7:0] data = write_data[8*(i%4) +: 8];
        wire [7:0] events;
        if (i == 32) begin : keys
            assign events = {2'b0, input_events[4], key_event, input_events[3:0]};
        end else if (i >= 34 && i <= 36) begin : timers
            localparam integer even = 2 * (i - 34);
            assign events = {timer_a[even+1], timer_b[even+1], 2'b0,
                             timer_a[even], timer_b[even], 2'b0};
        end else if (i == 38) begin : serial
            assign events = {2'b0, serial_flags};
        end else begin : other
            assign events = 0;
        end

        if (i < 4) begin : read_lane
            assign word[8*i +: 8] = base == 6'd32 && in_logic(32 + i) ? regs[32 + i] :
                                    base == 6'd36 && in_logic(36 + i) ? regs[36 + i] :
                                    stored_word[8*i +: 8];
        end
        if (in_logic(i)) begin : held
            always @(posedge clk) begin
                if (reset)
                    regs[i] <= i == 63 ? 8'h01 : 8'h00;
                else if (byte_write)
                    regs[i] <= ((i >= 32 && i < 48 && w1c) ? regs[i] & ~data : data) | events;
                else
                    regs[i] <= regs[i] | events;
            end
        end
    end endgenerate

    wire [23:0] pending;
    wire [71:0] levels;
    assign pending[0] = regs[16][4] && regs[32][4];
    assign levels[2:0] = regs[2][2:0];
    // Port inputs 0-3 and key input 1.
    assign pending[23:19] = {regs[16][5] && regs[32][5], regs[16][3:0] & regs[32][3:0]};
    assign levels[71:57] = {regs[2][6:4], regs[1][6:4], regs[1][2:0], regs[0][6:4], regs[0][2:0]};
    generate for (i = 0; i < 6; i = i + 1) begin : timer_irq
        localparam integer SHIFT = i % 2 == 0 ? 0 : 4;
        wire [7:0] irq = regs[18+i/2] & regs[34+i/2];
        assign pending[2*i+1 +: 2] = irq[SHIFT+2 +: 2];
        assign levels[6*i+3 +: 6] = {2{regs[6+i/2][SHIFT +: 3]}};
    end endgenerate
    assign pending[18:13] = regs[22][5:0] & regs[38][5:0];
    assign levels[47:39] = {3{regs[9][6:4]}};
    assign levels[56:48] = {3{regs[10][2:0]}};

    // Sources sharing a priority register form one candidate, the lowest
    // pending source of the group. The highest level wins and the lowest
    // source wins a tie, so the candidates are in vector order: port inputs
    // 0-3, key inputs 0 and 1, the timers and the serial interfaces.
    wire [153:0] candidates;
    assign candidates[11*4 +: 11] = pending[0] ? {levels[2:0], 8'd20} : 11'b0;
    generate for (i = 0; i < 5; i = i + 1) begin : input_candidate
        localparam [7:0] VECTOR = i == 4 ? 8'd21 : 8'd16 + 8'(i);
        localparam integer SLOT = i == 4 ? 5 : i;
        assign candidates[11*SLOT +: 11] = pending[19+i] ? {levels[57+3*i +: 3], VECTOR} : 11'b0;
    end endgenerate
    generate for (i = 0; i < 6; i = i + 1) begin : timer_candidate
        wire [1:0] request = pending[2*i+1 +: 2];
        assign candidates[11*(i+6) +: 11] = request == 0 ? 11'b0 :
            {levels[6*i+3 +: 3], 8'd30 + 8'(4*i) + {7'b0, !request[0]}};
    end endgenerate
    generate for (i = 0; i < 2; i = i + 1) begin : serial_candidate
        wire [2:0] request = pending[13+3*i +: 3];
        assign candidates[11*(i+12) +: 11] = request == 0 ? 11'b0 :
            {levels[39+9*i +: 3], 8'd56 + 8'(4*i) + {6'b0, request[0] ? 2'd0 : request[1] ? 2'd1 : 2'd2}};
    end endgenerate

    function automatic [10:0] select_irq(input [153:0] choices);
        reg [10:0] tree [0:30];
        integer n;
        for (n = 0; n < 16; n = n + 1)
            tree[n + 15] = n < 14 ? choices[11*n +: 11] : 11'b0;
        for (n = 14; n >= 0; n = n - 1)
            tree[n] = tree[2*n+1][10:8] >= tree[2*n+2][10:8] ? tree[2*n+1] : tree[2*n+2];
        select_irq = tree[0];
    endfunction

    // The winner is registered, which keeps the priority tree out of the
    // core's level comparison. A request reaches the core one clock after
    // its flag and enable are both set.
    reg [10:0] selected;
    always @(posedge clk)
        if (reset) selected <= 0;
        else selected <= select_irq(candidates);
    assign irq_vector = selected[7:0];
    assign irq_level = {1'b0, selected[10:8]};
    assign irq_valid = irq_level != 0;
    // Enabled wake causes also release HALT with PSR.IE clear.
    assign wake = |pending;
endmodule
