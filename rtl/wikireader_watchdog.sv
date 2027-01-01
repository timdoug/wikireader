// The S1C33E07 watchdog timer, offsets 0x660 to 0x66f: a 30-bit counter of
// MCLK that resets the chip when it passes the comparison value.
//
//   0x660  write protection: 0x96 unlocks the enable and comparison registers
//   0x662  enable: bit 4 runs the counter, bit 0 enables the reset output and
//          bit 1 the NMI output, which isn't connected
//   0x664  comparison value, one word or two halfwords
//   0x668  counter, read only
//   0x66c  bit 0 clears the counter; works under write protection
module wikireader_watchdog (
    input wire clk, reset,
    // One MCLK, while the clock unit's gate for the watchdog is open.
    input wire tick,
    input wire write,
    input wire [3:0] offset,
    input wire [1:0] size,
    input wire [31:0] wdata,
    output reg [31:0] rdata,
    // High for one clock.
    output reg expired
);
    reg unlocked;
    reg [6:0] enable;
    reg [29:0] compare, count;
    wire match = count == compare;
    wire step = tick && enable[4];

    always @* begin
        case (offset)
            4'h0: rdata = unlocked ? 32'h96 : 32'h0;
            4'h2: rdata = {25'b0, enable};
            4'h4: rdata = {2'b0, compare};
            4'h6: rdata = {18'b0, compare[29:16]};
            4'h8: rdata = {2'b0, count};
            4'ha: rdata = {18'b0, count[29:16]};
            default: rdata = 0;
        endcase
    end

    always @(posedge clk) begin
        expired <= step && match && enable[0];
        if (step)
            count <= match ? 30'd0 : count + 1'b1;
        if (write) begin
            if (offset == 4'h0)
                unlocked <= wdata[15:0] == 16'h0096;
            if (offset == 4'h2 && unlocked)
                enable <= wdata[6:0] & 7'h73;
            if (offset == 4'h4 && unlocked) begin
                compare[15:0] <= wdata[15:0];
                if (size == 2)
                    compare[29:16] <= wdata[29:16];
            end
            if (offset == 4'h6 && unlocked)
                compare[29:16] <= wdata[13:0];
            if (offset == 4'hc && wdata[0])
                count <= 0;
        end
        if (reset) begin
            unlocked <= 0;
            enable <= 0;
            compare <= 0;
            count <= 0;
            expired <= 0;
        end
    end
endmodule
