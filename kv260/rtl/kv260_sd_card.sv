// SD card in SPI mode, with its blocks held by the ARM side.
//
// The command set and the bytes on MISO follow the emulator's card model
// (emulator/src/sdcard.c): an SDHC card that answers each command after one
// idle byte, sends two idle bytes before each data token, and holds the line
// busy after a write. The card's blocks live in a file on the ARM side. A
// read waits for the ARM to copy the block into one of two read buffers,
// and the card sends 0xff until it arrives, which is the card's seek time
// on the bus. During a multiple-block read the following block is fetched
// into the other buffer while the current one is sent. A written block is
// handed to the ARM from a third buffer, and the card stays busy until the
// ARM reports it stored.
//
// The buffers are one memory of 32-bit words: read buffer 0 at words
// 0-127, read buffer 1 at 128-255, and the write buffer at 256-383. The
// ARM port reads and writes it a word at a time.
module kv260_sd_card (
    input  wire        clk, reset,
    // SPI from the WikiReader's SPI controller, mode 0, MSB first.
    input  wire        sck, mosi, cs_n,
    output reg         miso,
    // The byte link: link_strobe exchanges link_tx for link_rx in place of
    // eight SCK cycles, whenever link_ready is high.
    input  wire        link_strobe,
    input  wire [7:0]  link_tx,
    output wire        link_ready,
    output wire [7:0]  link_rx,

    // Card description from the ARM: size in 512-byte blocks, and whether
    // writes are kept.
    input  wire [31:0] blocks,
    input  wire        writable,

    // One request to the ARM at a time. The ARM copies the block into or
    // out of the buffer and raises done for one clock.
    output reg         request,
    output reg         request_write,
    output reg  [1:0]  request_buffer,
    output reg  [31:0] request_block,
    input  wire        done,

    // ARM port into the buffers.
    input  wire        arm_write,
    input  wire [8:0]  arm_word,
    input  wire [31:0] arm_wdata,
    output reg  [31:0] arm_rdata,

    output reg  [31:0] blocks_read, blocks_written
);
    localparam [1:0] CONT_NONE = 2'd0, CONT_REG = 2'd1, CONT_BLOCK = 2'd2;
    localparam [2:0] REG_CSD = 3'd0, REG_CID = 3'd1, REG_SCR = 3'd2, REG_ZERO64 = 3'd3;
    // What the byte being sent does when its exchange completes.
    localparam [1:0] ACT_NONE = 2'd0, ACT_POP = 2'd1, ACT_BUSY = 2'd2, ACT_REFILL = 2'd3;

    // ------------------------------------------------------------------
    // Card state
    // ------------------------------------------------------------------
    reg idle, expect_acmd, byte_addressed;
    reg collecting, receiving, awaiting_token, write_multi, streaming;
    reg write_busy, write_done;
    reg [2:0] cmdlen;
    reg [7:0] cmd [0:4];
    reg [9:0] wlen;
    reg crc_seen;
    reg [31:0] write_blk, stream_blk;

    // The response queue: rlen bytes from rbuf, then an optional data
    // block with a token and a CRC.
    reg [7:0] rbuf [0:6];
    reg [2:0] rlen;
    reg [1:0] cont;
    reg [2:0] reg_kind;
    reg [9:0] qpos;
    reg [15:0] crc;
    reg q_buffer;
    reg [31:0] q_block;

    // Read buffers and the one request to the ARM.
    reg [1:0] buf_valid;
    reg [31:0] buf_tag [0:1];
    reg fill_discard;

    wire [9:0] reg_len = reg_kind == REG_CSD || reg_kind == REG_CID ? 10'd16 :
                         reg_kind == REG_SCR ? 10'd8 : 10'd64;
    wire [9:0] q_total = cont == CONT_REG ? {7'b0, rlen} + reg_len + 10'd3 :
                         cont == CONT_BLOCK ? {7'b0, rlen} + 10'd517 : {7'b0, rlen};
    wire q_active = qpos < q_total;
    wire [9:0] rel = qpos - {7'b0, rlen};
    wire in_rbuf = qpos < {7'b0, rlen};
    wire block_ready = buf_valid[q_buffer] && buf_tag[q_buffer] == q_block;

    function automatic [15:0] crc16_byte(input [15:0] c, input [7:0] d);
        integer i;
        reg [15:0] r;
        begin
            r = c ^ {d, 8'h00};
            for (i = 0; i < 8; i = i + 1)
                r = r[15] ? (r << 1) ^ 16'h1021 : r << 1;
            crc16_byte = r;
        end
    endfunction

    // CSD v2.0 with C_SIZE from the block count, CID all zero, SCR v2.
    wire [31:0] csize = ((blocks + 32'd1023) >> 10) - 32'd1;
    function automatic [7:0] reg_byte(input [2:0] kind, input [5:0] i);
        begin
            reg_byte = 8'h00;
            if (kind == REG_CSD)
                case (i)
                    0: reg_byte = 8'h40;  1: reg_byte = 8'h0e;  2: reg_byte = 8'h00;
                    3: reg_byte = 8'h32;  4: reg_byte = 8'h5b;  5: reg_byte = 8'h59;
                    6: reg_byte = 8'h00;  7: reg_byte = {2'b0, csize[21:16]};
                    8: reg_byte = csize[15:8];  9: reg_byte = csize[7:0];
                    10: reg_byte = 8'h7f; 11: reg_byte = 8'h80; 12: reg_byte = 8'h0a;
                    13: reg_byte = 8'h40; 14: reg_byte = 8'h00; 15: reg_byte = 8'h01;
                    default: reg_byte = 8'h00;
                endcase
            else if (kind == REG_SCR)
                reg_byte = i == 0 ? 8'h02 : i == 1 ? 8'h05 : 8'h00;
        end
    endfunction

    // ------------------------------------------------------------------
    // Buffer memory. Port A belongs to the card, port B to the ARM.
    // ------------------------------------------------------------------
    reg [31:0] mem [0:383];
    reg [8:0] a_word;
    reg [31:0] a_q;
    reg a_we;
    reg [3:0] a_lanes;
    reg [31:0] a_wdata;
    integer lane;
    always @(posedge clk) begin
        for (lane = 0; lane < 4; lane = lane + 1)
            if (a_we && a_lanes[lane])
                mem[a_word][lane*8 +: 8] <= a_wdata[lane*8 +: 8];
        a_q <= mem[a_word];
    end
    always @(posedge clk) begin
        if (arm_write)
            mem[arm_word] <= arm_wdata;
        arm_rdata <= mem[arm_word];
    end

    // The data byte after the current one is read ahead. The queue
    // position moves at most once a byte, which is at least three clocks
    // on the byte link and 32 on SCK.
    wire [9:0] next_rel = rel + 10'd1;
    wire [8:0] next_index = next_rel[8:0] - 9'd3;
    reg [1:0] prefetch_lane;
    wire [7:0] prefetched = a_q[prefetch_lane*8 +: 8];

    // ------------------------------------------------------------------
    // The byte the card sends next, decided from the state after the
    // previous exchange.
    // ------------------------------------------------------------------
    reg [7:0] peek_byte;
    reg [1:0] peek_act;
    reg peek_data;
    always @* begin
        peek_byte = 8'hff;
        peek_act = ACT_NONE;
        peek_data = 0;
        if (write_busy && !q_active && !write_done) begin
            peek_byte = 8'h00;
            peek_act = ACT_BUSY;
        end else if (collecting || receiving) begin
            peek_byte = 8'hff;
        end else if (q_active) begin
            peek_act = ACT_POP;
            if (in_rbuf) begin
                peek_byte = rbuf[qpos[2:0]];
            end else if (cont == CONT_REG) begin
                if (rel == 0) begin
                    peek_byte = 8'hfe;
                end else if (rel <= reg_len) begin
                    peek_byte = reg_byte(reg_kind, rel[5:0] - 6'd1);
                    peek_data = 1;
                end else begin
                    peek_byte = rel == reg_len + 10'd1 ? crc[15:8] : crc[7:0];
                end
            end else begin
                if (rel < 2) begin
                    peek_byte = 8'hff;
                end else if (rel == 2) begin
                    // The card is still seeking until the block arrives.
                    peek_byte = block_ready ? 8'hfe : 8'hff;
                    peek_act = block_ready ? ACT_POP : ACT_NONE;
                end else if (rel < 515) begin
                    peek_byte = prefetched;
                    peek_data = 1;
                end else begin
                    peek_byte = rel == 515 ? crc[15:8] : crc[7:0];
                end
            end
        end else if (streaming && !awaiting_token) begin
            // The next block of a multiple-block read starts with an idle
            // byte.
            peek_byte = 8'hff;
            peek_act = ACT_REFILL;
        end
    end

    // ------------------------------------------------------------------
    // SPI bit level
    // ------------------------------------------------------------------
    reg last_sck, last_cs_n, selected;
    reg [2:0] bits;
    reg [7:0] shift, out;
    reg [1:0] out_act;
    reg out_data;
    reg exchange, load_out;
    reg [7:0] in_byte;
    wire rising = !cs_n && sck && !last_sck;
    wire falling = !cs_n && !sck && last_sck;
    // A strobe stands for a byte's eighth rising edge. The byte after it is
    // chosen two clocks later, so exchanges come at most every third clock,
    // and the read ahead of the next data byte keeps up.
    assign link_rx = out;
    assign link_ready = !cs_n && selected && !exchange && !load_out && !link_strobe;

    // ------------------------------------------------------------------
    // Requests to the ARM
    // ------------------------------------------------------------------
    // A wanted fill: the block for the queue, then the block after it.
    wire want_demand = q_active && cont == CONT_BLOCK && !block_ready &&
                       !(request && !request_write && request_buffer[0] == q_buffer &&
                         request_block == q_block);
    wire next_buffer = !q_buffer;
    wire want_ahead = streaming && cont == CONT_BLOCK && block_ready &&
                      !(buf_valid[next_buffer] && buf_tag[next_buffer] == stream_blk);
    reg write_pending;

    // Choose a buffer for a block that neither holds: never the one an
    // outstanding fill is writing, otherwise the one the queue isn't using.
    function automatic buffer_for(input [31:0] blk);
        begin
            if (buf_valid[0] && buf_tag[0] == blk)
                buffer_for = 0;
            else if (buf_valid[1] && buf_tag[1] == blk)
                buffer_for = 1;
            else if (request && !request_write && request_block == blk)
                buffer_for = request_buffer[0];
            else if (request && !request_write)
                buffer_for = !request_buffer[0];
            else
                buffer_for = !q_buffer;
        end
    endfunction

    // ------------------------------------------------------------------
    // Exchange: the state update for a completed byte, following
    // sd_spi_exchange() with the byte already sent.
    // ------------------------------------------------------------------
    wire [5:0] index = cmd[0][5:0];

    task automatic respond(input [7:0] r1);
        begin
            rbuf[0] <= 8'hff;
            rbuf[1] <= r1;
            rlen <= 3'd2;
            cont <= CONT_NONE;
            qpos <= 0;
            crc <= 0;
        end
    endtask

    task automatic queue_block(input [31:0] blk);
        begin
            cont <= CONT_BLOCK;
            q_block <= blk;
            q_buffer <= buffer_for(blk);
            if (!(buf_valid[buffer_for(blk)] && buf_tag[buffer_for(blk)] == blk))
                buf_valid[buffer_for(blk)] <= 0;
            crc <= 0;
            blocks_read <= blocks_read + 1'b1;
        end
    endtask

    task automatic execute;
        reg app;
        reg [5:0] idx;
        reg [31:0] a, blk;
        begin
            app = expect_acmd;
            idx = index;
            a = {cmd[1], cmd[2], cmd[3], cmd[4]};
            blk = byte_addressed ? {9'b0, cmd[1], cmd[2], cmd[3][7:1]} : a;
            expect_acmd <= 0;
            streaming <= 0;
            if (app && idx == 41) begin
                idle <= 0;
                byte_addressed <= 0;
                respond(8'h00);
            end else if (app && idx == 13) begin
                respond(8'h00);
                rbuf[2] <= 8'h00;
                rlen <= 3'd3;
                cont <= CONT_REG;
                reg_kind <= REG_ZERO64;
            end else if (app && idx == 23) begin
                respond(8'h00);
            end else if (app && idx == 51) begin
                respond(8'h00);
                cont <= CONT_REG;
                reg_kind <= REG_SCR;
            end else case (idx)
                1: begin
                    idle <= 0;
                    byte_addressed <= 1;
                    respond(8'h00);
                end
                0: begin
                    idle <= 1;
                    respond(8'h01);
                end
                8: begin
                    respond(8'h01);
                    rbuf[2] <= 8'h00; rbuf[3] <= 8'h00; rbuf[4] <= 8'h01; rbuf[5] <= 8'haa;
                    rlen <= 3'd6;
                end
                55: begin
                    expect_acmd <= 1;
                    respond(idle ? 8'h01 : 8'h00);
                end
                58: begin
                    respond(8'h00);
                    rbuf[2] <= 8'hc0; rbuf[3] <= 8'hff; rbuf[4] <= 8'h80; rbuf[5] <= 8'h00;
                    rlen <= 3'd6;
                end
                6: begin
                    respond(8'h00);
                    cont <= CONT_REG;
                    reg_kind <= REG_ZERO64;
                end
                13: begin
                    respond(8'h00);
                    rbuf[2] <= 8'h00;
                    rlen <= 3'd3;
                end
                59, 16, 12: respond(8'h00);
                9, 10: begin
                    respond(8'h00);
                    cont <= CONT_REG;
                    reg_kind <= idx == 9 ? REG_CSD : REG_CID;
                end
                17, 18: begin
                    respond(8'h00);
                    queue_block(blk);
                    if (idx == 18) begin
                        streaming <= 1;
                        stream_blk <= blk + 1;
                    end
                end
                24, 25: begin
                    respond(8'h00);
                    awaiting_token <= 1;
                    write_multi <= idx == 25;
                    write_blk <= blk;
                    wlen <= 0;
                end
                default: respond(8'h04);
            endcase
        end
    endtask

    always @(posedge clk) begin
        last_sck <= sck;
        last_cs_n <= cs_n;
        exchange <= 0;
        load_out <= 0;
        a_we <= 0;
        if (done)
            request <= 0;

        if (reset) begin
            miso <= 1;
            bits <= 0;
            out <= 8'hff;
            out_act <= ACT_NONE;
            out_data <= 0;
            selected <= 0;
            idle <= 1;
            expect_acmd <= 0;
            byte_addressed <= 0;
            collecting <= 0;
            receiving <= 0;
            awaiting_token <= 0;
            write_multi <= 0;
            streaming <= 0;
            write_busy <= 0;
            write_done <= 0;
            write_pending <= 0;
            cmdlen <= 0;
            rlen <= 0;
            cont <= CONT_NONE;
            qpos <= 0;
            q_buffer <= 0;
            buf_valid <= 0;
            request <= 0;
            fill_discard <= 0;
            blocks_read <= 0;
            blocks_written <= 0;
        end else begin
            // Bit level. A byte completes on its eighth rising edge, the
            // state moves on the next clock, and the following byte is
            // chosen on the clock after that, before the falling edge that
            // puts its first bit on MISO.
            if (cs_n) begin
                bits <= 0;
                miso <= 1;
                if (!last_cs_n) begin
                    // sd_spi_deselect(): the write busy state survives.
                    selected <= 0;
                    cmdlen <= 0;
                    collecting <= 0;
                    rlen <= 0;
                    cont <= CONT_NONE;
                    qpos <= 0;
                    streaming <= 0;
                    awaiting_token <= 0;
                    receiving <= 0;
                    write_multi <= 0;
                end
            end else begin
                if (!selected) begin
                    selected <= 1;
                    load_out <= 1;
                end
                if (link_strobe) begin
                    in_byte <= link_tx;
                    exchange <= 1;
                end else if (rising) begin
                    shift <= {shift[6:0], mosi};
                    bits <= bits + 1'b1;
                    if (bits == 7) begin
                        in_byte <= {shift[6:0], mosi};
                        exchange <= 1;
                    end
                end else if (falling) begin
                    miso <= out[~bits];
                end
            end
            if (load_out) begin
                out <= peek_byte;
                out_act <= peek_act;
                out_data <= peek_data;
                if (bits == 0 && !sck)
                    miso <= peek_byte[7];
            end

            // The byte level.
            if (exchange) begin
                load_out <= 1;
                if (out_act != ACT_BUSY) begin
                    if (write_busy) begin
                        write_busy <= 0;
                        write_done <= 0;
                    end
                    if (collecting) begin
                        if (cmdlen == 5) begin
                            collecting <= 0;
                            execute;
                        end else begin
                            cmd[cmdlen] <= in_byte;
                            cmdlen <= cmdlen + 1'b1;
                        end
                    end else if (receiving) begin
                        if (wlen < 512) begin
                            a_we <= 1;
                            a_word <= 9'd256 + {2'b0, wlen[8:2]};
                            a_lanes <= 4'b0001 << wlen[1:0];
                            a_wdata <= {4{in_byte}};
                            wlen <= wlen + 1'b1;
                        end else if (!crc_seen) begin
                            crc_seen <= 1;
                        end else begin
                            // finish_block(): the verdict, then busy.
                            receiving <= 0;
                            rbuf[0] <= writable && write_blk < blocks ? 8'h05 : 8'h0d;
                            rbuf[1] <= 8'h00;
                            rlen <= 3'd2;
                            cont <= CONT_NONE;
                            qpos <= 0;
                            if (writable && write_blk < blocks) begin
                                write_busy <= 1;
                                write_done <= 0;
                                write_pending <= 1;
                                blocks_written <= blocks_written + 1'b1;
                                // Readers of this block must see the new data.
                                if (buf_tag[0] == write_blk) buf_valid[0] <= 0;
                                if (buf_tag[1] == write_blk) buf_valid[1] <= 0;
                                if (request && !request_write && request_block == write_blk)
                                    fill_discard <= 1;
                            end
                            write_blk <= write_blk + 1'b1;
                            wlen <= 0;
                            if (!write_multi)
                                awaiting_token <= 0;
                        end
                    end else if (awaiting_token) begin
                        if (out_act == ACT_POP) begin
                            qpos <= qpos + 1'b1;
                        end else if (in_byte == 8'hfe || in_byte == 8'hfc) begin
                            receiving <= 1;
                            wlen <= 0;
                            crc_seen <= 0;
                        end else if (in_byte == 8'hfd) begin
                            awaiting_token <= 0;
                            write_multi <= 0;
                        end
                    end else if (streaming && in_byte[7:6] == 2'b01) begin
                        rlen <= 0;
                        cont <= CONT_NONE;
                        qpos <= 0;
                        streaming <= 0;
                        collecting <= 1;
                        cmd[0] <= in_byte;
                        cmdlen <= 1;
                    end else if (out_act == ACT_POP) begin
                        qpos <= qpos + 1'b1;
                        if (out_data)
                            crc <= crc16_byte(crc, out);
                    end else if (q_active) begin
                        // Waiting for the block: the token is still to come.
                    end else if (in_byte[7:6] == 2'b01) begin
                        collecting <= 1;
                        cmd[0] <= in_byte;
                        cmdlen <= 1;
                    end else if (out_act == ACT_REFILL) begin
                        // The idle byte just sent was the new block's first.
                        rlen <= 0;
                        qpos <= 1;
                        queue_block(stream_blk);
                        stream_blk <= stream_blk + 1'b1;
                    end
                end
            end

            // Prefetch the data byte after the current one.
            if (!a_we && !(exchange && receiving)) begin
                a_word <= {1'b0, q_buffer, next_index[8:2]};
                prefetch_lane <= next_index[1:0];
            end

            // Requests: a write first, then the queue's block, then the
            // next block of a multiple-block read.
            if (done) begin
                if (request_write) begin
                    write_done <= 1;
                end else begin
                    if (!fill_discard) begin
                        buf_valid[request_buffer[0]] <= 1;
                        buf_tag[request_buffer[0]] <= request_block;
                    end
                    fill_discard <= 0;
                end
            end else if (!request) begin
                if (write_pending && !exchange) begin
                    request <= 1;
                    request_write <= 1;
                    request_buffer <= 2'd2;
                    request_block <= write_blk - 1'b1;
                    write_pending <= 0;
                end else if (want_demand && !exchange) begin
                    request <= 1;
                    request_write <= 0;
                    request_buffer <= {1'b0, q_buffer};
                    request_block <= q_block;
                end else if (want_ahead && !exchange) begin
                    request <= 1;
                    request_write <= 0;
                    request_buffer <= {1'b0, next_buffer};
                    request_block <= stream_blk;
                    buf_valid[next_buffer] <= 0;
                end
            end
        end
    end
endmodule
