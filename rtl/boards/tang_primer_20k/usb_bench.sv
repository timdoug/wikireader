// Bench test of the USB mouse host on the Dock: the host runs on the PHY
// clock and a status line goes out on the USB serial port at 115200 baud
// for each change, at most 20 a second, and once a second without one:
//
//   usb c1 s7 F id 00070424 ep2 mp08 r1 f00 n0003 b0 x0012 yfff0
//
// c: PHY clock seen in the last 10 ms. s: host stage (usb_host.sv, 7 is
// polling). F or L: full or low speed. id: PHY product and vendor ID. ep:
// mouse endpoint. mp: control packet size. r: last transaction result.
// f: restarts. n: reports. b: buttons. x and y: movement summed since the
// previous line.
module primer_usb_bench (
    input  wire       clk,
    output wire [1:0] led_n,
    output wire       uart_tx,
    input  wire       ulpi_clk,
    input  wire       ulpi_dir,
    input  wire       ulpi_nxt,
    output wire       ulpi_stp,
    output wire       ulpi_rst,
    inout  wire [7:0] ulpi_data
);
    // The ULPI logic runs on the falling edge of the PHY clock, half a
    // cycle from the PHY outputs and inputs. The inverted clock enters the
    // global network through a BUFG, since the PHY clock pin is not a
    // global clock input.
    wire uclk_n, uclk;
    LUT1 #(.INIT(2'b01)) clock_invert (.I0(ulpi_clk), .F(uclk_n));
    BUFG clock_buffer (.I(uclk_n), .O(uclk));
    wire [7:0] data_out;
    assign ulpi_data = ulpi_dir ? 8'hzz : data_out;
    assign ulpi_rst = 1'b1;

    reg [4:0] reset_count = 0;
    wire ureset = !reset_count[4];
    always @(posedge uclk)
        if (ureset)
            reset_count <= reset_count + 5'd1;

    wire report, low_speed;
    wire [2:0] buttons;
    wire [7:0] dx, dy, failures, max_packet;
    wire [3:0] stage, last_result, mouse_ep;
    wire [31:0] phy_id;
    usb_mouse host (
        .clk(uclk), .reset(ureset), .ulpi_dir(ulpi_dir), .ulpi_nxt(ulpi_nxt),
        .ulpi_data_in(ulpi_data), .ulpi_data_out(data_out), .ulpi_stp(ulpi_stp),
        .report(report), .buttons(buttons), .dx(dx), .dy(dy), .stage(stage),
        .low_speed(low_speed), .phy_id(phy_id), .last_result(last_result),
        .failures(failures), .mouse_ep(mouse_ep), .max_packet(max_packet)
    );

    // Snapshot on the PHY clock, handed over by a toggle and its return.
    reg request = 0, alive = 0, ack = 0;
    reg [2:0] ack_sync = 0;
    reg [15:0] sum_x = 0, sum_y = 0, reports = 0;
    reg [3:0] snap_stage, snap_result, snap_ep;
    reg snap_speed;
    reg [31:0] snap_id;
    reg [7:0] snap_failures, snap_packet;
    reg [2:0] snap_buttons;
    reg [15:0] snap_x, snap_y, snap_reports;
    reg [3:0] seen_stage;
    reg [7:0] seen_failures;
    reg changed = 0;
    always @(posedge uclk) begin
        alive <= !alive;
        ack_sync <= {ack_sync[1:0], ack};
        if (report || stage != seen_stage || failures != seen_failures)
            changed <= 1;
        seen_stage <= stage;
        seen_failures <= failures;
        if (report) begin
            sum_x <= sum_x + {{8{dx[7]}}, dx};
            sum_y <= sum_y + {{8{dy[7]}}, dy};
            reports <= reports + 16'd1;
        end
        if (ack_sync[2] == request && changed) begin
            changed <= 0;
            request <= !request;
            snap_stage <= stage;
            snap_result <= last_result;
            snap_ep <= mouse_ep;
            snap_speed <= low_speed;
            snap_id <= phy_id;
            snap_failures <= failures;
            snap_packet <= max_packet;
            snap_buttons <= buttons;
            snap_x <= report ? sum_x + {{8{dx[7]}}, dx} : sum_x;
            snap_y <= report ? sum_y + {{8{dy[7]}}, dy} : sum_y;
            snap_reports <= report ? reports + 16'd1 : reports;
            sum_x <= 0;
            sum_y <= 0;
            if (report)
                reports <= reports + 16'd1;
        end
    end

    // Printer on the 27 MHz board clock.
    reg [2:0] request_sync = 0, alive_sync = 0;
    reg [18:0] alive_count = 0;
    reg clock_seen = 0;
    reg [24:0] heartbeat = 0;
    reg [20:0] spacing = 0;
    reg [9:0] baud = 0;
    reg [3:0] bit_index = 0;
    reg [9:0] shifter = 10'h3ff;
    reg [6:0] chars_left = 0;
    localparam integer LENGTH = 62;
    reg [8*LENGTH-1:0] line;
    reg [2:0] lit = 0;

    function [7:0] hex(input [3:0] n);
        hex = n < 10 ? 8'h30 + n : 8'h57 + n;
    endfunction
    wire [8*LENGTH-1:0] text = {
        "usb c", hex({3'b0, clock_seen}), " s", hex(snap_stage), " ", snap_speed ? "L" : "F",
        " id ", hex(snap_id[31:28]), hex(snap_id[27:24]), hex(snap_id[23:20]), hex(snap_id[19:16]),
        hex(snap_id[15:12]), hex(snap_id[11:8]), hex(snap_id[7:4]), hex(snap_id[3:0]),
        " ep", hex(snap_ep), " mp", hex(snap_packet[7:4]), hex(snap_packet[3:0]),
        " r", hex(snap_result), " f", hex(snap_failures[7:4]), hex(snap_failures[3:0]),
        " n", hex(snap_reports[15:12]), hex(snap_reports[11:8]), hex(snap_reports[7:4]), hex(snap_reports[3:0]),
        " b", hex({1'b0, snap_buttons}),
        " x", hex(snap_x[15:12]), hex(snap_x[11:8]), hex(snap_x[7:4]), hex(snap_x[3:0]),
        " y", hex(snap_y[15:12]), hex(snap_y[11:8]), hex(snap_y[7:4]), hex(snap_y[3:0]),
        "\r\n"
    };

    assign uart_tx = shifter[0];
    assign led_n = {!clock_seen, snap_stage != 4'd7};

    always @(posedge clk) begin
        request_sync <= {request_sync[1:0], request};
        alive_sync <= {alive_sync[1:0], alive};
        // 10 ms without a PHY clock edge clears clock_seen.
        if (alive_sync[2] != alive_sync[1]) begin
            alive_count <= 0;
            clock_seen <= 1;
        end else if (alive_count == 19'd270000) begin
            clock_seen <= 0;
        end else begin
            alive_count <= alive_count + 19'd1;
        end
        if (heartbeat != 0)
            heartbeat <= heartbeat - 25'd1;
        if (spacing != 0)
            spacing <= spacing - 21'd1;
        if (chars_left == 0 && spacing == 0 && (request_sync[2] != ack || heartbeat == 0)) begin
            ack <= request_sync[2];
            line <= text;
            chars_left <= 7'(LENGTH);
            heartbeat <= 25'd27000000;
            spacing <= 21'd1350000;
        end
        // 115200 baud: 234 clocks a bit.
        if (baud != 0) begin
            baud <= baud - 10'd1;
        end else if (bit_index != 0) begin
            shifter <= {1'b1, shifter[9:1]};
            bit_index <= bit_index - 4'd1;
            baud <= 10'd233;
        end else if (chars_left != 0) begin
            shifter <= {1'b1, line[8*LENGTH-1 -: 8], 1'b0};
            line <= line << 8;
            chars_left <= chars_left - 7'd1;
            bit_index <= 4'd9;
            baud <= 10'd233;
        end
    end
endmodule
