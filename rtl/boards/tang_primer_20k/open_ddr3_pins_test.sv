// Digital models for the PLL, the differential buffers and IODELAY. OSER4
// and IDES4 come from the same upstream checkout as the synthesized PHY.
// The IODELAY model passes the signal through: the step delay is a
// silicon property, set from board measurements.
`timescale 1ns/1ps
module gw2a_rpll #(parameter FCLKIN="27", IDIV_SEL=3, FBDIV_SEL=23, ODIV_SEL=4, DYN_SDIV_SEL=2)
    (input clkin, reset, output reg clkout=1, clockd=0, output clockp, lock);
    localparam real PERIOD = 2000.0 * (IDIV_SEL+1) / (27*(FBDIV_SEL+1));
    always #(PERIOD/4.0) clkout = !clkout;
    always @(posedge clkout) clockd <= !clockd;
    assign lock = !reset;
endmodule

module ELVDS_OBUF(input I, output O, OB);
    assign O = I, OB = ~I;
endmodule

module ELVDS_IOBUF(input I, OEN, output O, inout IO, IOB);
    TLVDS_IOBUF pad(.*);
endmodule

module IODELAY #(parameter [6:0] C_STATIC_DLY = 0)
    (input DI, SDTAP, SETN, VALUE, output DO, DF);
    assign DO = DI, DF = 1'b0;
endmodule

module primer_open_ddr3_pins_test;
    GSR GSR(1'b1);
    reg clk=0, reset_n=0, app_cmd_en=0, app_wr_en=0;
    reg [2:0] app_cmd=0;
    reg [27:0] app_addr=0;
    reg [15:0] app_mask=0;
    reg [127:0] app_wdata=0;
    wire [127:0] app_rdata;
    wire app_clk, app_calibrated, app_cmd_ready, app_wr_ready, app_rd_valid, memory_locked;
    wire [12:0] ddr_addr;
    wire [2:0] ddr_bank;
    wire ddr_cs, ddr_ras, ddr_cas, ddr_we, ddr_ck, ddr_ck_n, ddr_cke, ddr_odt, ddr_reset_n;
    wire [1:0] ddr_dm, ddr_dqs, ddr_dqs_n;
    wire [15:0] ddr_dq;
    primer_open_ddr3 dut(.*);
    always #18.519 clk = !clk;

    // One x16 BL8 location, at the pins. Model DLL-off read latency of
    // five clocks plus the selected clock-to-strobe delay.
    localparam real PERIOD = 1000.0/97.875;
    real read_delay;
    initial if (!$value$plusargs("read_delay=%f", read_delay)) read_delay = 6.0;
    reg driving=0, strobe=0;
    reg [15:0] dq=0;
    assign ddr_dqs = driving ? {2{strobe}} : 2'bzz;
    assign ddr_dqs_n = driving ? {2{~strobe}} : 2'bzz;
    assign ddr_dq = driving ? dq : 16'hzzzz;
    reg [127:0] ram = 128'h0123_4567_89ab_cdef_fedc_ba98_7654_3210;
    integer reads=0, writes=0, write_beat=8;

    task automatic drive_read;
        integer beat;
        begin
            repeat (4) @(posedge ddr_ck);
            #(read_delay);
            driving = 1;
            strobe = 0;
            #(PERIOD);
            for (beat=0; beat<8; beat=beat+1) begin
                dq = ram[16*beat +: 16];
                strobe = !strobe;
                #(PERIOD/2);
            end
            driving = 0;
        end
    endtask

    realtime write_command, preamble, postamble;
    realtime reset_release, cke_asserted;
    reg awaiting_release = 0;
    integer mode_count = 0;
    reg zq_initialized = 0;
    always @(posedge ddr_reset_n) if (reset_n) begin
        reset_release = $realtime;
        if (reset_release < 200000) $fatal(1, "DDR RESET# released before 200 us");
    end
    always @(posedge ddr_cke) if (reset_n) begin
        cke_asserted = $realtime;
        if (!ddr_reset_n || cke_asserted - reset_release < 500000)
            $fatal(1, "DDR CKE asserted before the 500 us startup delay");
    end
    always @(posedge ddr_ck) if (ddr_cke && !ddr_cs) begin
        case ({ddr_ras, ddr_cas, ddr_we})
            3'b000: begin
                // MR2 (CWL6), MR3, MR1 (DLL off), MR0 (CL6, BL8).
                case (mode_count)
                    0: if ({ddr_bank, ddr_addr} !== {3'd2, 13'h008} ||
                            $realtime - cke_asserted < 170) $fatal(1, "Invalid MR2 or tXPR");
                    1: if ({ddr_bank, ddr_addr} !== {3'd3, 13'h000}) $fatal(1, "Invalid MR3");
                    2: if ({ddr_bank, ddr_addr} !== {3'd1, 13'h001}) $fatal(1, "Invalid MR1");
                    3: if ({ddr_bank, ddr_addr} !== {3'd0, 13'h320}) $fatal(1, "Invalid MR0");
                    default: $fatal(1, "Unexpected mode register write");
                endcase
                mode_count = mode_count + 1;
            end
            3'b110: begin
                if (mode_count != 4 || ddr_addr[10] !== 1'b1) $fatal(1, "Invalid ZQCL");
                zq_initialized = 1;
            end
            3'b011: if (!zq_initialized) $fatal(1, "ACT before ZQCL");
            3'b100: begin
                writes <= writes + 1;
                write_beat = 0;
                write_command = $realtime;
                preamble = 0;
            end
            3'b101: begin
                reads <= reads + 1;
                fork drive_read(); join_none
            end
        endcase
    end

    always @(ddr_dqs[0]) if (awaiting_release) begin
        if (ddr_dqs[0] !== 1'bz || $realtime - postamble < 0.3*PERIOD)
            $fatal(1, "Incorrect write postamble");
        awaiting_release = 0;
    end else if (!driving && write_beat < 8) begin
        if (ddr_dqs[0] === 1'b0 && write_beat == 0)
            preamble = $realtime;
        if (ddr_dqs[0] === 1'b1 || (write_beat > 0 && ddr_dqs[0] === 1'b0)) begin
            if (write_beat == 0 && (preamble == 0 || $realtime - preamble < 0.89*PERIOD ||
                    $realtime-write_command < 5.74*PERIOD || $realtime-write_command > 6.26*PERIOD))
                $fatal(1, "Incorrect write preamble or CWL6 strobe timing");
            if (ddr_dqs[1] !== ddr_dqs[0] || ddr_dqs_n !== ~ddr_dqs ||
                    $isunknown(ddr_dm) || $isunknown(ddr_dq))
                $fatal(1, "Invalid strobe, mask or data on write beat %0d", write_beat);
            if (!ddr_dm[0]) ram[16*write_beat +: 8] = ddr_dq[7:0];
            if (!ddr_dm[1]) ram[16*write_beat+8 +: 8] = ddr_dq[15:8];
            write_beat = write_beat + 1;
            if (write_beat == 8) begin
                awaiting_release = 1;
                postamble = $realtime;
            end
        end
    end

    task automatic issue(input bit read_cmd);
        @(negedge app_clk);
        while (!app_cmd_ready) @(negedge app_clk);
        app_cmd_en = 1;
        app_wr_en = !read_cmd;
        app_cmd = {2'b0, read_cmd};
        @(negedge app_clk);
        app_cmd_en = 0;
        app_wr_en = 0;
    endtask

    reg [127:0] expected;
    integer i;
    initial begin
        #65 reset_n = 1;
        wait (app_calibrated);
        issue(1);
        wait (app_rd_valid);
        if (app_rdata !== ram) $fatal(1, "Initial read %h, expected %h", app_rdata, ram);
        expected = ram;
        app_wdata = 128'hba09_aa72_e1a8_363d_c4dd_abcd_5461_dff1;
        for (i=0; i<16; i=i+1) begin
            app_mask = ~(16'h1 << i);
            expected[8*i +: 8] = app_wdata[8*i +: 8];
            issue(0);
            issue(1);
            wait (app_rd_valid);
            if (app_rdata !== expected || ram !== expected)
                $fatal(1, "Masked write %0d: read %h, chip holds %h, expected %h", i, app_rdata, ram, expected);
        end
        $display("Open DDR3 PHY trained and passed 16 masked pin-level write/readbacks, clock %.3f MHz, read delay %.1f ns",
                 1000.0/PERIOD, read_delay);
        $finish;
    end

    initial begin
        repeat (100000) @(posedge app_clk);
        $fatal(1, "Timed out after %0d pin reads and %0d writes", reads, writes);
    end
endmodule
