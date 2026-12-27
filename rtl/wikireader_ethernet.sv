// An Ethernet MAC for the guest with an RMII port, in the register layout
// of the OpenCores 10/100 MAC that the ethoc driver of Linux reads.
//
// The register block takes word accesses. index is the word number:
//
//   0x00 MODER       RXEN (0), TXEN (1), BRO (3), PRO (5) act here; the
//                    other bits are stored
//   0x04 INT_SOURCE  TXF (0), RXF (2), RXE (3), BUSY (4); a written one
//                    clears a bit
//   0x08 INT_MASK
//   0x20 TX_BD_NUM   the number of the first receive descriptor
//   0x2c MIICOMMAND  READ (1) or WRITE (2) starts an MDIO frame
//   0x30 MIIADDRESS  PHY address in bits 4:0, register in bits 12:8
//   0x34 MIITX_DATA, 0x38 MIIRX_DATA
//   0x3c MIISTATUS   BUSY (1), set from the command write to the end of
//                    the frame
//   0x40 MAC_ADDR0, 0x44 MAC_ADDR1, 0x48 ETH_HASH0, 0x4c ETH_HASH1
//   0x400 + 8n       descriptor n: the status and length word, then the
//                    buffer address
//
// IPGT, IPGR1, IPGR2, PACKETLEN, COLLCONF, CTRLMODER, MIIMODER and
// ETH_TXCTRL read their reset values and ignore writes. MDC is the clock
// divided by 2**MDC_DIVIDE_BITS.
//
// The buffers are block RAM beside the registers, the memory resource of
// the driver: TX_BUFFERS transmit buffers of 1536 bytes, then RX_BUFFERS
// receive buffers. Descriptor n uses buffer n, the address that the driver
// writes to it, so TX_BD_NUM has to equal TX_BUFFERS, which holds for the
// ring that the driver sets up over a region of this size. The buffer
// address word of a descriptor reads BUFFER_BASE + 1536 n. A transmit
// buffer takes writes of any size and reads zero. A receive buffer ignores
// writes. buffer_early is the word address of a read one clock before
// buffer_access, the clock on which the fabric accepts the request.
//
// interrupt is high for one clock when a masked source becomes pending,
// and again after a write to INT_SOURCE or INT_MASK that leaves one
// pending: the cause of a port input interrupt.
//
// The frame engines run on the 50 MHz RMII reference clock at 100 Mbit/s,
// full duplex. A received frame passes when the destination is the station
// address, the broadcast address (unless BRO), a multicast address whose
// hash bit is set, or any address with PRO. Frames shorter than 64 bytes
// are dropped. A frame that passes with every receive descriptor full sets
// BUSY. The CRC, too long (over 1536 bytes), dribble nibble and invalid
// symbol flags are reported in the descriptor.
//
// Signals cross between the clocks as toggles through two flip-flops. The
// values that go with a toggle are held until the answer returns. The
// station address, the hash and the mode bits are read on the RMII clock
// without synchronizers: the driver changes them between frames.
module wikireader_ethernet #(
    parameter integer TX_BUFFERS = 2,
    parameter integer RX_BUFFERS = 5,
    parameter [31:0] BUFFER_BASE = 32'h0,
    // The station address at reset, a locally administered one.
    parameter [47:0] MAC_ADDRESS = 48'h02_57_52_45_54_48,
    parameter integer MDC_DIVIDE_BITS = 6
) (
    input  wire        clk, reset,
    input  wire        access, write,
    input  wire [8:0]  index,
    input  wire [31:0] wdata,
    output reg  [31:0] rdata,
    input  wire        buffer_access,
    input  wire [14:0] buffer_addr,
    input  wire [1:0]  size,
    input  wire [12:0] buffer_early,
    output wire [31:0] buffer_rdata,
    output wire        interrupt,
    output wire        mdc, mdio_out, mdio_drive,
    input  wire        mdio_in,
    input  wire        rmii_clk,
    input  wire        rmii_crs_dv, rmii_rx_er,
    input  wire [1:0]  rmii_rxd,
    output reg         rmii_tx_en,
    output reg  [1:0]  rmii_txd
);
    localparam integer BUFFER_WORDS = 384;
    localparam integer TX_WORDS = TX_BUFFERS * BUFFER_WORDS;
    localparam integer RX_WORDS = RX_BUFFERS * BUFFER_WORDS;
    localparam integer BDS = TX_BUFFERS + RX_BUFFERS;
    localparam integer BD_BITS = $clog2(BDS);

    function automatic [31:0] crc_bit(input [31:0] crc, input data);
        crc_bit = {1'b0, crc[31:1]} ^ ((crc[0] ^ data) ? 32'hedb88320 : 32'h0);
    endfunction
    function automatic [31:0] crc_pair(input [31:0] crc, input [1:0] data);
        crc_pair = crc_bit(crc_bit(crc, data[0]), data[1]);
    endfunction

    // Registers
    reg [16:0] moder;
    reg [6:0] int_source, int_mask;
    reg [7:0] tx_bd_num;
    reg [4:0] mii_phy, mii_register;
    reg [15:0] mii_tx_data, mii_rx_data;
    reg [47:0] station;
    reg [63:0] hash;
    reg mii_busy;
    wire rx_enable = moder[0], tx_enable = moder[1];
    wire reject_broadcast = moder[3], promiscuous = moder[5];
    wire register_write = access && write && !index[8];
    wire [4:0] number = index[4:0];

    // Descriptors: bits 27:16 the length, bits 15:0 the flags. The CPU
    // reads one copy and the frame logic the other.
    reg [27:0] bd_cpu [0:(1 << BD_BITS)-1];
    reg [27:0] bd_frame [0:(1 << BD_BITS)-1];
    integer n;
    initial
        for (n = 0; n < (1 << BD_BITS); n = n + 1) begin
            bd_cpu[n] = 0;
            bd_frame[n] = 0;
        end
    wire [BD_BITS-1:0] bd_number = index[BD_BITS:1];
    wire bd_cpu_write = access && write && index[8] && !index[0];
    wire [27:0] bd_cpu_word = bd_cpu[bd_number];
    wire [31:0] bd_address = BUFFER_BASE + {15'b0, index[7:1], 10'b0} + {16'b0, index[7:1], 9'b0};

    reg [BD_BITS-1:0] tx_index, rx_index;
    reg tx_store, rx_store;
    reg [27:0] tx_word, rx_word;
    wire tx_grant = tx_store && !bd_cpu_write;
    wire rx_grant = rx_store && !bd_cpu_write && !tx_store;
    wire bd_write = bd_cpu_write || tx_store || rx_store;
    wire [BD_BITS-1:0] bd_write_number = bd_cpu_write ? bd_number : tx_store ? tx_index : rx_index;
    wire [27:0] bd_write_word = bd_cpu_write ? wdata[27:0] : tx_store ? tx_word : rx_word;
    always @(posedge clk)
        if (bd_write) begin
            bd_cpu[bd_write_number] <= bd_write_word;
            bd_frame[bd_write_number] <= bd_write_word;
        end

    // The transmit and receive sequencers read the frame copy on alternate
    // clocks. settle counts the clocks until a read shows a changed index
    // or a stored word.
    reg turn, bd_turn;
    reg [27:0] bd_q;
    always @(posedge clk) begin
        turn <= !turn;
        bd_turn <= turn;
        bd_q <= bd_frame[turn ? rx_index : tx_index];
        if (reset)
            turn <= 0;
    end

    always @* begin
        if (index[8])
            rdata = index[0] ? bd_address : {4'b0, bd_cpu_word};
        else
            case (number)
                5'd0: rdata = {15'b0, moder};
                5'd1: rdata = {25'b0, int_source};
                5'd2: rdata = {25'b0, int_mask};
                5'd3: rdata = 32'h00000012;
                5'd4: rdata = 32'h0000000c;
                5'd5: rdata = 32'h00000012;
                5'd6: rdata = 32'h00400600;
                5'd7: rdata = 32'h000f003f;
                5'd8: rdata = {24'b0, tx_bd_num};
                5'd10: rdata = 32'h00000064;
                5'd12: rdata = {19'b0, mii_register, 3'b0, mii_phy};
                5'd13: rdata = {16'b0, mii_tx_data};
                5'd14: rdata = {16'b0, mii_rx_data};
                5'd15: rdata = {30'b0, mii_busy, 1'b0};
                5'd16: rdata = station[31:0];
                5'd17: rdata = {16'b0, station[47:32]};
                5'd18: rdata = hash[31:0];
                5'd19: rdata = hash[63:32];
                default: rdata = 32'h0;
            endcase
    end

    // Toggles from the RMII clock.
    reg tx_start, rx_ack, rx_armed;
    reg tx_done, rx_done, rx_missed;
    reg [11:0] tx_length, rx_length;
    reg [3:0] rx_status;
    reg tx_pad, tx_append;
    reg [1:0] tx_done_sync, rx_done_sync;
    reg [2:0] rx_missed_sync;
    always @(posedge clk) begin
        tx_done_sync <= {tx_done_sync[0], tx_done};
        rx_done_sync <= {rx_done_sync[0], rx_done};
        rx_missed_sync <= {rx_missed_sync[1:0], rx_missed};
        if (reset) begin
            tx_done_sync <= 0;
            rx_done_sync <= 0;
            rx_missed_sync <= 0;
        end
    end

    // Transmit sequencer
    localparam [1:0] T_IDLE = 0, T_BUSY = 1, T_STORE = 2;
    reg [1:0] tx_state, tx_settle;
    reg [15:0] tx_flags;
    wire tx_last = tx_flags[13] || {1'b0, tx_index} + 1'b1 == tx_bd_num[BD_BITS:0];
    // Receive sequencer
    localparam [1:0] R_POLL = 0, R_STORE = 1, R_REARM = 2, R_ACK = 3;
    reg [1:0] rx_state, rx_settle;
    reg [15:0] rx_flags;
    reg [BD_BITS-1:0] rx_slot;
    wire rx_pending = rx_done_sync[1] != rx_ack;
    wire rx_last = rx_flags[13] || rx_index == BD_BITS'(BDS - 1);
    wire rx_error = rx_status != 0;

    // BUSY, RXE, RXF and TXF as they become pending.
    wire [6:0] events = {2'b0, rx_missed_sync[2] != rx_missed_sync[1], rx_grant && rx_flags[14] && rx_error,
                         rx_grant && rx_flags[14] && !rx_error, 1'b0, tx_grant && tx_flags[14]};
    reg level_q;
    wire level = |(int_source & int_mask);
    assign interrupt = level && !level_q;

    // MDIO: 32 ones, start, operation, PHY, register, turnaround and 16
    // data bits, shifted out as MDC falls and sampled before MDC rises.
    reg [MDC_DIVIDE_BITS-1:0] mdc_count;
    reg [6:0] mii_bit;
    reg [31:0] mii_shift;
    reg [15:0] mii_input;
    reg [1:0] mdio_sync;
    reg mii_read, mii_clock, mdio_level, mdio_enable;
    wire mdc_fall = &mdc_count;
    wire mdc_rise = mdc_count == {1'b0, {(MDC_DIVIDE_BITS-1){1'b1}}};
    assign mdc = mii_clock && mdc_count[MDC_DIVIDE_BITS-1];
    assign mdio_out = mdio_level;
    assign mdio_drive = mdio_enable;

    always @(posedge clk) begin
        mdc_count <= mdc_count + 1'b1;
        mdio_sync <= {mdio_sync[0], mdio_in};
        level_q <= level;
        int_source <= int_source | events;

        if (register_write)
            case (number)
                5'd0: moder <= wdata[16:0];
                5'd1: begin
                    int_source <= (int_source & ~wdata[6:0]) | events;
                    level_q <= 0;
                end
                5'd2: begin
                    int_mask <= wdata[6:0];
                    level_q <= 0;
                end
                5'd8: tx_bd_num <= wdata[7:0];
                5'd11:
                    if (!mii_busy && (wdata[1] || wdata[2])) begin
                        mii_busy <= 1;
                        mii_read <= wdata[1];
                        mii_bit <= 0;
                        mii_shift <= {2'b01, wdata[1] ? 2'b10 : 2'b01, mii_phy, mii_register, 2'b10, mii_tx_data};
                    end
                5'd12: begin
                    mii_phy <= wdata[4:0];
                    mii_register <= wdata[12:8];
                end
                5'd13: mii_tx_data <= wdata[15:0];
                5'd16: station[31:0] <= wdata;
                5'd17: station[47:32] <= wdata[15:0];
                5'd18: hash[31:0] <= wdata;
                5'd19: hash[63:32] <= wdata;
                default: begin end
            endcase

        if (mii_busy && mdc_rise)
            mii_input <= {mii_input[14:0], mdio_sync[1]};
        if (mii_busy && mdc_fall) begin
            if (mii_bit == 7'd64) begin
                mii_busy <= 0;
                mii_clock <= 0;
                mdio_enable <= 0;
                if (mii_read)
                    mii_rx_data <= mii_input;
            end else begin
                mii_clock <= 1;
                mdio_level <= mii_bit < 7'd32 || mii_shift[31];
                mdio_enable <= !(mii_read && mii_bit >= 7'd46);
                if (mii_bit >= 7'd32)
                    mii_shift <= {mii_shift[30:0], 1'b1};
                mii_bit <= mii_bit + 1'b1;
            end
        end

        // Transmit: a ready descriptor starts the frame engine, and the
        // answer clears READY and moves to the next descriptor.
        if (tx_settle != 0)
            tx_settle <= tx_settle - 1'b1;
        case (tx_state)
            T_IDLE:
                if (!tx_enable) begin
                    tx_index <= 0;
                    tx_settle <= 2'd3;
                end else if (tx_settle == 0 && !bd_turn && bd_q[15]) begin
                    tx_flags <= bd_q[15:0];
                    tx_length <= bd_q[27:16];
                    tx_pad <= bd_q[12];
                    tx_append <= bd_q[11];
                    tx_start <= !tx_start;
                    tx_state <= T_BUSY;
                end
            T_BUSY:
                if (tx_done_sync[1] == tx_start) begin
                    tx_word <= {tx_length, 1'b0, tx_flags[14:11], 11'b0};
                    tx_store <= tx_enable;
                    tx_state <= T_STORE;
                end
            default:
                if (tx_grant || !tx_store) begin
                    tx_store <= 0;
                    tx_index <= tx_last ? {BD_BITS{1'b0}} : tx_index + 1'b1;
                    tx_settle <= 2'd3;
                    tx_state <= T_IDLE;
                end
        endcase

        // Receive: an empty descriptor arms the frame engine for the
        // buffer. A received frame clears EMPTY, and the engine is
        // answered once the next descriptor has been read.
        if (rx_settle != 0)
            rx_settle <= rx_settle - 1'b1;
        case (rx_state)
            R_POLL:
                if (rx_settle == 0 && bd_turn) begin
                    rx_flags <= bd_q[15:0];
                    if (rx_pending) begin
                        rx_word <= {rx_length, 1'b0, bd_q[14:13], 7'b0, rx_status[3:1], 1'b0, rx_status[0], 1'b0};
                        rx_store <= rx_enable;
                        rx_state <= R_STORE;
                    end else if (!rx_enable) begin
                        rx_armed <= 0;
                        rx_index <= tx_bd_num[BD_BITS-1:0];
                        rx_slot <= 0;
                        rx_settle <= 2'd3;
                    end else begin
                        rx_armed <= bd_q[15];
                    end
                end
            R_STORE:
                if (rx_grant || !rx_store) begin
                    rx_store <= 0;
                    rx_armed <= 0;
                    if (rx_store) begin
                        rx_index <= rx_last ? tx_bd_num[BD_BITS-1:0] : rx_index + 1'b1;
                        rx_slot <= rx_last ? {BD_BITS{1'b0}} : rx_slot + 1'b1;
                    end
                    rx_settle <= 2'd3;
                    rx_state <= R_REARM;
                end
            R_REARM:
                if (rx_settle == 0 && bd_turn) begin
                    rx_flags <= bd_q[15:0];
                    rx_armed <= rx_enable && bd_q[15];
                    rx_state <= R_ACK;
                end
            default: begin
                rx_ack <= rx_done_sync[1];
                rx_state <= R_POLL;
            end
        endcase

        if (reset) begin
            moder <= 17'h0a000;
            int_source <= 0;
            int_mask <= 0;
            tx_bd_num <= 8'h40;
            mii_phy <= 0;
            mii_register <= 0;
            mii_tx_data <= 0;
            mii_rx_data <= 0;
            mii_busy <= 0;
            mii_clock <= 0;
            mdio_enable <= 0;
            mdio_level <= 1;
            mdc_count <= 0;
            station <= MAC_ADDRESS;
            hash <= 0;
            level_q <= 0;
            tx_state <= T_IDLE;
            tx_settle <= 2'd3;
            tx_index <= 0;
            tx_store <= 0;
            tx_start <= 0;
            rx_state <= R_POLL;
            rx_settle <= 2'd3;
            rx_index <= 0;
            rx_slot <= 0;
            rx_store <= 0;
            rx_ack <= 0;
            rx_armed <= 0;
        end
    end

    // Buffers, in banks of 512 words so that each maps to one block RAM
    // with a write port and a read port (wikireader_ethernet_ram). The CPU
    // writes the transmit banks in byte lanes and reads the receive banks
    // a word at a time; the frame engines hold the other ports.
    localparam integer TX_BANKS = (TX_WORDS + 511) / 512;
    localparam integer RX_BANKS = (RX_WORDS + 511) / 512;
    localparam integer TX_BANK_BITS = TX_BANKS > 1 ? $clog2(TX_BANKS) : 1;
    localparam integer RX_BANK_BITS = RX_BANKS > 1 ? $clog2(RX_BANKS) : 1;
    wire [12:0] tx_write_index = buffer_addr[14:2];
    wire tx_selected = tx_write_index < 13'(TX_WORDS);
    wire [3:0] lanes = (size == 0 ? 4'b0001 : size == 1 ? 4'b0011 : 4'b1111) << buffer_addr[1:0];
    wire [31:0] lane_data = wdata << {buffer_addr[1:0], 3'b0};
    wire [12:0] rx_read_index = buffer_early - 13'(TX_WORDS);
    wire [12:0] x_index, v_write_index;
    wire [31:0] v_write_word;
    wire v_write;
    wire [31:0] x_words [0:TX_BANKS-1];
    wire [31:0] rx_words [0:RX_BANKS-1];
    reg [3:0] rx_bank, x_bank;
    genvar bank;
    generate
        for (bank = 0; bank < TX_BANKS; bank = bank + 1) begin : tx_bank
            wikireader_ethernet_ram ram (
                .write_clk(clk),
                .lanes(buffer_access && write && tx_selected && tx_write_index[12:9] == bank ? lanes : 4'b0),
                .write_index(tx_write_index[8:0]), .write_word(lane_data),
                .read_clk(rmii_clk), .read_index(x_index[8:0]), .read_word(x_words[bank])
            );
        end
        for (bank = 0; bank < RX_BANKS; bank = bank + 1) begin : rx_bank_ram
            wikireader_ethernet_ram ram (
                .write_clk(rmii_clk), .lanes({4{v_write && v_write_index[12:9] == bank}}),
                .write_index(v_write_index[8:0]), .write_word(v_write_word),
                .read_clk(clk), .read_index(rx_read_index[8:0]), .read_word(rx_words[bank])
            );
        end
    endgenerate
    always @(posedge clk)
        rx_bank <= rx_read_index[12:9];
    always @(posedge rmii_clk)
        x_bank <= x_index[12:9];
    wire [31:0] rx_read = rx_words[rx_bank[RX_BANK_BITS-1:0]];
    wire [31:0] x_word = x_words[x_bank[TX_BANK_BITS-1:0]];
    assign buffer_rdata = tx_selected ? 32'h0 : rx_read >> {buffer_addr[1:0], 3'b0};

    // The RMII clock domain.
    reg [1:0] reset_sync = 2'b11, tx_start_sync = 0, rx_ack_sync = 0, rx_armed_sync = 0;
    wire rmii_reset = reset_sync[1];
    always @(posedge rmii_clk) begin
        reset_sync <= {reset_sync[0], reset};
        tx_start_sync <= {tx_start_sync[0], tx_start};
        rx_ack_sync <= {rx_ack_sync[0], rx_ack};
        rx_armed_sync <= {rx_armed_sync[0], rx_armed};
    end

    // Transmit engine: a gap of 96 bit times, 31 preamble pairs and the
    // start pair, the buffer bytes with zeros up to 60 when the descriptor
    // asks for padding, and the complemented CRC.
    localparam [1:0] X_IDLE = 0, X_PREAMBLE = 1, X_DATA = 2, X_CRC = 3;
    reg [1:0] x_state = X_IDLE, x_pair;
    reg [5:0] x_gap;
    reg [4:0] x_count;
    reg [11:0] x_byte, x_length, x_total;
    reg [12:0] x_base;
    reg [31:0] x_crc;
    reg x_append;
    wire x_next = x_state == X_DATA && x_pair == 2'd3;
    wire [11:0] x_fetch = x_byte + {11'b0, x_next};
    wire [7:0] x_data = x_byte < x_length ? x_word[8*x_byte[1:0] +: 8] : 8'h00;
    wire [1:0] x_out = x_data[2*x_pair +: 2];
    wire [11:0] padded = tx_pad && tx_length < 12'd60 ? 12'd60 : tx_length;
    assign x_index = x_base + {3'b0, x_fetch[11:2]};
    always @(posedge rmii_clk) begin
        if (x_gap != 0)
            x_gap <= x_gap - 1'b1;
        case (x_state)
            X_IDLE: begin
                rmii_tx_en <= 0;
                rmii_txd <= 0;
                x_base <= 13'(tx_index * BUFFER_WORDS);
                x_length <= tx_length;
                x_total <= padded;
                x_append <= tx_append;
                x_byte <= 0;
                x_pair <= 0;
                x_count <= 0;
                x_crc <= 32'hffffffff;
                if (tx_start_sync[1] != tx_done && x_gap == 0) begin
                    if (padded == 0)
                        tx_done <= tx_start_sync[1];
                    else
                        x_state <= X_PREAMBLE;
                end
            end
            X_PREAMBLE: begin
                rmii_tx_en <= 1;
                rmii_txd <= x_count == 5'd31 ? 2'b11 : 2'b01;
                x_count <= x_count + 1'b1;
                if (x_count == 5'd31)
                    x_state <= X_DATA;
            end
            X_DATA: begin
                rmii_txd <= x_out;
                x_crc <= crc_pair(x_crc, x_out);
                x_pair <= x_pair + 1'b1;
                x_count <= 0;
                if (x_next) begin
                    x_byte <= x_byte + 1'b1;
                    if (x_byte + 1'b1 == x_total) begin
                        if (x_append) begin
                            x_state <= X_CRC;
                        end else begin
                            tx_done <= tx_start_sync[1];
                            x_gap <= 6'd49;
                            x_state <= X_IDLE;
                        end
                    end
                end
            end
            default: begin
                rmii_txd <= ~x_crc[1:0];
                x_crc <= {2'b0, x_crc[31:2]};
                x_count <= x_count + 1'b1;
                if (x_count == 5'd15) begin
                    tx_done <= tx_start_sync[1];
                    x_gap <= 6'd49;
                    x_state <= X_IDLE;
                end
            end
        endcase
        if (rmii_reset) begin
            x_state <= X_IDLE;
            x_gap <= 6'd49;
            tx_done <= 0;
            rmii_tx_en <= 0;
            rmii_txd <= 0;
        end
    end

    // Receive engine. CRS_DV is the carrier on the first pair of a nibble
    // and data valid on the second, so a frame ends at a second pair with
    // CRS_DV low. The words of a frame are written as their fourth byte
    // arrives, and the last word at the end of the frame.
    localparam [2:0] V_SKIP = 0, V_IDLE = 1, V_PREAMBLE = 2, V_DATA = 3, V_AWAIT = 4;
    reg [2:0] v_state = V_SKIP;
    reg crs, crs_q, symbol_error;
    reg [1:0] rxd, v_pair;
    reg [7:0] v_shift;
    reg [11:0] v_count;
    reg [31:0] v_crc, v_word, v_store_word;
    reg [12:0] v_base, v_store_index;
    reg v_use, v_good, v_station, v_broadcast, v_multicast, v_long, v_invalid, v_store;
    assign v_write = v_store;
    assign v_write_index = v_store_index;
    assign v_write_word = v_store_word;
    wire [7:0] v_byte = {rxd, v_shift[7:2]};
    wire [31:0] v_crc_next = crc_pair(v_crc, rxd);
    wire v_done = v_state == V_DATA && v_pair == 2'd3 && crs;
    wire v_end = v_state == V_DATA && v_pair[0] && !crs;
    wire [7:0] station_byte = station[8*(5 - v_count[2:0]) +: 8];
    wire station_next = v_station && v_byte == station_byte;
    wire broadcast_next = v_broadcast && v_byte == 8'hff;
    wire [5:0] hash_bit = {v_crc_next[0], v_crc_next[1], v_crc_next[2], v_crc_next[3], v_crc_next[4],
                           v_crc_next[5]};
    wire v_pass = promiscuous || station_next || (broadcast_next && !reject_broadcast) ||
                  (v_multicast && !broadcast_next && hash[hash_bit]);
    wire v_room = v_count < 12'd1536;
    always @(posedge rmii_clk) begin
        crs <= rmii_crs_dv;
        crs_q <= crs;
        rxd <= rmii_rxd;
        symbol_error <= rmii_rx_er;
        v_store <= 0;
        case (v_state)
            V_IDLE:
                if (crs && rxd == 2'b01)
                    v_state <= V_PREAMBLE;
            V_PREAMBLE: begin
                v_pair <= 0;
                v_count <= 0;
                v_crc <= 32'hffffffff;
                v_use <= rx_armed_sync[1];
                v_base <= 13'(rx_slot * BUFFER_WORDS);
                v_station <= 1;
                v_broadcast <= 1;
                v_long <= 0;
                v_invalid <= 0;
                v_good <= 0;
                if (!crs)
                    v_state <= V_IDLE;
                else if (rxd == 2'b11)
                    v_state <= V_DATA;
                else if (rxd != 2'b01)
                    v_state <= V_SKIP;
            end
            V_DATA: begin
                v_pair <= v_pair + 1'b1;
                v_shift <= v_byte;
                v_crc <= v_crc_next;
                if (symbol_error)
                    v_invalid <= 1;
                if (v_done) begin
                    v_word[8*v_count[1:0] +: 8] <= v_byte;
                    v_good <= v_crc_next == 32'hdebb20e3;
                    if (v_count != 12'hfff)
                        v_count <= v_count + 1'b1;
                    if (!v_room)
                        v_long <= 1;
                    if (v_count[1:0] == 2'd3 && v_use && v_room) begin
                        v_store <= 1;
                        v_store_index <= v_base + {4'b0, v_count[10:2]};
                        v_store_word <= {v_byte, v_word[23:0]};
                    end
                    if (v_count < 12'd6) begin
                        v_station <= station_next;
                        v_broadcast <= broadcast_next;
                        if (v_count == 0)
                            v_multicast <= v_byte[0];
                        if (v_count == 12'd5 && !v_pass)
                            v_state <= V_SKIP;
                    end
                end
                if (v_end) begin
                    v_state <= V_IDLE;
                    if (v_count >= 12'd64) begin
                        if (!v_use) begin
                            rx_missed <= !rx_missed;
                        end else begin
                            if (v_count[1:0] != 0 && v_room) begin
                                v_store <= 1;
                                v_store_index <= v_base + {4'b0, v_count[10:2]};
                                v_store_word <= v_word;
                            end
                            rx_length <= v_count;
                            rx_status <= {v_invalid, v_pair == 2'd3, v_long, !v_good};
                            rx_done <= !rx_done;
                            v_state <= V_AWAIT;
                        end
                    end
                end
            end
            V_AWAIT:
                if (rx_ack_sync[1] == rx_done)
                    v_state <= V_SKIP;
            default:
                if (!crs && !crs_q)
                    v_state <= V_IDLE;
        endcase
        if (rmii_reset) begin
            v_state <= V_SKIP;
            v_store <= 0;
            rx_done <= 0;
            rx_missed <= 0;
        end
    end
endmodule

// One buffer bank: 512 words with a write port in byte lanes and a
// registered read port on another clock. The write port never reads, so
// on the GW2A it has to map to a semi-dual-port block RAM: a dual-port
// block whose write port also reads corrupts the word that it read last.
module wikireader_ethernet_ram (
    input  wire        write_clk,
    input  wire [3:0]  lanes,
    input  wire [8:0]  write_index,
    input  wire [31:0] write_word,
    input  wire        read_clk,
    input  wire [8:0]  read_index,
    output reg  [31:0] read_word
);
    reg [31:0] store [0:511];
    genvar lane;
    generate for (lane = 0; lane < 4; lane = lane + 1) begin : byte_lane
        always @(posedge write_clk)
            if (lanes[lane])
                store[write_index][8*lane +: 8] <= write_word[8*lane +: 8];
    end endgenerate
    always @(posedge read_clk)
        read_word <= store[read_index];
endmodule
