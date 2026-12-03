// S1C33 interrupt registers for the board's timers and serial interfaces.
module wikireader_itc (
    input wire clk, reset, write,
    input wire [5:0] offset,
    input wire [1:0] size,
    input wire [31:0] wdata,
    output wire [31:0] rdata,
    input wire [5:0] timer_a, timer_b, serial_flags,
    input wire key_event,
    output wire irq_valid, wake,
    output wire [7:0] irq_vector,
    output wire [3:0] irq_level
);
    // Offsets within the register area starting at 0x260.
    reg [7:0] regs [0:63];
    wire [5:0] base = {offset[5:2], 2'b0};
    wire [31:0] word = {regs[base + 6'd3], regs[base + 6'd2], regs[base + 6'd1], regs[base]};
    wire [31:0] write_data = wdata << {offset[1:0], 3'b0};
    wire [3:0] lanes = (size == 0 ? 4'b0001 : size == 1 ? 4'b0011 : 4'b1111) << offset[1:0];
    wire w1c = regs[63][0];
    assign rdata = word >> {offset[1:0], 3'b0};

    genvar i;
    generate for (i = 0; i < 64; i = i + 1) begin : register_byte
        localparam [5:0] ADDRESS = 6'(i);
        wire byte_write = write && base[5:2] == ADDRESS[5:2] && lanes[i%4];
        wire [7:0] data = write_data[8*(i%4) +: 8];
        wire [7:0] events;
        if (i == 32) begin : keys
            assign events = {3'b0, key_event, 4'b0};
        end else if (i >= 34 && i <= 36) begin : timers
            localparam integer even = 2 * (i - 34);
            assign events = {timer_a[even+1], timer_b[even+1], 2'b0,
                             timer_a[even], timer_b[even], 2'b0};
        end else if (i == 38) begin : serial
            assign events = {2'b0, serial_flags};
        end else begin : other
            assign events = 0;
        end

        always @(posedge clk) begin
            if (reset)
                regs[i] <= i == 63 ? 8'h01 : 8'h00;
            else if (byte_write && i != 58)
                regs[i] <= ((i >= 32 && i < 48 && w1c) ? regs[i] & ~data : data) | events;
            else
                regs[i] <= regs[i] | events;
        end
    end endgenerate

    wire [18:0] pending;
    wire [56:0] levels;
    assign pending[0] = regs[16][4] && regs[32][4];
    assign levels[2:0] = regs[2][2:0];
    generate for (i = 0; i < 6; i = i + 1) begin : timer_irq
        localparam integer SHIFT = i % 2 == 0 ? 0 : 4;
        wire [7:0] irq = regs[18+i/2] & regs[34+i/2];
        assign pending[2*i+1 +: 2] = irq[SHIFT+2 +: 2];
        assign levels[6*i+3 +: 6] = {2{regs[6+i/2][SHIFT +: 3]}};
    end endgenerate
    assign pending[18:13] = regs[22][5:0] & regs[38][5:0];
    assign levels[47:39] = {3{regs[9][6:4]}};
    assign levels[56:48] = {3{regs[10][2:0]}};

    function automatic [10:0] select_irq(input [18:0] requests, input [56:0] priorities);
        reg [10:0] tree [0:62];
        integer n;
        for (n = 0; n < 32; n = n + 1) begin
            tree[n + 31] = 0;
            if (n < 19 && requests[n]) begin
                tree[n + 31][10:8] = priorities[n*3 +: 3];
                if (n == 0)
                    tree[n + 31][7:0] = 8'd20;
                else if (n < 13)
                    tree[n + 31][7:0] = 8'd30 + 8'(4*((n-1)/2) + (n-1)%2);
                else
                    tree[n + 31][7:0] = 8'd56 + 8'(n - 13 + (n >= 16 ? 1 : 0));
            end
        end
        for (n = 30; n >= 0; n = n - 1)
            tree[n] = tree[2*n+1][10:8] >= tree[2*n+2][10:8] ? tree[2*n+1] : tree[2*n+2];
        select_irq = tree[0];
    endfunction

    wire [10:0] selected = select_irq(pending, levels);
    assign irq_vector = selected[7:0];
    assign irq_level = {1'b0, selected[10:8]};
    assign irq_valid = irq_level != 0;
    // Enabled wake causes also release HALT with PSR.IE clear.
    assign wake = |pending;
endmodule
