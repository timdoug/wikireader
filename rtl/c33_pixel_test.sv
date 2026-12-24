// The guest's pixel tests also run in the full CPU. Check the datapath
// separately so a lane or rounding regression takes seconds to find.
module c33_pixel_test;
    reg clk = 0, active = 0, sat = 0;
    reg [23:0] pen;
    reg [31:0] dst, src;
    wire [31:0] result;
    c33_pixel dut (.*);
    always #5 clk = !clk;

    function automatic [15:0] blend(input [15:0] d, input [7:0] a);
        integer red, green, blue;
        begin
            red = d[15:11];
            green = d[10:5];
            blue = d[4:0];
            red = (pen[23:16] * a + 127) / 255 +
                  ((red * 8 + red / 4) * (255 - a) + 127) / 255;
            green = (pen[15:8] * a + 127) / 255 +
                    ((green * 4 + green / 16) * (255 - a) + 127) / 255;
            blue = (pen[7:0] * a + 127) / 255 +
                   ((blue * 8 + blue / 4) * (255 - a) + 127) / 255;
            blend = {red[7:3], green[7:2], blue[7:3]};
        end
    endfunction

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

            // Every mask and pen intensity in each channel, against
            // complementary backgrounds and with independent masks.
            sat = 0;
            pen = {3{i[15:8]}} ^ 24'ha020d4;
            dst = {~i[15:0], i[15:0]};
            src = {i[15:0], ~i[7:0], i[7:0]};
            want = {blend(dst[31:16], src[15:8]), blend(dst[15:0], src[7:0])};
            repeat (2) @(negedge clk);
            if (result !== want)
                $fatal(1, "blend565 %h %h pen %h got %h expected %h", dst, src, pen, result, want);
        end
        $display("C33 pixel datapath passed 65536 vectors per instruction");
        $finish;
    end
endmodule
