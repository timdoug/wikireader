// The guest's pixel tests also run in the full CPU. Check the datapath
// separately so a lane or rounding regression takes seconds to find.
module c33_pixel_test;
    reg clk = 0, active = 0, sat = 0;
    reg [31:0] dst, src;
    wire [31:0] result;
    c33_pixel dut (.*);
    always #5 clk = !clk;

    integer i;
    reg [31:0] want;
    initial begin
        for (i = 0; i <= 255 * 255; i = i + 1)
            if ((i >> 8) + dut.correction(i[15:0]) != (i + 127) / 255)
                $fatal(1, "incorrect rounding for product %0d", i);
        for (i = 0; i < 65536; i = i + 1) begin
            // Every pair of byte values, with different adjacent lanes.
            active = 1;
            sat = 1;
            src = {4{i[7:0]}} ^ 32'h20fa0035;
            dst = {4{i[15:8]}} ^ 32'hff1c0093;
            for (integer j = 0; j < 32; j = j + 8) begin
                integer sum;
                sum = src[j+:8] + dst[j+:8];
                want[j+:8] = sum > 255 ? 255 : sum;
            end
            @(negedge clk);
            if (result !== want)
                $fatal(1, "addsat.b %h %h got %h expected %h", dst, src, result, want);

            // Every alpha with every value in each lane.
            sat = 0;
            src = {~i[15:0], 8'h5a, i[7:0]};
            dst = {4{i[15:8]}} ^ 32'h20fa0035;
            for (integer j = 0; j < 32; j = j + 8)
                want[j+:8] = (dst[j+:8] * i[7:0] + 127) / 255;
            repeat (2) @(negedge clk);
            if (result !== want)
                $fatal(1, "mul8x4 %h %h got %h expected %h", dst, src, result, want);
        end
        $display("C33 pixel datapath passed 65536 vectors per instruction");
        $finish;
    end
endmodule
