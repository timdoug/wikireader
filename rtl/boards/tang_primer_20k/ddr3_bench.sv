// Bench test for the open DDR3 controller and PHY on the Dock. The memory
// PLL, controller, PHY and pins are the ones in the WikiReader build. Each
// pass writes every 16-byte line of the 128 MiB guest window with
// pseudo-random data, overwrites a random set of bytes in each line with
// the inverted data under the byte masks, then reads every line back and
// compares it. A pass takes several seconds, longer than the 64 ms refresh
// interval, so the readback also checks refresh.
//
// The report goes to the Dock USB serial port at 57600 baud, 8N1:
//   DDR3 bench: memory PLL locked       after reset
//   DDR3 bench: waiting for calibration once a second until calibrated
//   DDR3 bench: calibrated
//   pass P errors E dq D first L xor X  after each pass
// P is the pass number and E the number of lines that read back wrong. D
// ORs the error bits of every wrong line folded onto 16 bits; bit i set
// means a failure on DQ line i. L is the first wrong line and X the XOR of
// the data read and expected there. A stall message names the line and the
// phase (1 write, 2 masked write, 3 read) of a command still unfinished
// after about a second.
//
// LED 0 changes state after each pass. LED 1 lights after the first wrong
// line and stays lit until S0 resets the test.
module primer_ddr3_bench #(
    parameter integer LINE_BITS = 23,
    parameter integer BAUD_DIV = 1699,      // 97.875 MHz / 57600
    parameter integer SECOND = 97875000
) (
    input  wire        clk, reset_n,
    output wire [1:0]  led_n,
    output wire        uart_tx,
    output wire [12:0] ddr_addr,
    output wire [2:0]  ddr_bank,
    output wire        ddr_cs, ddr_ras, ddr_cas, ddr_we, ddr_ck, ddr_ck_n,
    output wire        ddr_cke, ddr_odt, ddr_reset_n,
    output wire [1:0]  ddr_dm,
    inout  wire [15:0] ddr_dq,
    inout  wire [1:0]  ddr_dqs, ddr_dqs_n
);
    wire app_clk, memory_locked, app_calibrated;
    wire app_cmd_ready, app_wr_ready, app_rd_valid;
    reg app_cmd_en = 0, app_wr_en = 0;
    reg [2:0] app_cmd = 0;
    reg [27:0] app_addr = 0;
    reg [127:0] app_wdata = 0;
    reg [15:0] app_mask = 0;
    wire [127:0] app_rdata;

`ifdef PRIMER_DDR3_BENCH_SIM
    primer_ddr3_bench_model #(.LINE_BITS(LINE_BITS)) ddr (.*);
`else
    primer_open_ddr3 ddr (.*);
`endif

    reg [1:0] reset_pipe = 2'b11;
    always @(posedge app_clk or negedge reset_n)
        if (!reset_n) reset_pipe <= 2'b11;
        else reset_pipe <= {reset_pipe[0], 1'b0};
    wire reset = reset_pipe[1];

    // xorshift128, one 32-bit word a clock.
    reg [31:0] rx, ry, rz, rw;
    wire [31:0] rt = rx ^ (rx << 11);
    wire [31:0] rnext = rw ^ (rw >> 19) ^ rt ^ (rt >> 8);

    function automatic [127:0] expand(input [15:0] bytes);
        integer b;
        for (b = 0; b < 16; b = b + 1) expand[8*b +: 8] = {8{bytes[b]}};
    endfunction

    function automatic [7:0] hex(input [3:0] n);
        hex = n < 10 ? "0" + n : "a" + n - 10;
    endfunction

    function automatic [8*4-1:0] hex16(input [15:0] v);
        integer i;
        for (i = 0; i < 4; i = i + 1) hex16[8*i +: 8] = hex(v[4*i +: 4]);
    endfunction

    function automatic [8*6-1:0] hex24(input [23:0] v);
        integer i;
        for (i = 0; i < 6; i = i + 1) hex24[8*i +: 8] = hex(v[4*i +: 4]);
    endfunction

    function automatic [8*8-1:0] hex32(input [31:0] v);
        integer i;
        for (i = 0; i < 8; i = i + 1) hex32[8*i +: 8] = hex(v[4*i +: 4]);
    endfunction

    function automatic [8*32-1:0] hex128(input [127:0] v);
        integer i;
        for (i = 0; i < 32; i = i + 1) hex128[8*i +: 8] = hex(v[4*i +: 4]);
    endfunction

    // A message is right-aligned in msg; leading zero bytes are skipped.
    localparam integer MSG_BYTES = 96;
    reg [8*MSG_BYTES-1:0] msg = 0;
    reg [6:0] msg_left = 0;
    reg [10:0] baud = 0;
    reg [9:0] tx_shift = 10'h3ff;
    reg [3:0] tx_bits = 0;
    assign uart_tx = tx_shift[0];
    wire printing = msg_left != 0 || tx_bits != 0;

    localparam [3:0] HELLO = 0, CAL_WAIT = 1, PASS_START = 2, GEN = 3,
        WRITE = 4, MASKED = 5, READ = 6, CHECK = 7, NEXT = 8, REPORT = 9;
    reg [3:0] state = HELLO;
    reg [1:0] phase = 1;             // 1 write, 2 masked write, 3 read
    reg [LINE_BITS-1:0] line = 0;
    reg [2:0] gen_count = 0;
    reg [127:0] data = 0;
    reg [15:0] bytes = 0;
    reg [31:0] pass = 0, errors = 0;
    reg [15:0] dq_bits = 0;
    reg [23:0] first_line = 0;
    reg [127:0] first_xor = 0;
    reg error_seen = 0;
    reg [26:0] timer = 0;
    reg timer_done = 0;              // timer reached SECOND - 1
    reg waiting = 0;

    wire [127:0] expected = data ^ expand(bytes);
    wire [127:0] diff = app_rdata ^ expected;
    // The PHY carries one 16-bit DQ beat in each half of a DFI word.
    wire [15:0] fold = diff[15:0] | diff[31:16] | diff[47:32] | diff[63:48] |
        diff[79:64] | diff[95:80] | diff[111:96] | diff[127:112];
    wire [23:0] line24 = line;
    wire [31:0] seed = {pass[15:0], ~pass[15:0]} ^ 32'h01234567;

    always @(posedge app_clk) begin
        // Serial transmitter.
        if (tx_bits != 0) begin
            if (baud == BAUD_DIV - 1) begin
                baud <= 0;
                tx_shift <= {1'b1, tx_shift[9:1]};
                tx_bits <= tx_bits - 1'b1;
            end else baud <= baud + 1'b1;
        end else if (msg_left != 0) begin
            if (msg[8*MSG_BYTES-1 -: 8] != 0) begin
                tx_shift <= {1'b1, msg[8*MSG_BYTES-1 -: 8], 1'b0};
                tx_bits <= 10;
                baud <= 0;
            end
            msg <= msg << 8;
            msg_left <= msg_left - 1'b1;
        end

        app_cmd_en <= 0;
        app_wr_en <= 0;
        if (waiting) timer <= timer + 1'b1;
        timer_done <= timer >= SECOND - 2;
        if (reset) begin
            state <= HELLO;
            error_seen <= 0;
            pass <= 0;
            waiting <= 0;
        end else case (state)
            HELLO: if (!printing) begin
                msg <= "DDR3 bench: memory PLL locked\015\n";
                msg_left <= MSG_BYTES;
                timer <= 0;
                timer_done <= 0;
                waiting <= 1;
                state <= CAL_WAIT;
            end
            CAL_WAIT: if (app_calibrated && !printing) begin
                msg <= "DDR3 bench: calibrated\015\n";
                msg_left <= MSG_BYTES;
                waiting <= 0;
                state <= PASS_START;
            end else if (timer_done && !printing) begin
                msg <= "DDR3 bench: waiting for calibration\015\n";
                msg_left <= MSG_BYTES;
                timer <= 0;
                timer_done <= 0;
            end
            PASS_START: begin
                {rx, ry, rz, rw} <= {seed, 32'd362436069, 32'd521288629, 32'd88675123};
                line <= 0;
                phase <= 1;
                errors <= 0;
                dq_bits <= 0;
                first_line <= 0;
                first_xor <= 0;
                gen_count <= 0;
                state <= GEN;
            end
            // Four data words and the byte-enable word for the line.
            GEN: begin
                {rx, ry, rz, rw} <= {ry, rz, rw, rnext};
                if (gen_count == 4) begin
                    bytes <= rnext[15:0];
                    gen_count <= 0;
                    timer <= 0;
                    timer_done <= 0;
                    waiting <= 1;
                    state <= phase == 3 ? READ : WRITE;
                end else begin
                    data[32*gen_count +: 32] <= rnext;
                    gen_count <= gen_count + 1'b1;
                end
            end
            WRITE: if (app_cmd_ready && !app_cmd_en) begin
                app_cmd_en <= 1;
                app_wr_en <= 1;
                app_cmd <= 3'b000;
                app_addr <= {1'b0, line24[22:20], 1'b0, line24[19:0], 3'b0};
                app_wdata <= data;
                app_mask <= 16'h0;
                phase <= 2;
                timer <= 0;
                timer_done <= 0;
                state <= MASKED;
            end
            // The second write inverts the bytes selected by the enable word.
            MASKED: if (app_cmd_ready && !app_cmd_en) begin
                app_cmd_en <= 1;
                app_wr_en <= 1;
                app_wdata <= ~data;
                app_mask <= ~bytes;
                phase <= 1;
                waiting <= 0;
                state <= NEXT;
            end
            READ: if (app_cmd_ready && !app_cmd_en) begin
                app_cmd_en <= 1;
                app_cmd <= 3'b001;
                app_addr <= {1'b0, line24[22:20], 1'b0, line24[19:0], 3'b0};
                timer <= 0;
                timer_done <= 0;
                state <= CHECK;
            end
            CHECK: if (app_rd_valid) begin
                waiting <= 0;
                if (diff != 0) begin
                    if (errors == 0) begin
                        first_line <= line24;
                        first_xor <= diff;
                    end
                    errors <= errors + 1'b1;
                    dq_bits <= dq_bits | fold;
                    error_seen <= 1;
                end
                state <= NEXT;
            end
            NEXT: if (&line) begin
                if (phase == 1) begin
                    // Restart the generator for the readback.
                    {rx, ry, rz, rw} <= {seed, 32'd362436069, 32'd521288629, 32'd88675123};
                    line <= 0;
                    phase <= 3;
                    state <= GEN;
                end else state <= REPORT;
            end else begin
                line <= line + 1'b1;
                state <= GEN;
            end
            REPORT: if (!printing) begin
                msg <= {"pass ", hex32(pass), " errors ", hex32(errors), " dq ",
                        hex16(dq_bits), " first ", hex24(first_line),
                        " xor ", hex128(first_xor), "\015\n"};
                msg_left <= MSG_BYTES;
                pass <= pass + 1'b1;
                state <= PASS_START;
            end
        endcase
        // Report a command still unfinished after a second, then keep waiting.
        if (!reset && waiting && state >= GEN && state != NEXT &&
                timer_done && !printing) begin
            msg <= {"DDR3 bench: stall at line ", hex24(line24), " phase ",
                    hex({2'b0, state == MASKED ? 2'd2 : phase}), "\015\n"};
            msg_left <= MSG_BYTES;
            timer <= 0;
            timer_done <= 0;
        end
    end

    assign led_n = ~{error_seen, pass[0]};
endmodule
