// Simulation test of usb_mouse against a model of a ULPI PHY and a USB mouse.
// The PHY model works cycle by cycle on the ULPI bus. The mouse works on
// whole packets and computes its CRCs in the serial form of USB 2.0 section
// 8.3.5. The mouse has a keyboard interface ahead of the mouse interface,
// NAKs the first configuration read, corrupts one data packet, loses one
// ACK of a report and stalls SET_IDLE. The test checks that every report
// arrives once and in order, and that the host answers within the ULPI
// link decision times. The mouse is then unplugged and plugged in again,
// and the host has to see the disconnect and enumerate it again.
`timescale 1ns/1ps
module primer_usb_test;
    parameter LOW_SPEED = 0;
    parameter integer MAX_PACKET = 8;
    localparam integer BIT = LOW_SPEED ? 40 : 5;
    localparam integer BYTE = 8 * BIT;
    localparam [1:0] J = LOW_SPEED ? 2'b10 : 2'b01;

    reg phy_clk = 0;
    always #8.333 phy_clk = !phy_clk;
    reg reset = 1;
    reg dir = 0, nxt = 0;
    reg [7:0] phy_data = 0;
    wire [7:0] link_data;
    wire stp, report, low_speed;
    wire [2:0] buttons;
    wire [7:0] dx, dy, failures, max_packet;
    wire [3:0] stage, last_result, mouse_ep;
    wire [31:0] phy_id;

    usb_mouse #(.FRAME_CLOCKS(15000), .WAIT_DIVIDE(50)) dut (
        .clk(!phy_clk), .reset(reset), .ulpi_dir(dir), .ulpi_nxt(nxt),
        .ulpi_data_in(dir ? phy_data : 8'hxx), .ulpi_data_out(link_data), .ulpi_stp(stp),
        .report(report), .buttons(buttons), .dx(dx), .dy(dy), .stage(stage),
        .low_speed(low_speed), .phy_id(phy_id), .last_result(last_result), .failures(failures),
        .mouse_ep(mouse_ep), .max_packet(max_packet)
    );

    integer cycle = 0, errors = 0;
    always @(posedge phy_clk) cycle <= cycle + 1;
    task fail(input [8*64-1:0] what);
        begin
            errors = errors + 1;
            if (errors < 20) $display("%0d: %0s", cycle, what);
        end
    endtask

    // ------------------------------------------------------------------
    // Serial CRCs: bits in wire order, register shifted toward the MSB.
    // ------------------------------------------------------------------
    reg [7:0] packet [0:95];
    integer packet_length;
    function [7:0] reverse8(input [7:0] v);
        integer i;
        for (i = 0; i < 8; i = i + 1) reverse8[i] = v[7 - i];
    endfunction
    // CRC16 of packet[first .. first+count-1], as the two bytes sent.
    function [15:0] serial_crc16(input integer first, input integer count);
        reg [15:0] c;
        reg fb;
        integer i, b;
        begin
            c = 16'hffff;
            for (i = first; i < first + count; i = i + 1)
                for (b = 0; b < 8; b = b + 1) begin
                    fb = packet[i][b] ^ c[15];
                    c = {c[14:0], 1'b0};
                    if (fb) c = c ^ 16'h8005;
                end
            c = ~c;
            serial_crc16 = {reverse8(c[7:0]), reverse8(c[15:8])};  // {second, first}
        end
    endfunction
    function [4:0] serial_crc5(input [10:0] d);
        reg [4:0] c;
        reg fb;
        integer b;
        begin
            c = 5'h1f;
            for (b = 0; b < 11; b = b + 1) begin
                fb = d[b] ^ c[4];
                c = {c[3:0], 1'b0};
                if (fb) c = c ^ 5'h05;
            end
            c = ~c;
            serial_crc5 = {c[0], c[1], c[2], c[3], c[4]};  // wire order from bit 0
        end
    endfunction

    // ------------------------------------------------------------------
    // Mouse
    // ------------------------------------------------------------------
    reg [7:0] device_descriptor [0:17];
    reg [7:0] config_descriptor [0:58];
    reg [7:0] response [0:95];
    integer response_length;
    reg response_ready = 0, response_corrupt = 0;
    reg [6:0] address = 0, pending_address = 0;
    reg configured = 0, boot_protocol = 0;
    reg [3:0] last_token = 0;
    reg [3:0] token_ep;
    localparam integer C_IDLE = 0, C_DATA_IN = 1, C_STATUS_OUT = 2, C_STATUS_IN = 3, C_STALL = 4;
    integer control = C_IDLE, source = 0, position = 0, total = 0, chunk = 0;
    reg toggle0 = 0, toggle_mouse = 0, sent_data = 0;
    integer config_reads = 0, config_packets = 0, ack_losses = 0;
    integer reports_sent = 0, reports_seen = 0, configured_cycle = 0;
    // Reports before the unplug, and in all.
    localparam integer FIRST_REPORTS = 6, REPORTS = 8;
    integer report_limit = FIRST_REPORTS;
    integer unplug_cycle;
    reg [7:0] report_buttons [0:REPORTS-1];
    reg [7:0] report_dx [0:REPORTS-1];
    reg [7:0] report_dy [0:REPORTS-1];
    integer i;
    initial begin
        {device_descriptor[0], device_descriptor[1], device_descriptor[2], device_descriptor[3],
         device_descriptor[4], device_descriptor[5], device_descriptor[6], device_descriptor[7]} =
            {8'h12, 8'h01, 8'h00, 8'h02, 8'h00, 8'h00, 8'h00, 8'(MAX_PACKET)};
        for (i = 8; i < 18; i = i + 1) device_descriptor[i] = 8'h01;
        {config_descriptor[0], config_descriptor[1], config_descriptor[2], config_descriptor[3],
         config_descriptor[4], config_descriptor[5], config_descriptor[6], config_descriptor[7],
         config_descriptor[8]} = {72'h09_02_3b_00_02_01_00_a0_32};
        // Keyboard, interface 0, endpoint 1.
        {config_descriptor[9], config_descriptor[10], config_descriptor[11], config_descriptor[12],
         config_descriptor[13], config_descriptor[14], config_descriptor[15], config_descriptor[16],
         config_descriptor[17]} = {72'h09_04_00_00_01_03_01_01_00};
        {config_descriptor[18], config_descriptor[19], config_descriptor[20], config_descriptor[21],
         config_descriptor[22], config_descriptor[23], config_descriptor[24], config_descriptor[25],
         config_descriptor[26]} = {72'h09_21_11_01_00_01_22_41_00};
        {config_descriptor[27], config_descriptor[28], config_descriptor[29], config_descriptor[30],
         config_descriptor[31], config_descriptor[32], config_descriptor[33]} = {56'h07_05_81_03_08_00_0a};
        // Mouse, interface 1, endpoint 2.
        {config_descriptor[34], config_descriptor[35], config_descriptor[36], config_descriptor[37],
         config_descriptor[38], config_descriptor[39], config_descriptor[40], config_descriptor[41],
         config_descriptor[42]} = {72'h09_04_01_00_01_03_01_02_00};
        {config_descriptor[43], config_descriptor[44], config_descriptor[45], config_descriptor[46],
         config_descriptor[47], config_descriptor[48], config_descriptor[49], config_descriptor[50],
         config_descriptor[51]} = {72'h09_21_11_01_00_01_22_34_00};
        {config_descriptor[52], config_descriptor[53], config_descriptor[54], config_descriptor[55],
         config_descriptor[56], config_descriptor[57], config_descriptor[58]} = {56'h07_05_82_03_04_00_0a};
        for (i = 0; i < REPORTS; i = i + 1) begin
            report_buttons[i] = i[2:0];
            report_dx[i] = 8'(i * 7 - 9);
            report_dy[i] = 8'(100 - i * 45);
        end
    end

    task respond_handshake(input [3:0] pid);
        begin
            response[0] = {~pid, pid};
            response_length = 1;
            response_ready = 1;
        end
    endtask
    // Data packet from response[1 .. count], with the CRC appended.
    task respond_data(input toggle, input integer count, input corrupt);
        reg [15:0] crc;
        integer k;
        begin
            response[0] = toggle ? 8'h4b : 8'hc3;
            for (k = 0; k < count; k = k + 1) packet[k] = response[1 + k];
            crc = serial_crc16(0, count);
            response[count + 1] = crc[7:0] ^ (corrupt ? 8'h01 : 8'h00);
            response[count + 2] = crc[15:8];
            response_length = count + 3;
            response_ready = 1;
            response_corrupt = corrupt;
        end
    endtask

    // One packet from the host: packet[0] is the PID byte.
    task device_packet;
        reg [3:0] pid;
        reg [15:0] crc;
        reg [10:0] bits;
        integer k;
        begin
            pid = packet[0][3:0];
            if (packet[0][7:4] != ~pid) fail("bad PID check bits from the host");
            case (pid)
                4'h5, 4'hd, 4'h9, 4'h1: begin
                    if (packet_length != 3) fail("token length");
                    bits = {packet[2][2:0], packet[1]};
                    if (packet[2][7:3] != serial_crc5(bits)) fail("token CRC5");
                    if (pid != 4'h5) begin
                        if (bits[6:0] != address) begin
                            last_token = 0;
                        end else begin
                            last_token = pid;
                            token_ep = bits[10:7];
                        end
                    end
                    if (pid == 4'h9 && bits[6:0] == address) begin
                        if (token_ep == 0) begin
                            case (control)
                                C_DATA_IN: begin
                                    if (source == 2 && position == 0 && config_reads == 0) begin
                                        config_reads = 1;
                                        respond_handshake(4'ha);
                                    end else begin
                                        chunk = total - position < MAX_PACKET ? total - position : MAX_PACKET;
                                        for (k = 0; k < chunk; k = k + 1)
                                            response[1 + k] = source == 1 ? device_descriptor[position + k] :
                                                                            config_descriptor[position + k];
                                        if (source == 2) config_packets = config_packets + 1;
                                        respond_data(toggle0, chunk, source == 2 && config_packets == (MAX_PACKET >= 59 ? 1 : 2));
                                        sent_data = 1;
                                    end
                                end
                                C_STATUS_IN: begin
                                    respond_data(1, 0, 0);
                                    sent_data = 1;
                                end
                                C_STALL: begin
                                    respond_handshake(4'he);
                                    control = C_IDLE;
                                end
                                default: fail("IN on endpoint 0 out of sequence");
                            endcase
                        end else if (token_ep == 2) begin
                            if (!configured || !boot_protocol) fail("mouse polled before configuration");
                            if (reports_sent < report_limit && cycle > configured_cycle + 20000 * (reports_sent + 1)) begin
                                response[1] = report_buttons[reports_sent];
                                response[2] = report_dx[reports_sent];
                                response[3] = report_dy[reports_sent];
                                response[4] = 8'h00;
                                respond_data(toggle_mouse, 4, 0);
                                sent_data = 1;
                            end else begin
                                respond_handshake(4'ha);
                            end
                        end else begin
                            fail("IN to an unknown endpoint");
                        end
                    end
                end
                4'h3, 4'hb: begin
                    crc = serial_crc16(1, packet_length - 3);
                    if (packet_length < 3 || packet[packet_length - 2] != crc[7:0] ||
                        packet[packet_length - 1] != crc[15:8]) fail("data CRC16 from the host");
                    if (last_token == 4'hd) begin
                        if (pid != 4'h3 || packet_length != 11) fail("setup packet");
                        respond_handshake(4'h2);
                        toggle0 = 1;
                        case ({packet[1], packet[2]})
                            16'h8006: begin
                                source = packet[4] == 1 ? 1 : 2;
                                total = {packet[8], packet[7]};
                                if (source == 1 && total > 18) total = 18;
                                if (source == 2 && total > 59) total = 59;
                                position = 0;
                                control = C_DATA_IN;
                            end
                            16'h0005: begin
                                pending_address = packet[3][6:0];
                                control = C_STATUS_IN;
                            end
                            16'h0009: begin
                                if (packet[3] != 1) fail("SET_CONFIGURATION value");
                                configured = 1;
                                control = C_STATUS_IN;
                            end
                            16'h210b: begin
                                if (packet[3] != 0 || packet[5] != 1) fail("SET_PROTOCOL fields");
                                boot_protocol = 1;
                                configured_cycle = cycle;
                                control = C_STATUS_IN;
                            end
                            16'h210a: control = C_STALL;
                            default: fail("unknown request");
                        endcase
                    end else if (last_token == 4'h1) begin
                        if (control != C_STATUS_OUT || pid != 4'hb || packet_length != 3) fail("status OUT");
                        respond_handshake(4'h2);
                        control = C_IDLE;
                    end
                    last_token = 0;
                end
                4'h2: begin
                    if (!sent_data) fail("ACK without data");
                    sent_data = 0;
                    if (token_ep == 0 && control == C_DATA_IN) begin
                        position = position + chunk;
                        toggle0 = !toggle0;
                        if (chunk < MAX_PACKET || position >= total) control = C_STATUS_OUT;
                    end else if (token_ep == 0 && control == C_STATUS_IN) begin
                        address = pending_address;
                        control = C_IDLE;
                    end else if (token_ep == 2) begin
                        if (reports_sent == 1 && ack_losses == 0) begin
                            ack_losses = 1;
                        end else begin
                            reports_sent = reports_sent + 1;
                            toggle_mouse = !toggle_mouse;
                        end
                    end
                end
                default: fail("unexpected PID from the host");
            endcase
        end
    endtask

    // ------------------------------------------------------------------
    // PHY
    // ------------------------------------------------------------------
    reg [7:0] function_control = 8'h41, otg_control = 8'h06;
    reg attached = 0;
    reg [1:0] reported_line = 2'b00;
    integer j_cycle = -100000, previous_end = 0;
    wire bus_reset = function_control[1:0] == 2'b00 && !function_control[2] && function_control[4:3] == 2'b10;
    wire [1:0] line = !attached || bus_reset ? 2'b00 : J;

    task rx_cmd(input [1:0] event_bits, input [1:0] line_bits);
        begin
            dir <= 1;
            nxt <= 0;
            @(posedge phy_clk);
            phy_data <= {2'b00, event_bits, 2'b11, line_bits};
            @(posedge phy_clk);
            dir <= 0;
            if (line_bits == J && event_bits == 2'b00) j_cycle = cycle;
        end
    endtask
    // End of a packet on the line: SE0, then J, reported after it ends.
    task line_eop;
        begin
            @(posedge phy_clk);
            rx_cmd(2'b00, 2'b00);
            repeat (2 * BIT) @(posedge phy_clk);
            rx_cmd(2'b00, line);
        end
    endtask

    task check_gap(input [8*32-1:0] what);
        integer gap;
        begin
            gap = cycle - j_cycle;
            if (LOW_SPEED ? gap < 77 || gap > 247 : gap < 7 || gap > 18) begin
                errors = errors + 1;
                $display("%0d: %0s %0d clocks after the end of the last packet", cycle, what, gap);
            end
        end
    endtask

    reg [7:0] registers [0:3];
    initial begin
        registers[0] = 8'h24;
        registers[1] = 8'h04;
        registers[2] = 8'h07;
        registers[3] = 8'h00;
    end
    reg expect_quick = 0;
    reg [8*32-1:0] quick_name;
    integer k, n;
    reg done;
    reg [5:0] reg_address;
    initial begin
        @(posedge phy_clk);
        forever begin
            if (!dir && link_data[7:6] == 2'b10) begin
                // Register write.
                reg_address = link_data[5:0];
                nxt <= 1;
                @(posedge phy_clk);
                if (reg_address == 6'h04) function_control = link_data & 8'hdf;
                else if (reg_address == 6'h0a) otg_control = link_data;
                else fail("write to an unexpected register");
                @(posedge phy_clk);
                nxt <= 0;
                if (!stp) fail("register write without stp");
            end else if (!dir && link_data[7:6] == 2'b11) begin
                reg_address = link_data[5:0];
                nxt <= 1;
                @(posedge phy_clk);
                nxt <= 0;
                dir <= 1;
                @(posedge phy_clk);
                phy_data <= registers[reg_address[1:0]];
                @(posedge phy_clk);
                dir <= 0;
            end else if (!dir && link_data[7:6] == 2'b01) begin
                // Transmit: the PID, then one byte a byte time until stp.
                if (expect_quick) check_gap(quick_name);
                expect_quick = 0;
                packet[0] = {~link_data[3:0], link_data[3:0]};
                packet_length = 1;
                nxt <= 1;
                done = 0;
                while (!done) begin
                    for (k = 0; k < BYTE && !done; k = k + 1) begin
                        @(posedge phy_clk);
                        nxt <= 0;
                        if (stp) done = 1;
                    end
                    if (!done) begin
                        packet[packet_length] = link_data;
                        packet_length = packet_length + 1;
                        nxt <= 1;
                    end
                end
                repeat (BYTE) @(posedge phy_clk);
                line_eop;
                response_ready = 0;
                response_corrupt = 0;
                if (attached)
                    device_packet;
                // The host sends DATA after SETUP or OUT without waiting.
                if (packet[0][3:0] == 4'hd || packet[0][3:0] == 4'h1) begin
                    expect_quick = 1;
                    quick_name = "data after token";
                end
                if (response_ready) begin
                    repeat (4 * BIT) @(posedge phy_clk);
                    // Receive: dir and nxt together start it.
                    dir <= 1;
                    nxt <= 1;
                    @(posedge phy_clk);
                    for (n = 0; n < response_length; n = n + 1) begin
                        for (k = 0; k < BYTE - 1; k = k + 1) begin
                            nxt <= 0;
                            phy_data <= {2'b00, 2'b01, 2'b11, k[2] ? J : ~J};
                            @(posedge phy_clk);
                        end
                        nxt <= 1;
                        phy_data <= response[n];
                        @(posedge phy_clk);
                    end
                    nxt <= 0;
                    phy_data <= {2'b00, 2'b01, 2'b11, 2'b00};
                    repeat (2 * BIT) @(posedge phy_clk);
                    phy_data <= {2'b00, 2'b01, 2'b11, J};
                    j_cycle = cycle;
                    @(posedge phy_clk);
                    phy_data <= {2'b00, 2'b00, 2'b11, J};
                    repeat (LOW_SPEED ? 40 : 6) @(posedge phy_clk);
                    dir <= 0;
                    if (response_length > 1 && !response_corrupt) begin
                        expect_quick = 1;
                        quick_name = "ACK after data";
                    end
                end
                reported_line = line;
            end else if (!dir && link_data == 8'h00 && !stp && line != reported_line) begin
                reported_line = line;
                if (bus_reset) begin
                    address = 0;
                    configured = 0;
                    boot_protocol = 0;
                    control = C_IDLE;
                    toggle_mouse = 0;
                end
                rx_cmd(2'b00, line);
            end
            @(posedge phy_clk);
        end
    end

    // ------------------------------------------------------------------
    // Run
    // ------------------------------------------------------------------
    always @(posedge phy_clk)
        if (report) begin
            if (reports_seen >= REPORTS) begin
                fail("extra report");
            end else if (buttons != report_buttons[reports_seen][2:0] ||
                         dx != report_dx[reports_seen] || dy != report_dy[reports_seen]) begin
                fail("report differs");
            end
            reports_seen = reports_seen + 1;
        end

    initial begin
        // Known values: SETUP to address 0 endpoint 0 ends 00 10, and the
        // CRC16 of "123456789" is 0xb4c8, sent c8 b4.
        if (serial_crc5(11'd0) != 5'h02) fail("CRC5 check value");
        for (i = 0; i < 9; i = i + 1) packet[i] = 8'h31 + i;
        if (serial_crc16(0, 9) != 16'hb4c8) fail("CRC16 check value");
        repeat (20) @(posedge phy_clk);
        reset <= 0;
        repeat (20000) @(posedge phy_clk);
        attached = 1;
        while (reports_seen < FIRST_REPORTS && cycle < 6000000) @(posedge phy_clk);
        repeat (40000) @(posedge phy_clk);
        if (phy_id != 32'h0007_0424) fail("PHY ID");
        if (otg_control != 8'h66) fail("OTG control");
        if (low_speed != LOW_SPEED) fail("speed");
        if (mouse_ep != 2) fail("mouse endpoint");
        if (max_packet != MAX_PACKET) fail("control packet size");
        if (stage != 7) fail("host not polling");
        if (failures != 0) fail("host restarts");
        if (reports_seen != FIRST_REPORTS) fail("missing reports");
        if (config_reads != 1 || ack_losses != 1 || config_packets < 2) fail("faults not exercised");

        // Unplug: SE0 on the line, and the device forgets its address.
        attached = 0;
        address = 0;
        configured = 0;
        boot_protocol = 0;
        control = C_IDLE;
        toggle_mouse = 0;
        unplug_cycle = cycle;
        while (stage == 7 && cycle < unplug_cycle + 60000) @(posedge phy_clk);
        if (stage == 7) fail("disconnect not seen");
        repeat (100000) @(posedge phy_clk);
        if (stage == 7 || failures != 1) fail("host state while unplugged");
        attached = 1;
        report_limit = REPORTS;
        while (reports_seen < REPORTS && cycle < 12000000) @(posedge phy_clk);
        repeat (40000) @(posedge phy_clk);
        if (stage != 7) fail("host not polling after the plug");
        if (failures != 1) fail("host restarts after the plug");
        if (reports_seen != REPORTS) fail("missing reports after the plug");
        $display("%0s speed, control packets of %0d: %0d reports, %0d errors, %0d clocks",
                 LOW_SPEED ? "low" : "full", MAX_PACKET, reports_seen, errors, cycle);
        if (errors != 0) $fatal(1, "USB test failed");
        $display("USB test passed");
        $finish;
    end
endmodule
