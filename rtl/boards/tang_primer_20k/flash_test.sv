// Compare a continuous SPI read, including the 64 KiB wrap, with the raw dump.
module primer_flash_test;
    reg clk = 0, reset = 1, cs_n = 1, sck = 0, mosi = 0;
    wire miso;
    always #1 clk = ~clk;
    wikireader_flash flash (.*);

    task transfer(input reg [7:0] tx, output reg [7:0] rx);
        integer bit_number;
        for (bit_number = 7; bit_number >= 0; bit_number = bit_number - 1) begin
            mosi = tx[bit_number];
            @(negedge clk);
            rx[bit_number] = miso;
            sck = 1;
            @(negedge clk);
            sck = 0;
            @(negedge clk);
        end
    endtask

    string path;
    reg [7:0] expected [0:65535];
    reg [7:0] received;
    integer fd, index;
    initial begin
        if (!$value$plusargs("flash=%s", path))
            $fatal(1, "Missing flash dump path");
        fd = $fopen(path, "rb");
        if (!fd || $fread(expected, fd) != 65536)
            $fatal(1, "Couldn't read 64 KiB from %s", path);
        $fclose(fd);
        @(negedge clk);
        reset = 0;
        cs_n = 0;
        transfer(8'h03, received);
        repeat (3) transfer(8'h00, received);
        for (index = 0; index <= 65536; index = index + 1) begin
            transfer(8'h00, received);
            if (received !== expected[index[15:0]])
                $fatal(1, "Flash[%h] returned %h, expected %h",
                       index[15:0], received, expected[index[15:0]]);
        end
        $display("All 65536 flash bytes and address wrap matched %s", path);
        $finish;
    end
endmodule
