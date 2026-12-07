// External memory for the OneChipBook-12: 32 MB of 16-bit SDR SDRAM on the
// CPU clock, behind the fabric's fetch, data and display ports.
//
// The SDRAM runs CAS latency 2 with sequential bursts of eight reads and
// single-location writes. Each of the four banks keeps its last row open.
// Byte address bits 9:1 select the column, 11:10 the bank and 24:12 the
// row, so neighbouring kilobytes sit in different banks.
//
// Fetch: two 16-byte line buffers in one block RAM, the line's address bit 4
// selecting the buffer. A request registered on one edge is answered in the
// following cycle. A miss reads the line, and the following line is then
// read into the other buffer. A store to a buffered line drops that buffer.
//
// Data: one access at a time. A byte or halfword read is one beat and a word
// read two, with the burst cut short by BURST TERMINATE. Reads return the
// value right-justified. A store is answered on the clock after it is
// accepted and goes to the SDRAM afterwards, and the port stays busy until
// it has.
//
// Display: v_req reads lines v_line and v_line + 1 into a block RAM whose
// read port is clocked on the falling edge, so v_word follows v_index within
// the cycle.
module onechipbook12_sdram #(
    // Clocks from a READ command leaving its register to its first beat in
    // the input register. CAS latency 2 puts the beat on the third edge
    // after the command is driven.
    parameter integer READ_LATENCY = 3,
    parameter integer INIT_CLOCKS = 10000,
    parameter integer REFRESH_CLOCKS = 320
) (
    input  wire        clk, reset,

    input  wire        i_req,
    input  wire [24:0] i_addr,
    output wire        i_ready,
    output wire [15:0] i_rdata,

    input  wire        d_valid, d_write,
    input  wire [24:0] d_addr,
    input  wire [1:0]  d_size,
    input  wire [31:0] d_wdata,
    output wire        d_busy,
    output reg         d_ready,
    output reg  [31:0] d_rdata,

    input  wire        v_req,
    input  wire [20:0] v_line,
    output reg  [20:0] v_base,
    output reg  [1:0]  v_valid,
    input  wire [2:0]  v_index,
    output wire [31:0] v_word,

    output reg         sd_cke = 0, sd_cs_n = 1, sd_ras_n = 1, sd_cas_n = 1, sd_we_n = 1,
    output reg  [1:0]  sd_ba,
    output reg  [12:0] sd_a,
    output reg  [1:0]  sd_dqm,
    output reg  [15:0] sd_dq_out,
    output reg         sd_dq_oe,
    input  wire [15:0] sd_dq_in
);
    localparam [3:0] CMD_NOP = 4'b0111, CMD_ACT = 4'b0011, CMD_READ = 4'b0101,
                     CMD_WRITE = 4'b0100, CMD_BST = 4'b0110, CMD_PRE = 4'b0010,
                     CMD_REF = 4'b0001, CMD_MRS = 4'b0000;
    // Single-location writes, CAS latency 2, sequential bursts of eight.
    localparam [12:0] MODE = 13'h0223;
    localparam [15:0] T_RP = 2, T_RCD = 2, T_RFC = 4, T_WR = 2;

    // Input register for the data pins.
    reg [15:0] dq;
    always @(posedge clk)
        dq <= sd_dq_in;

    // ------------------------------------------------------------------
    // Fetch line buffers
    // ------------------------------------------------------------------
    reg [19:0] i_tag [0:1];
    reg [1:0] i_valid;
    reg i_req_q;
    reg [24:0] i_addr_q;
    wire [20:0] i_line_q = i_addr_q[24:4];
    assign i_ready = i_req_q && i_valid[i_line_q[0]] && i_tag[i_line_q[0]] == i_line_q[20:1];

    reg [15:0] fetch_ram [0:15];
    reg [15:0] fetch_q;
    reg fill_we;
    reg [3:0] fill_waddr;
    reg [15:0] fill_wdata;
    always @(posedge clk) begin
        if (fill_we)
            fetch_ram[fill_waddr] <= fill_wdata;
        fetch_q <= fetch_ram[i_addr[4:1]];
    end
    assign i_rdata = fetch_q;

    // ------------------------------------------------------------------
    // Display line buffer
    // ------------------------------------------------------------------
    // A word is written once its upper halfword arrives, so the buffer is
    // one 32-bit block RAM. Quartus builds RAMs of eight words from logic,
    // so it is declared with sixteen.
    (* ramstyle = "M4K" *) reg [31:0] video_ram [0:15];
    reg video_we;
    reg [2:0] video_waddr;
    reg [31:0] video_wdata;
    reg [15:0] video_low_half;
    reg [31:0] video_q;
    always @(posedge clk)
        if (video_we)
            video_ram[{1'b0, video_waddr}] <= video_wdata;
    always @(negedge clk)
        video_q <= video_ram[{1'b0, v_index}];
    assign v_word = video_q;

    // ------------------------------------------------------------------
    // Requests
    // ------------------------------------------------------------------
    // Data access held from acceptance until it has been carried out.
    reg d_pending, d_write_q;
    reg [24:0] d_addr_q;
    reg [1:0] d_size_q;
    reg [31:0] d_wdata_q;
    assign d_busy = d_pending;

    // Fetch line wanted: the missed line, then the following one.
    reg f_pending, f_prefetch;
    reg [20:0] f_line;
    // Display lines wanted. A request that arrives during a display read
    // makes that read's data stale.
    reg [1:0] v_pending;
    reg v_stale;

    // ------------------------------------------------------------------
    // Command sequencer
    // ------------------------------------------------------------------
    localparam [3:0] S_INIT = 0, S_INIT_PRE = 1, S_INIT_MRS = 2, S_IDLE = 3, S_WAIT = 4,
                     S_ACT = 5, S_ISSUE = 6, S_DATA = 7, S_REFRESH = 8;
    localparam [1:0] OP_FETCH = 0, OP_VIDEO = 1, OP_READ = 2, OP_WRITE = 3;
    reg [3:0] state, after_wait;
    reg [15:0] wait_count;
    reg [1:0] init_refreshes;
    reg [9:0] refresh_count;
    reg refresh_due;
    reg [3:0] open;
    reg [12:0] open_row [0:3];

    reg [1:0] op;
    reg [24:0] op_addr;
    reg op_second, op_stale, write_high;
    reg [3:0] beat_index, beats;
    reg [READ_LATENCY:0] read_pipe;

    wire [1:0] op_bank = op_addr[11:10];
    wire [12:0] op_row = op_addr[24:12];
    wire [8:0] op_column = op_addr[9:1];
    wire beat_valid = read_pipe[READ_LATENCY] || beat_index != 0;
    wire op_busy = state == S_ACT || state == S_ISSUE || state == S_DATA ||
                   (state == S_WAIT && after_wait != S_IDLE && after_wait != S_REFRESH);

    // A filled line becomes valid two clocks after its last beat, once the
    // block RAM returns the beat to a read of the same word.
    reg [1:0] settle;
    reg [20:0] settle_line;

    task automatic command(input [3:0] c);
        {sd_cs_n, sd_ras_n, sd_cas_n, sd_we_n} <= c;
    endtask

    integer n;
    always @(posedge clk) begin
        command(CMD_NOP);
        sd_dq_oe <= 0;
        sd_dqm <= 2'b11;
        fill_we <= 0;
        video_we <= 0;
        d_ready <= 0;
        read_pipe <= {read_pipe[READ_LATENCY-1:0], 1'b0};
        i_req_q <= i_req;
        i_addr_q <= i_addr;
        settle <= {settle[0], 1'b0};
        if (settle[1]) begin
            i_valid[settle_line[0]] <= 1;
            i_tag[settle_line[0]] <= settle_line[20:1];
        end
        if (state == S_IDLE) begin
            op_stale <= 0;
            v_stale <= 0;
        end

        if (refresh_count != 0)
            refresh_count <= refresh_count - 1'b1;
        else
            refresh_due <= 1;

        // Accept a data access. A store is answered at once.
        if (d_valid && !d_pending) begin
            d_pending <= 1;
            d_write_q <= d_write;
            d_addr_q <= d_addr;
            d_size_q <= d_size;
            d_wdata_q <= d_wdata;
            d_ready <= d_write;
            if (d_write) begin
                // A store into a buffered or arriving fetch line drops it.
                for (n = 0; n < 2; n = n + 1)
                    if (i_tag[n] == d_addr[24:5] && d_addr[4] == n[0])
                        i_valid[n] <= 0;
                if (settle != 0 && settle_line == d_addr[24:4]) begin
                    settle <= 0;
                    if (settle[1])
                        i_valid[settle_line[0]] <= 0;
                end
                if (state == S_IDLE ? f_pending && f_line == d_addr[24:4] :
                    op == OP_FETCH && op_addr[24:4] == d_addr[24:4])
                    op_stale <= 1;
            end
        end

        // A fetch miss asks for its line, replacing a queued request.
        if (i_req_q && !i_ready && !(f_pending && f_line == i_line_q) &&
            !(op_busy && op == OP_FETCH && op_addr[24:4] == i_line_q) &&
            !(settle != 0 && settle_line == i_line_q)) begin
            f_pending <= 1;
            f_prefetch <= 0;
            f_line <= i_line_q;
        end

        if (v_req) begin
            v_pending <= 2'b11;
            v_base <= v_line;
            v_valid <= 0;
            if (op_busy && op == OP_VIDEO)
                v_stale <= 1;
        end

        case (state)
        S_INIT: begin
            sd_cke <= 1;
            if (wait_count == 0) begin
                command(CMD_PRE);
                sd_a[10] <= 1;
                wait_count <= T_RP;
                state <= S_INIT_PRE;
            end else begin
                wait_count <= wait_count - 1'b1;
            end
        end
        S_INIT_PRE: begin
            if (wait_count != 0) begin
                wait_count <= wait_count - 1'b1;
            end else if (init_refreshes != 2) begin
                command(CMD_REF);
                init_refreshes <= init_refreshes + 1'b1;
                wait_count <= T_RFC;
            end else begin
                command(CMD_MRS);
                sd_ba <= 0;
                sd_a <= MODE;
                wait_count <= 2;
                state <= S_INIT_MRS;
            end
        end
        S_INIT_MRS: begin
            if (wait_count != 0)
                wait_count <= wait_count - 1'b1;
            else
                state <= S_IDLE;
        end
        S_WAIT: begin
            if (wait_count != 0)
                wait_count <= wait_count - 1'b1;
            else
                state <= after_wait;
        end
        S_REFRESH: begin
            command(CMD_REF);
            refresh_due <= 0;
            refresh_count <= 10'(REFRESH_CLOCKS - 1);
            wait_count <= T_RFC;
            after_wait <= S_IDLE;
            state <= S_WAIT;
        end
        S_IDLE: begin
            if (refresh_due) begin
                if (open != 0) begin
                    command(CMD_PRE);
                    sd_a[10] <= 1;
                    open <= 0;
                    wait_count <= T_RP - 1;
                    after_wait <= S_REFRESH;
                    state <= S_WAIT;
                end else begin
                    state <= S_REFRESH;
                end
            end else if (v_pending != 0 && !v_req) begin
                op <= OP_VIDEO;
                op_second <= !v_pending[0];
                op_addr <= {v_base + {20'b0, !v_pending[0]}, 4'b0};
                state <= S_ACT;
            end else if (d_pending) begin
                op <= d_write_q ? OP_WRITE : OP_READ;
                op_addr <= d_addr_q;
                state <= S_ACT;
            end else if (f_pending) begin
                op <= OP_FETCH;
                op_addr <= {f_line, 4'b0};
                state <= S_ACT;
            end
        end
        S_ACT: begin
            // Open the row, closing another row in the bank first.
            if (open[op_bank] && open_row[op_bank] == op_row) begin
                state <= S_ISSUE;
            end else if (open[op_bank]) begin
                command(CMD_PRE);
                sd_ba <= op_bank;
                sd_a[10] <= 0;
                open[op_bank] <= 0;
                wait_count <= T_RP - 1;
                after_wait <= S_ACT;
                state <= S_WAIT;
            end else begin
                command(CMD_ACT);
                sd_ba <= op_bank;
                sd_a <= op_row;
                open[op_bank] <= 1;
                open_row[op_bank] <= op_row;
                wait_count <= T_RCD - 1;
                after_wait <= S_ISSUE;
                state <= S_WAIT;
            end
        end
        S_ISSUE: begin
            sd_ba <= op_bank;
            sd_a <= {4'b0000, op_column};
            beat_index <= 0;
            if (op == OP_WRITE) begin
                command(CMD_WRITE);
                sd_dq_oe <= 1;
                if (d_size_q == 0) begin
                    sd_dq_out <= {d_wdata_q[7:0], d_wdata_q[7:0]};
                    sd_dqm <= op_addr[0] ? 2'b01 : 2'b10;
                end else begin
                    sd_dq_out <= d_wdata_q[15:0];
                    sd_dqm <= 2'b00;
                end
                write_high <= d_size_q == 2;
            end else begin
                command(CMD_READ);
                sd_dqm <= 2'b00;
                read_pipe[0] <= 1;
                beats <= op == OP_READ ? (d_size_q == 2 ? 4'd2 : 4'd1) : 4'd8;
            end
            if (op == OP_FETCH)
                i_valid[op_addr[4]] <= 0;
            state <= S_DATA;
        end
        S_DATA: begin
            if (op == OP_WRITE) begin
                if (write_high) begin
                    // A word's upper half goes to the following column.
                    command(CMD_WRITE);
                    sd_ba <= op_bank;
                    sd_a <= {4'b0000, op_column + 9'd1};
                    sd_dq_oe <= 1;
                    sd_dqm <= 2'b00;
                    sd_dq_out <= d_wdata_q[31:16];
                    write_high <= 0;
                end else begin
                    d_pending <= 0;
                    wait_count <= T_WR - 1;
                    after_wait <= S_IDLE;
                    state <= S_WAIT;
                end
            end else begin
                sd_dqm <= 2'b00;
                // BURST TERMINATE one clock before the last wanted beat
                // leaves the SDRAM (CAS latency less one).
                if (op == OP_READ && read_pipe[beats == 2 ? 1 : 0])
                    command(CMD_BST);
                if (beat_valid) begin
                    beat_index <= beat_index + 1'b1;
                    case (op)
                    OP_FETCH: begin
                        fill_we <= 1;
                        fill_waddr <= {op_addr[4], beat_index[2:0]};
                        fill_wdata <= dq;
                    end
                    OP_VIDEO: begin
                        video_low_half <= dq;
                        video_we <= beat_index[0];
                        video_waddr <= {op_second, beat_index[2:1]};
                        video_wdata <= {dq, video_low_half};
                    end
                    default: begin
                        if (beat_index == 0)
                            d_rdata <= d_size_q == 0 ? {24'b0, op_addr[0] ? dq[15:8] : dq[7:0]} :
                                       {16'b0, dq};
                        else
                            d_rdata[31:16] <= dq;
                    end
                    endcase
                    if (beat_index + 1'b1 == beats) begin
                        state <= S_IDLE;
                        case (op)
                        OP_FETCH: begin
                            if (!op_stale && !(d_valid && !d_pending && d_write &&
                                               d_addr[24:4] == op_addr[24:4])) begin
                                settle <= 2'b01;
                                settle_line <= op_addr[24:4];
                            end
                            // Read the following line ahead unless a miss
                            // replaced the request meanwhile.
                            if (f_pending && f_line == op_addr[24:4]) begin
                                f_line <= op_addr[24:4] + 1'b1;
                                f_prefetch <= 1;
                                f_pending <= !f_prefetch &&
                                    !(i_valid[!op_addr[4]] && i_tag[!op_addr[4]] ==
                                      op_addr[24:5] + {19'b0, op_addr[4]});
                            end
                        end
                        OP_VIDEO: begin
                            if (!v_stale && !v_req) begin
                                v_pending[op_second] <= 0;
                                v_valid[op_second] <= 1;
                            end
                        end
                        default: begin
                            d_pending <= 0;
                            d_ready <= 1;
                        end
                        endcase
                    end
                end
            end
        end
        default: state <= S_IDLE;
        endcase

        if (reset) begin
            state <= S_INIT;
            wait_count <= INIT_CLOCKS[15:0];
            init_refreshes <= 0;
            refresh_count <= 10'(REFRESH_CLOCKS - 1);
            refresh_due <= 0;
            open <= 0;
            i_valid <= 0;
            i_req_q <= 0;
            settle <= 0;
            d_pending <= 0;
            d_ready <= 0;
            f_pending <= 0;
            f_prefetch <= 0;
            v_pending <= 0;
            v_valid <= 0;
            read_pipe <= 0;
            sd_cke <= 0;
            command(CMD_NOP);
        end
    end
endmodule
