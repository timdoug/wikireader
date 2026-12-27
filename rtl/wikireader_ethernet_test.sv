// Simulation test of wikireader_ethernet against a model of an RMII PHY,
// with the register sequences of the ethoc driver: the reset values, MDIO
// reads and writes, the transmit ring with padding and queued frames, the
// receive ring with the address filter, error flags, a full ring and a
// burst at the minimum gap, the interrupt request, and frames in both
// directions at once. Bus accesses follow the fabric: the word address of
// a buffer read a clock before the access.
// RXB is at least 5: the receive checks name the first five descriptors.
`timescale 1ns/1ps
module wikireader_ethernet_test #(
    parameter integer TXB = 2,
    parameter integer RXB = 5
);
    localparam [31:0] BASE = 32'h00304000;
    localparam [15:0] T_IRQ = 16'h4000, T_WRAP = 16'h2000, T_PAD = 16'h1000, T_CRC = 16'h0800;
    localparam [15:0] R_EMPTY = 16'h8000;
    reg clk = 0, rmii_clk = 0, reset = 1;
    always #7.716 clk = !clk;
    always #10 rmii_clk = !rmii_clk;

    reg access = 0, write = 0, buffer_access = 0;
    reg [8:0] index = 0;
    reg [31:0] wdata = 0;
    reg [14:0] buffer_addr = 0;
    reg [1:0] size = 0;
    reg [12:0] buffer_early = 0;
    wire [31:0] rdata, buffer_rdata;
    wire interrupt, mdc, mdio_out, mdio_drive, tx_en;
    wire [1:0] txd;
    reg crs_dv = 0, rx_er = 0;
    reg [1:0] rxd = 0;
    reg phy_drive = 0, phy_out = 1;
    wire mdio = mdio_drive ? mdio_out : phy_drive ? phy_out : 1'b1;

    wikireader_ethernet #(.TX_BUFFERS(TXB), .RX_BUFFERS(RXB), .BUFFER_BASE(BASE)) dut (
        .clk(clk), .reset(reset), .access(access), .write(write), .index(index), .wdata(wdata),
        .rdata(rdata), .buffer_access(buffer_access), .buffer_addr(buffer_addr), .size(size),
        .buffer_early(buffer_early), .buffer_rdata(buffer_rdata), .interrupt(interrupt),
        .mdc(mdc), .mdio_out(mdio_out), .mdio_drive(mdio_drive), .mdio_in(mdio),
        .rmii_clk(rmii_clk), .rmii_crs_dv(crs_dv), .rmii_rx_er(rx_er), .rmii_rxd(rxd),
        .rmii_tx_en(tx_en), .rmii_txd(txd)
    );

    integer errors = 0, checks = 0;
    task automatic check(input bit ok, input string what);
        begin
            checks = checks + 1;
            if (!ok) begin
                errors = errors + 1;
                $display("FAIL %0t: %s", $time, what);
            end
        end
    endtask

    integer irqs = 0;
    reg contention = 0;
    always @(posedge clk) begin
        if (interrupt)
            irqs = irqs + 1;
        if (mdio_drive && phy_drive)
            contention = 1;
    end

    // Bus accesses
    task automatic reg_write(input [11:0] address, input [31:0] value);
        begin
            @(posedge clk); #1;
            access = 1; write = 1; index = address[10:2]; wdata = value;
            @(posedge clk); #1;
            access = 0; write = 0;
        end
    endtask
    task automatic reg_read(input [11:0] address, output [31:0] value);
        begin
            @(posedge clk); #1;
            access = 1; write = 0; index = address[10:2];
            @(posedge clk);
            value = rdata;
            #1; access = 0;
        end
    endtask
    task automatic buf_write(input [14:0] address, input [1:0] bytes, input [31:0] value);
        begin
            @(posedge clk); #1;
            buffer_access = 1; write = 1; buffer_addr = address; size = bytes; wdata = value;
            @(posedge clk); #1;
            buffer_access = 0; write = 0;
        end
    endtask
    task automatic buf_read(input [14:0] address, input [1:0] bytes, output [31:0] value);
        begin
            @(posedge clk); #1;
            buffer_early = address[14:2];
            @(posedge clk); #1;
            buffer_access = 1; write = 0; buffer_addr = address; size = bytes;
            buffer_early = $random;
            @(posedge clk);
            value = bytes == 0 ? buffer_rdata & 32'hff : bytes == 1 ? buffer_rdata & 32'hffff : buffer_rdata;
            #1; buffer_access = 0;
        end
    endtask
    task automatic bd_write(input integer number, input [31:0] status);
        begin
            reg_write(12'h400 + 8 * number, status);
            reg_write(12'h404 + 8 * number, BASE + 1536 * number);
        end
    endtask
    task automatic wait_source(input [6:0] mask, input integer clocks, output bit seen);
        integer i;
        reg [31:0] value;
        begin
            seen = 0;
            for (i = 0; i < clocks && !seen; i = i + 16) begin
                reg_read(12'h004, value);
                seen = (value[6:0] & mask) != 0;
                if (!seen)
                    repeat (14) @(posedge clk);
            end
        end
    endtask

    // The MDIO side of the PHY at address 1.
    reg [15:0] phy_regs [0:31];
    integer phy_ones = 0, phy_count = 0;
    reg [31:0] phy_shift = 0;
    reg phy_frame = 0;
    integer phy_delay = 30;
    reg [13:0] phy_header;
    reg [15:0] phy_data;
    wire phy_mine = phy_header[9:5] == 5'd1;
    // The header is complete after bit 13. A read drives the second
    // turnaround bit and the data after the clock edges that follow, and
    // a write stores the data after bit 31.
    always @(posedge mdc) begin
        if (!phy_frame) begin
            if (mdio) begin
                phy_ones = phy_ones + 1;
            end else begin
                phy_frame = phy_ones >= 32;
                phy_count = 1;
                phy_shift = 0;
                phy_ones = 0;
            end
        end else begin
            phy_shift = {phy_shift[30:0], mdio};
            phy_count = phy_count + 1;
            if (phy_count == 14)
                phy_header = phy_shift[13:0];
            if (phy_count >= 15 && phy_header[11:10] == 2'b10 && phy_mine) begin
                if (phy_count == 15) begin
                    phy_data = phy_regs[phy_header[4:0]];
                    phy_drive <= #(phy_delay) 1;
                    phy_out <= #(phy_delay) 0;
                end else if (phy_count < 32) begin
                    phy_out <= #(phy_delay) phy_data[15];
                    phy_data = {phy_data[14:0], 1'b1};
                end else begin
                    phy_drive <= #(phy_delay) 0;
                end
            end
            if (phy_count == 32) begin
                if (phy_header[11:10] == 2'b01 && phy_mine)
                    phy_regs[phy_header[4:0]] = phy_shift[15:0];
                phy_frame = 0;
                phy_ones = 0;
            end
        end
    end

    task automatic mdio_read(input [4:0] phy, input [4:0] register, output [15:0] value);
        reg [31:0] word;
        integer polls;
        begin
            reg_write(12'h030, {19'b0, register, 3'b0, phy});
            reg_write(12'h02c, 32'h2);
            reg_read(12'h03c, word);
            check(word[1], "MDIO busy after the read command");
            polls = 0;
            while (word[1] && polls < 5) begin
                repeat (6480) @(posedge clk);
                reg_read(12'h03c, word);
                polls = polls + 1;
            end
            check(!word[1], "MDIO read done within the polls of the driver");
            reg_read(12'h038, word);
            value = word[15:0];
            reg_write(12'h02c, 32'h0);
        end
    endtask
    task automatic mdio_write(input [4:0] phy, input [4:0] register, input [15:0] value);
        reg [31:0] word;
        integer polls;
        begin
            reg_write(12'h030, {19'b0, register, 3'b0, phy});
            reg_write(12'h034, {16'b0, value});
            reg_write(12'h02c, 32'h4);
            reg_read(12'h03c, word);
            polls = 0;
            while (word[1] && polls < 5) begin
                repeat (6480) @(posedge clk);
                reg_read(12'h03c, word);
                polls = polls + 1;
            end
            check(!word[1], "MDIO write done within the polls of the driver");
            reg_write(12'h02c, 32'h0);
        end
    endtask

    // Frames
    function automatic [31:0] crc_byte(input [31:0] crc, input [7:0] data);
        integer i;
        begin
            crc_byte = crc ^ {24'b0, data};
            for (i = 0; i < 8; i = i + 1)
                crc_byte = crc_byte[0] ? (crc_byte >> 1) ^ 32'hedb88320 : crc_byte >> 1;
        end
    endfunction
    function automatic [7:0] pattern(input integer seed, input integer i);
        pattern = (seed * 37 + i * 11 + (i >> 8) * 3) & 8'hff;
    endfunction
    reg [7:0] frame [0:2047];
    // A frame of length bytes with the CRC: destination, pattern bytes
    // and the CRC, inverted in one bit when damaged.
    task automatic build(input [47:0] destination, input integer length, input integer seed, input bit damaged);
        integer i;
        reg [31:0] crc;
        begin
            crc = 32'hffffffff;
            for (i = 0; i < length - 4; i = i + 1) begin
                frame[i] = i < 6 ? destination[8*(5-i) +: 8] : pattern(seed, i);
                crc = crc_byte(crc, frame[i]);
            end
            crc = ~crc ^ {31'b0, damaged};
            for (i = 0; i < 4; i = i + 1)
                frame[length - 4 + i] = crc[8*i +: 8];
        end
    endtask
    // Drive the frame on the receive pins. lead is the count of clocks of
    // carrier before the preamble, tail the count of final bytes with
    // CRS_DV low on the first pair of each nibble, and gap the idle clocks
    // after the frame. fault marks one byte with RX_ER.
    task automatic send(input integer length, input integer lead, input integer tail, input integer gap,
                        input integer fault);
        integer i, k;
        begin
            @(negedge rmii_clk);
            crs_dv = 1; rxd = 0;
            repeat (lead) @(negedge rmii_clk);
            rxd = 2'b01;
            repeat (31) @(negedge rmii_clk);
            rxd = 2'b11;
            @(negedge rmii_clk);
            for (i = 0; i < length; i = i + 1)
                for (k = 0; k < 4; k = k + 1) begin
                    rxd = frame[i][2*k +: 2];
                    crs_dv = i < length - tail || k[0];
                    rx_er = i == fault;
                    @(negedge rmii_clk);
                end
            crs_dv = 0; rxd = 0; rx_er = 0;
            repeat (gap) @(negedge rmii_clk);
        end
    endtask

    // Monitor of the transmit pins: the preamble, the bytes, the CRC and
    // the gap between frames.
    reg [7:0] sent [0:2047];
    reg [7:0] last [0:2047];
    integer last_length = 0, copy;
    integer sent_length = 0, sent_frames = 0, sent_gap = 1000, sent_pairs = 0, sent_preamble = 0;
    reg sent_active = 0, sent_data = 0;
    reg [31:0] sent_crc;
    reg sent_good = 0;
    always @(negedge rmii_clk) begin
        if (tx_en) begin
            if (!sent_active) begin
                check(sent_gap >= 48, "gap of 96 bit times before a frame");
                sent_active = 1; sent_data = 0; sent_preamble = 0; sent_pairs = 0; sent_length = 0;
                sent_crc = 32'hffffffff;
            end
            if (!sent_data) begin
                sent_preamble = sent_preamble + 1;
                if (txd == 2'b11) begin
                    check(sent_preamble == 32, "32 pairs of preamble and start");
                    sent_data = 1;
                end else begin
                    check(txd == 2'b01, "preamble pair");
                end
            end else begin
                sent[sent_length][2*sent_pairs +: 2] = txd;
                sent_pairs = sent_pairs + 1;
                if (sent_pairs == 4) begin
                    sent_crc = crc_byte(sent_crc, sent[sent_length]);
                    sent_pairs = 0;
                    sent_length = sent_length + 1;
                end
            end
        end else begin
            if (sent_active) begin
                check(sent_pairs == 0, "whole bytes sent");
                sent_good = sent_crc == 32'hdebb20e3;
                last_length = sent_length;
                for (copy = 0; copy < sent_length; copy = copy + 1)
                    last[copy] = sent[copy];
                sent_frames = sent_frames + 1;
                sent_active = 0;
                sent_gap = 0;
            end
            sent_gap = sent_gap + 1;
        end
    end

    // The driver side of a transmit: the bytes in words and then single
    // bytes, the status word without READY and again with it.
    task automatic queue(input integer entry, input integer length, input integer seed, input [15:0] flags);
        integer i;
        reg [31:0] status;
        begin
            for (i = 0; i + 4 <= length; i = i + 4)
                buf_write(1536 * entry + i, 2, {pattern(seed, i + 3), pattern(seed, i + 2), pattern(seed, i + 1),
                                                pattern(seed, i)});
            while (i < length) begin
                buf_write(1536 * entry + i, 0, {24'b0, pattern(seed, i)});
                i = i + 1;
            end
            status = {length[15:0], flags};
            reg_write(12'h400 + 8 * entry, status);
            reg_write(12'h404 + 8 * entry, BASE + 1536 * entry);
            reg_write(12'h400 + 8 * entry, status | 32'h8000);
            reg_write(12'h404 + 8 * entry, BASE + 1536 * entry);
        end
    endtask
    task automatic check_sent(input integer length, input integer seed, input integer wire_length, input string what);
        integer i, bad;
        begin
            bad = 0;
            for (i = 0; i < wire_length - 4; i = i + 1)
                if (last[i] !== (i < length ? pattern(seed, i) : 8'h00))
                    bad = bad + 1;
            check(last_length == wire_length, {what, ": length on the wire"});
            check(bad == 0, {what, ": bytes"});
            check(sent_good, {what, ": CRC"});
        end
    endtask
    task automatic transmit(input integer entry, input integer length, input integer seed, input [15:0] flags,
                            input integer wire_length, input string what);
        integer frames, pulses;
        bit seen;
        reg [31:0] word;
        begin
            frames = sent_frames;
            pulses = irqs;
            queue(entry, length, seed, flags);
            wait_source(7'h01, 200000, seen);
            check(seen, {what, ": TXF"});
            repeat (8) @(negedge rmii_clk);
            check(sent_frames == frames + 1, {what, ": one frame"});
            check_sent(length, seed, wire_length, what);
            reg_read(12'h400 + 8 * entry, word);
            check(word == {length[15:0], flags}, {what, ": descriptor after the frame"});
            check(irqs == pulses + 1, {what, ": one interrupt request"});
            reg_write(12'h004, 32'h01);
        end
    endtask

    // The driver side of a receive: the descriptor, then the bytes.
    task automatic check_received(input integer slot, input [47:0] destination, input integer length,
                                  input integer seed, input [15:0] flags, input string what);
        integer i, bad;
        reg [31:0] word;
        begin
            reg_read(12'h400 + 8 * (TXB + slot), word);
            check(word == {length[15:0], flags}, {what, ": descriptor"});
            if (word != {length[15:0], flags})
                $display("  descriptor %08x, expected %08x", word, {length[15:0], flags});
            build(destination, length, seed, flags[1]);
            bad = 0;
            for (i = 0; i + 4 <= length && i < 1536; i = i + 4) begin
                buf_read(1536 * (TXB + slot) + i, 2, word);
                if (word !== {frame[i + 3], frame[i + 2], frame[i + 1], frame[i]})
                    bad = bad + 1;
            end
            while (i < length && i < 1536) begin
                buf_read(1536 * (TXB + slot) + i, 0, word);
                if (word !== {24'b0, frame[i]})
                    bad = bad + 1;
                i = i + 1;
            end
            buf_read(1536 * (TXB + slot) + 6, 1, word);
            if (word !== {16'b0, frame[7], frame[6]})
                bad = bad + 1;
            check(bad == 0, {what, ": bytes"});
        end
    endtask
    task automatic refill;
        integer i;
        begin
            for (i = 0; i < RXB; i = i + 1)
                bd_write(TXB + i, R_EMPTY | T_IRQ | (i == RXB - 1 ? T_WRAP : 16'h0));
        end
    endtask
    task automatic init_ring;
        integer i;
        begin
            reg_write(12'h020, TXB);
            for (i = 0; i < TXB; i = i + 1)
                bd_write(i, T_IRQ | T_CRC | (i == TXB - 1 ? T_WRAP : 16'h0));
            refill;
        end
    endtask
    function automatic [5:0] hash_bit(input [47:0] address);
        integer i;
        reg [31:0] crc;
        begin
            crc = 32'hffffffff;
            for (i = 0; i < 6; i = i + 1)
                crc = crc_byte(crc, address[8*(5-i) +: 8]);
            hash_bit = {crc[0], crc[1], crc[2], crc[3], crc[4], crc[5]};
        end
    endfunction

    localparam [47:0] STATION = 48'h02_11_22_33_44_55, OTHER = 48'h02_11_22_33_44_56;
    localparam [47:0] BROADCAST = 48'hff_ff_ff_ff_ff_ff, GROUP = 48'h33_33_00_00_00_01;
    reg [31:0] word;
    reg [15:0] value;
    bit seen;
    integer pulses, frames, i, length, slot;
    reg [5:0] group_bit;
    reg [31:0] kept;
    reg [47:0] groups [0:3];
    initial begin
        for (i = 0; i < 32; i = i + 1)
            phy_regs[i] = 0;
        groups[0] = 48'h33_33_00_00_00_02;
        groups[1] = 48'h01_00_5e_00_00_fb;
        groups[2] = 48'h33_33_ff_12_34_56;
        groups[3] = 48'h01_80_c2_00_00_0e;
        phy_regs[1] = 16'h786d;
        phy_regs[2] = 16'h001c;
        phy_regs[3] = 16'hc816;
        repeat (80) @(posedge clk);
        reset = 0;
        repeat (8) @(posedge clk);

        // Reset values and the probe of the driver
        reg_read(12'h000, word); check(word == 32'h0000a000, "MODER at reset");
        reg_read(12'h020, word); check(word == 32'h40, "TX_BD_NUM at reset");
        reg_read(12'h028, word); check(word == 32'h64, "MIIMODER at reset");
        reg_read(12'h040, word); check(word == 32'h52455448, "MAC_ADDR0 at reset");
        reg_read(12'h044, word); check(word == 32'h0257, "MAC_ADDR1 at reset");
        reg_write(12'h040, STATION[31:0]);
        reg_write(12'h044, {16'b0, STATION[47:32]});
        reg_read(12'h040, word); check(word == STATION[31:0], "MAC_ADDR0 written");
        mdio_read(5'd1, 5'd2, value); check(value == 16'h001c, "PHY identifier 1");
        mdio_read(5'd1, 5'd3, value); check(value == 16'hc816, "PHY identifier 2");
        mdio_read(5'd3, 5'd2, value); check(value == 16'hffff, "absent PHY address");
        mdio_write(5'd1, 5'd0, 16'h1200);
        check(phy_regs[0] == 16'h1200, "PHY control register written");
        mdio_write(5'd3, 5'd4, 16'h1234);
        check(phy_regs[4] == 16'h0000, "write to another PHY address");
        phy_delay = 300;
        mdio_read(5'd1, 5'd1, value); check(value == 16'h786d, "PHY status with a late PHY");
        mdio_read(5'd1, 5'd0, value); check(value == 16'h1200, "PHY control read back");
        check(!contention, "MDIO released through the turnaround of a read");

        // The ring and the reset sequence of the driver
        init_ring;
        reg_read(12'h404, word); check(word == BASE, "descriptor 0 address");
        reg_read(12'h40c, word); check(word == BASE + 1536, "descriptor 1 address");
        reg_write(12'h000, 32'h0000a400);
        reg_write(12'h00c, 32'h15);
        reg_write(12'h004, 32'h7f);
        reg_write(12'h008, 32'h7f);
        reg_write(12'h000, 32'h0000a403);
        repeat (20) @(posedge clk);
        check(irqs == 0, "idle after reset");

        // Transmit
        transmit(0, 60, 1, T_IRQ | T_CRC, 64, "60 bytes");
        transmit(1, 1514, 2, T_IRQ | T_CRC | T_WRAP, 1518, "1514 bytes");
        transmit(0, 42, 3, T_IRQ | T_CRC | T_PAD, 64, "42 bytes padded");
        transmit(1, 61, 4, T_IRQ | T_CRC | T_WRAP, 65, "61 bytes");
        transmit(0, 62, 5, T_IRQ | T_CRC, 66, "62 bytes");
        transmit(1, 63, 6, T_IRQ | T_CRC | T_WRAP, 67, "63 bytes");
        // Bytes and halves written over a buffer of other values, the
        // highest lane of each word first, change only their own lanes.
        for (i = 0; i < 64; i = i + 4)
            buf_write(i, 2, ~{pattern(9, i + 3), pattern(9, i + 2), pattern(9, i + 1), pattern(9, i)});
        for (i = 60; i >= 0; i = i - 4) begin
            if (i[2]) begin
                buf_write(i + 2, 1, {16'hdead, pattern(9, i + 3), pattern(9, i + 2)});
                buf_write(i, 1, {16'hbeef, pattern(9, i + 1), pattern(9, i)});
            end else begin
                buf_write(i + 3, 0, {24'hc0ffee, pattern(9, i + 3)});
                buf_write(i + 2, 0, {24'hc0ffee, pattern(9, i + 2)});
                buf_write(i + 1, 0, {24'hc0ffee, pattern(9, i + 1)});
                buf_write(i, 0, {24'hc0ffee, pattern(9, i)});
            end
        end
        frames = sent_frames;
        reg_write(12'h400, {16'd64, 16'h8000 | T_IRQ | T_CRC});
        wait_source(7'h01, 20000, seen);
        repeat (8) @(negedge rmii_clk);
        check(sent_frames == frames + 1, "frame written in bytes and halves");
        check_sent(64, 9, 68, "frame written in bytes and halves");
        reg_write(12'h004, 32'h01);
        frames = sent_frames;
        queue(1, 60, 9, T_IRQ | T_CRC | T_WRAP);
        wait_source(7'h01, 20000, seen);
        reg_write(12'h004, 32'h01);
        // Two queued frames leave in ring order.
        frames = sent_frames;
        queue(0, 100, 7, T_IRQ | T_CRC);
        queue(1, 200, 8, T_IRQ | T_CRC | T_WRAP);
        repeat (700) @(negedge rmii_clk);
        check(sent_frames == frames + 1, "first queued frame");
        check_sent(100, 7, 104, "first queued frame");
        repeat (1000) @(negedge rmii_clk);
        check(sent_frames == frames + 2, "second queued frame");
        check_sent(200, 8, 204, "second queued frame");
        reg_write(12'h004, 32'h01);

        // Receive: the station address, with an interrupt request
        pulses = irqs;
        build(STATION, 64, 10, 0);
        send(64, 0, 0, 60, -1);
        wait_source(7'h04, 2000, seen); check(seen, "RXF");
        check(irqs == pulses + 1, "one interrupt request for a received frame");
        check_received(0, STATION, 64, 10, T_IRQ, "station frame");
        reg_write(12'h004, 32'h04);
        // Broadcast, with an odd length and carrier ahead of the preamble
        build(BROADCAST, 65, 11, 0);
        send(65, 7, 0, 60, -1);
        check_received(1, BROADCAST, 65, 11, T_IRQ, "broadcast frame");
        // Another station and a group outside the hash are left out.
        build(OTHER, 80, 12, 0);
        send(80, 0, 0, 60, -1);
        build(GROUP, 90, 13, 0);
        send(90, 0, 0, 60, -1);
        reg_read(12'h400 + 8 * (TXB + 2), word);
        check(word == {16'b0, R_EMPTY | T_IRQ}, "filtered frames leave the descriptor empty");
        group_bit = hash_bit(GROUP);
        reg_write(group_bit[5] ? 12'h04c : 12'h048, 32'h1 << group_bit[4:0]);
        build(GROUP, 90, 13, 0);
        send(90, 0, 0, 60, -1);
        check_received(2, GROUP, 90, 13, T_IRQ, "group frame in the hash");
        // A damaged CRC sets the flag and RXE. A short frame is dropped.
        reg_write(12'h004, 32'h7f);
        build(STATION, 100, 14, 1);
        send(100, 0, 0, 60, -1);
        check_received(3, STATION, 100, 14, T_IRQ | 16'h0002, "damaged frame");
        reg_read(12'h004, word); check(word == 32'h08, "RXE for a damaged frame");
        build(STATION, 40, 15, 0);
        send(40, 0, 0, 60, -1);
        reg_read(12'h400 + 8 * (TXB + 4), word);
        check(word == {16'b0, R_EMPTY | T_IRQ | (RXB == 5 ? T_WRAP : 16'h0)}, "short frame dropped");
        // The rest of the ring, ending with the longest frame, with CRS_DV
        // toggling over the last bytes
        for (i = 4; i < RXB - 1; i = i + 1) begin
            build(STATION, 200 + i, 16 + i, 0);
            send(200 + i, 0, 1, 60, -1);
            check_received(i, STATION, 200 + i, 16 + i, T_IRQ, "frame in the middle of the ring");
        end
        build(STATION, 1518, 16, 0);
        send(1518, 3, 5, 60, -1);
        check_received(RXB - 1, STATION, 1518, 16, T_IRQ | T_WRAP, "1518 bytes");
        // With the ring full a frame sets BUSY and changes no buffer.
        reg_write(12'h004, 32'h7f);
        build(STATION, 70, 17, 0);
        send(70, 0, 0, 60, -1);
        reg_read(12'h004, word); check(word == 32'h10, "BUSY with the ring full");
        check_received(0, STATION, 64, 10, T_IRQ, "first buffer kept");
        reg_write(12'h004, 32'h7f);

        // Refilled, the ring continues at the first descriptor. A frame
        // for each descriptor arrives at the minimum gap.
        refill;
        repeat (20) @(posedge clk);
        for (i = 0; i < RXB; i = i + 1) begin
            build(STATION, 64 + 181 * i, 20 + i, 0);
            send(64 + 181 * i, 0, i, 47, -1);
        end
        repeat (40) @(posedge clk);
        for (i = 0; i < RXB; i = i + 1)
            check_received(i, STATION, 64 + 181 * i, 20 + i, T_IRQ | (i == RXB - 1 ? T_WRAP : 16'h0), "burst frame");
        reg_read(12'h004, word); check(word == 32'h04, "burst without BUSY");
        reg_write(12'h004, 32'h7f);
        refill;

        // Promiscuous mode and rejected broadcasts
        reg_write(12'h000, 32'h0000a423);
        build(OTHER, 80, 30, 0);
        send(80, 0, 0, 60, -1);
        check_received(0, OTHER, 80, 30, T_IRQ, "promiscuous");
        reg_write(12'h000, 32'h0000a40b);
        build(BROADCAST, 80, 31, 0);
        send(80, 0, 0, 60, -1);
        reg_read(12'h400 + 8 * (TXB + 1), word);
        check(word == {16'b0, R_EMPTY | T_IRQ}, "broadcast rejected");
        reg_write(12'h000, 32'h0000a403);

        // Each of four groups passes with its own hash bit alone.
        for (i = 0; i < 4; i = i + 1) begin
            reg_write(12'h004, 32'h7f);
            refill;
            reg_write(12'h000, 32'h0000a400);
            repeat (20) @(posedge clk);
            reg_write(12'h000, 32'h0000a403);
            group_bit = hash_bit(groups[i]);
            reg_write(12'h048, group_bit[5] ? 32'h0 : 32'h1 << group_bit[4:0]);
            reg_write(12'h04c, group_bit[5] ? 32'h1 << group_bit[4:0] : 32'h0);
            for (length = 0; length < 4; length = length + 1) begin
                build(groups[length], 64 + length, 100 + length, 0);
                send(64 + length, 0, 0, 60, -1);
            end
            slot = 0;
            for (length = 0; length < 4; length = length + 1)
                if (hash_bit(groups[length]) == group_bit) begin
                    check_received(slot, groups[length], 64 + length, 100 + length, T_IRQ, "group by hash bit");
                    slot = slot + 1;
                end
            reg_read(12'h400 + 8 * (TXB + slot), word);
            check(word[15], "groups outside the hash left out");
        end
        reg_write(12'h048, 32'h0);
        reg_write(12'h04c, 32'h0);
        reg_write(12'h004, 32'h7f);
        refill;
        reg_write(12'h000, 32'h0000a400);
        repeat (20) @(posedge clk);
        reg_write(12'h000, 32'h0000a403);
        build(STATION, 64, 35, 0);
        send(64, 0, 0, 60, -1);

        // A frame over 1536 bytes is flagged and stays inside the buffer.
        build(STATION, 64, 32, 0);
        send(64, 0, 0, 60, -1);
        buf_read(1536 * (TXB + 3), 2, kept);
        build(STATION, 1600, 33, 0);
        send(1600, 0, 0, 60, -1);
        reg_read(12'h400 + 8 * (TXB + 2), word);
        check(word == {16'd1600, T_IRQ | 16'h0008}, "too long");
        buf_read(1536 * (TXB + 3), 2, word);
        check(word == kept, "buffer after the long frame kept");
        build(STATION, 64, 34, 0);
        send(64, 0, 0, 60, 20);
        check_received(3, STATION, 64, 34, T_IRQ | 16'h0020, "invalid symbol");
        check_received(1, STATION, 64, 32, T_IRQ, "frame before the long one");

        // A source left pending by an acknowledge raises the request again.
        reg_write(12'h004, 32'h7f);
        pulses = irqs;
        queue(0, 60, 40, T_IRQ | T_CRC);
        build(STATION, 64, 41, 0);
        send(64, 0, 0, 60, -1);
        repeat (400) @(negedge rmii_clk);
        reg_read(12'h004, word); check(word == 32'h05, "TXF and RXF pending");
        check(irqs == pulses + 1, "one request for both sources");
        reg_write(12'h004, 32'h01);
        repeat (4) @(posedge clk);
        check(irqs == pulses + 2, "request repeated for the source left pending");
        reg_write(12'h008, 32'h7b);
        repeat (4) @(posedge clk);
        check(irqs == pulses + 2, "masked source");
        reg_write(12'h008, 32'h7f);
        repeat (4) @(posedge clk);
        check(irqs == pulses + 3, "request when the mask opens");
        reg_write(12'h004, 32'h7f);

        // Closing and opening the device returns both rings to the start.
        reg_write(12'h000, 32'h0000a400);
        repeat (20) @(posedge clk);
        init_ring;
        reg_write(12'h000, 32'h0000a403);
        build(STATION, 64, 50, 0);
        send(64, 0, 0, 60, -1);
        check_received(0, STATION, 64, 50, T_IRQ, "first descriptor after reopening");
        reg_write(12'h004, 32'h7f);
        buf_read(15'd8, 2, word);
        check(word == 32'h0, "transmit buffer reads zero");
        transmit(0, 60, 51, T_IRQ | T_CRC, 64, "first descriptor after reopening");
        reg_write(12'h004, 32'h7f);
        refill;

        // Both directions at once. The receive sources are masked, and
        // the ring keeps the first frames.
        reg_write(12'h008, 32'h01);
        fork
            begin : transmit_side
                integer t;
                for (t = 0; t < 12; t = t + 1)
                    transmit((t + 1) % TXB, 60 + 97 * t, 60 + t,
                             T_IRQ | T_CRC | ((t + 1) % TXB == TXB - 1 ? T_WRAP : 16'h0), 64 + 97 * t, "both directions");
            end
            begin : receive_side
                integer r;
                for (r = 0; r < 12; r = r + 1) begin
                    build(STATION, 64 + 113 * r, 80 + r, 0);
                    send(64 + 113 * r, r % 3, r % 4, 400, -1);
                end
            end
        join
        for (i = 0; i < RXB; i = i + 1) begin
            slot = (1 + i) % RXB;
            check_received(slot, STATION, 64 + 113 * i, 80 + i, T_IRQ | (slot == RXB - 1 ? T_WRAP : 16'h0),
                           "both directions, received");
        end
        reg_read(12'h004, word); check(word[4], "BUSY for the frames past the ring");

        $display("%0d checks, %0d errors", checks, errors);
        if (errors == 0)
            $display("ETHERNET PASS");
        $finish;
    end

    initial begin
        #400000000;
        $display("FAIL: timeout");
        $finish;
    end
endmodule
