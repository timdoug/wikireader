`timescale 1ns/1ps

module primer_touch_test;
    localparam integer CLOCK_HZ = 2400000;
    localparam integer BIT_CLOCKS = CLOCK_HZ / 9600;

    reg clk = 0, reset = 1, external_rx = 1;
    always #5 clk = !clk;
    tri1 scl, sda;
    wire master_scl_low, master_sda_low, panel_reset_n, int_low, guest_rx;
    reg slave_scl_low = 0, slave_sda_low = 0;
    assign scl = master_scl_low || slave_scl_low ? 1'b0 : 1'bz;
    assign sda = master_sda_low || slave_sda_low ? 1'b0 : 1'bz;

    primer_touch_input #(.CLOCK_HZ(CLOCK_HZ)) dut (
        .clk(clk), .reset(reset), .external_rx(external_rx), .scl_in(scl), .sda_in(sda),
        .scl_low(master_scl_low), .sda_low(master_sda_low),
        .panel_reset_n(panel_reset_n), .int_low(int_low), .guest_rx(guest_rx)
    );

    task automatic wait_start;
        do @(negedge sda); while (scl !== 1'b1);
    endtask

    task automatic wait_stop;
        do @(posedge sda); while (scl !== 1'b1);
    endtask

    task automatic receive(input [7:0] expected, input bit reply_ack = 1);
        reg [7:0] data;
        integer bit_number;
        for (bit_number = 7; bit_number >= 0; bit_number = bit_number - 1) begin
            @(posedge scl);
            data[bit_number] = sda;
        end
        if (data !== expected)
            $fatal(1, "GT911 received %02x, expected %02x", data, expected);
        @(negedge scl);
        slave_sda_low = reply_ack;
        @(negedge scl);
        slave_sda_low = 0;
    endtask

    task automatic send(input [7:0] data, input bit expected_ack, input bit stretch = 0);
        integer bit_number;
        if (stretch) begin
            slave_scl_low = 1;
            repeat (50) @(negedge clk);
            slave_scl_low = 0;
        end
        for (bit_number = 7; bit_number >= 0; bit_number = bit_number - 1) begin
            slave_sda_low = !data[bit_number];
            @(negedge scl);
        end
        slave_sda_low = 0;
        @(posedge scl);
        if (sda !== !expected_ack)
            $fatal(1, "Unexpected master acknowledgement for %02x", data);
        @(negedge scl);
    endtask

    task automatic address_read(input [7:0] address);
        wait_start();
        receive(8'hba);
        receive(8'h81);
        receive(address);
        wait_start();
        receive(8'hbb);
    endtask

    task automatic clear_status;
        wait_start();
        receive(8'hba);
        receive(8'h81);
        receive(8'h4e);
        receive(8'h00);
        wait_stop();
    endtask

    task automatic sample(input [7:0] status, input [15:0] x, y, input bit stretch = 0);
        address_read(8'h4e);
        send(status, 1, stretch);
        send(8'h00, 1);  // first contact ID
        send(x[7:0], 1);
        send(x[15:8], 1);
        send(y[7:0], 1);
        send(y[15:8], 0);
        wait_stop();
        if (status[7])
            clear_status();
    endtask

    reg [7:0] expected [0:41];
    integer bytes_expected = 0, bytes_received = 0;
    reg monitor_uart = 1;
    task automatic expect_packet(input [7:0] xh, xl, yh, yl, down);
        expected[bytes_expected + 0] = 8'haa;
        expected[bytes_expected + 1] = xh;
        expected[bytes_expected + 2] = xl;
        expected[bytes_expected + 3] = yh;
        expected[bytes_expected + 4] = yl;
        expected[bytes_expected + 5] = down;
        bytes_expected = bytes_expected + 6;
    endtask

    reg [7:0] received;
    integer bit_number;
    always @(negedge guest_rx) if (monitor_uart) begin
        repeat (BIT_CLOCKS + BIT_CLOCKS/2) @(negedge clk);
        for (bit_number = 0; bit_number < 8; bit_number = bit_number + 1) begin
            received[bit_number] = guest_rx;
            repeat (BIT_CLOCKS) @(negedge clk);
        end
        if (guest_rx !== 1 || bytes_received >= bytes_expected ||
            received !== expected[bytes_received])
            $fatal(1, "CTP UART byte %0d got %02x, expected %02x",
                   bytes_received, received, expected[bytes_received]);
        bytes_received = bytes_received + 1;
    end

    initial begin
        repeat (8) @(negedge clk);
        if (panel_reset_n || !int_low)
            $fatal(1, "GT911 reset and address strap weren't asserted");
        reset = 0;
        @(posedge panel_reset_n);
        if (!int_low)
            $fatal(1, "GT911 INT wasn't held through reset release");

        address_read(8'h40);
        if (int_low)
            $fatal(1, "GT911 INT wasn't released before probing");
        send("9", 1);
        send("1", 1);
        send("1", 0);
        wait_stop();

        // A poll can precede a new sample. This status must not be cleared.
        sample(8'h00, 0, 0);
        expect_packet(0, 24, 2, 80, 1);
        sample(8'h81, 132, 200, 1);
        wait (bytes_received == bytes_expected);
        sample(8'h81, 132, 200);  // same coordinates emit no duplicate
        expect_packet(3, 94, 3, 30, 1);
        sample(8'h81, 359, 239);
        wait (bytes_received == bytes_expected);
        expect_packet(3, 94, 3, 30, 0);
        sample(8'h81, 360, 239);  // leaving the guest image releases the drag
        wait (bytes_received == bytes_expected);
        sample(8'h81, 400, 239);  // touch outside emits nothing
        expect_packet(0, 0, 0, 0, 1);
        sample(8'h81, 120, 32);
        wait (bytes_received == bytes_expected);
        expect_packet(0, 0, 0, 0, 0);
        sample(8'h80, 0, 0);
        wait (bytes_received == bytes_expected);
        expect_packet(0, 24, 2, 80, 1);
        sample(8'h81, 132, 200);
        wait (bytes_received == bytes_expected);
        expect_packet(0, 24, 2, 80, 0);
        wait_start();
        receive(8'hba, 0);        // panel disconnects while pressed
        wait_stop();
        wait (bytes_received == bytes_expected);

        @(negedge clk);
        reset = 1;
        monitor_uart = 0;
        repeat (8) @(negedge clk);
        reset = 0;
        wait_start();
        receive(8'hba, 0);        // Dock has only an RGB panel and external UART
        wait_stop();
        external_rx = 0;
        repeat (10) @(negedge clk);
        if (guest_rx !== 0)
            $fatal(1, "External UART fallback didn't pass the start bit");
        external_rx = 1;
        repeat (10) @(negedge clk);
        if (guest_rx !== 1 || scl !== 1 || sda !== 1)
            $fatal(1, "External UART fallback left the bus or UART active");
        $display("GT911 probe, gestures, clock stretch, panel loss, and UART fallback passed");
        $finish;
    end

    initial begin
        #10000000;
        $fatal(1, "GT911 touch test timed out");
    end
endmodule
