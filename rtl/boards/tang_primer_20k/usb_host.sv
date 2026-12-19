// USB host for one boot-protocol mouse on a ULPI PHY (ULPI 1.1, USB 2.0 full
// and low speed). The link and the host run on the 60 MHz PHY clock.

// ULPI link: register writes and reads, transmit of one packet with up to 15
// bytes after the PID, and receive. A command that the PHY interrupts by
// taking the bus before accepting it is sent again.
module usb_ulpi_link (
    input  wire       clk,
    input  wire       reset,
    input  wire       dir,
    input  wire       nxt,
    input  wire [7:0] data_in,
    output reg  [7:0] data_out,
    output reg        stp,
    output wire       busy,
    input  wire       reg_start,
    input  wire       reg_read,
    input  wire [5:0] reg_addr,
    input  wire [7:0] reg_wdata,
    output reg        reg_done,
    output reg  [7:0] reg_rdata,
    input  wire       tx_start,
    input  wire [3:0] tx_pid,
    input  wire [3:0] tx_len,
    output reg  [3:0] tx_index,
    input  wire [7:0] tx_byte,
    output reg        tx_done,
    output reg        tx_abort,
    output reg        rx_active,
    output reg        rx_valid,
    output reg  [7:0] rx_data,
    output reg        rx_error,
    output reg  [1:0] linestate,
    output reg        rx_cmd
);
    localparam [2:0] IDLE = 3'd0, REG_CMD = 3'd1, REG_DATA = 3'd2, REG_READ = 3'd3, TX = 3'd4;
    reg [2:0] state;
    reg dir_q, pend_reg, pend_tx, is_read, accepted;
    reg [5:0] addr;
    reg [7:0] wdata;
    reg [3:0] pid, len;
    wire turnaround = dir != dir_q;
    assign busy = pend_reg || pend_tx;

    always @(posedge clk) begin
        dir_q <= dir;
        stp <= 0;
        reg_done <= 0;
        tx_done <= 0;
        tx_abort <= 0;
        rx_valid <= 0;
        rx_cmd <= 0;
        if (reg_start) begin
            pend_reg <= 1;
            is_read <= reg_read;
            addr <= reg_addr;
            wdata <= reg_wdata;
        end
        if (tx_start) begin
            pend_tx <= 1;
            pid <= tx_pid;
            len <= tx_len;
        end
        if (turnaround && dir) begin
            // The PHY takes the bus. A receive starts when nxt is high.
            data_out <= 8'h00;
            if (nxt) begin
                rx_active <= 1;
                rx_error <= 0;
            end
            if (state == TX && accepted) begin
                tx_abort <= 1;
                pend_tx <= 0;
                state <= IDLE;
            end else if (state != REG_READ || nxt) begin
                state <= IDLE;
            end
        end else if (turnaround) begin
            rx_active <= 0;
        end else if (dir) begin
            if (state == REG_READ) begin
                reg_rdata <= data_in;
                reg_done <= 1;
                pend_reg <= 0;
                state <= IDLE;
            end else if (nxt) begin
                rx_valid <= 1;
                rx_data <= data_in;
            end else begin
                // RX CMD: line state and receive events.
                linestate <= data_in[1:0];
                rx_cmd <= 1;
                case (data_in[5:4])
                    2'b00: rx_active <= 0;
                    2'b01: rx_active <= 1;
                    2'b11: begin
                        rx_active <= 1;
                        rx_error <= 1;
                    end
                    default: ;
                endcase
            end
        end else begin
            case (state)
                IDLE:
                    if (pend_reg) begin
                        data_out <= {1'b1, is_read, addr};
                        state <= REG_CMD;
                    end else if (pend_tx) begin
                        data_out <= {4'b0100, pid};
                        accepted <= 0;
                        tx_index <= 0;
                        state <= TX;
                    end else begin
                        data_out <= 8'h00;
                    end
                REG_CMD:
                    if (nxt) begin
                        data_out <= is_read ? 8'h00 : wdata;
                        state <= is_read ? REG_READ : REG_DATA;
                    end
                REG_DATA:
                    if (nxt) begin
                        data_out <= 8'h00;
                        stp <= 1;
                        reg_done <= 1;
                        pend_reg <= 0;
                        state <= IDLE;
                    end
                TX:
                    if (nxt) begin
                        accepted <= 1;
                        if (tx_index == len) begin
                            data_out <= 8'h00;
                            stp <= 1;
                            tx_done <= 1;
                            pend_tx <= 0;
                            state <= IDLE;
                        end else begin
                            data_out <= tx_byte;
                            tx_index <= tx_index + 4'd1;
                        end
                    end
                default: ;
            endcase
        end
        if (reset) begin
            state <= IDLE;
            pend_reg <= 0;
            pend_tx <= 0;
            rx_active <= 0;
            rx_error <= 0;
            linestate <= 2'b00;
            data_out <= 8'h00;
        end
    end
endmodule

// The host. After attach it resets the bus, reads the first 8 bytes of the
// device descriptor for the control endpoint packet size, sets address 1,
// reads up to 255 bytes of the configuration descriptor to find the first
// boot mouse interface (class 3, subclass 1, protocol 2) and its interrupt IN
// endpoint, selects the configuration, sets the boot protocol and an idle
// rate of zero, and then polls the endpoint once a frame. Each report gives
// the buttons and the X and Y movement. Errors restart from the attach wait.
module usb_mouse_host #(
    parameter integer FRAME_CLOCKS = 60000,
    // The reset and attach waits count frames, and are divided by this.
    parameter integer WAIT_DIVIDE = 1
) (
    input  wire        clk,
    input  wire        reset,
    output reg         reg_start,
    output reg         reg_read,
    output reg  [5:0]  reg_addr,
    output reg  [7:0]  reg_wdata,
    input  wire        reg_done,
    input  wire [7:0]  reg_rdata,
    input  wire        link_busy,
    output reg         tx_start,
    output reg  [3:0]  tx_pid,
    output reg  [3:0]  tx_len,
    input  wire [3:0]  tx_index,
    output reg  [7:0]  tx_byte,
    input  wire        tx_done,
    input  wire        tx_abort,
    input  wire        rx_active,
    input  wire        rx_valid,
    input  wire [7:0]  rx_data,
    input  wire        rx_error,
    input  wire [1:0]  linestate,
    input  wire        rx_cmd,
    output reg         report,
    output reg  [2:0]  buttons,
    output reg  [7:0]  dx,
    output reg  [7:0]  dy,
    output reg  [3:0]  stage,
    output reg         low_speed,
    output reg  [31:0] phy_id,
    output reg  [3:0]  last_result,
    output reg  [7:0]  failures,
    output reg  [3:0]  mouse_ep,
    output reg  [7:0]  max_packet
);
    // ------------------------------------------------------------------
    // CRCs (USB 2.0 section 8.3.5), least significant bit first
    // ------------------------------------------------------------------
    function automatic [4:0] crc5(input [10:0] d);
        reg [4:0] c;
        integer i;
        begin
            c = 5'h1f;
            for (i = 0; i < 11; i = i + 1)
                c = (c[0] ^ d[i]) ? (c >> 1) ^ 5'h14 : c >> 1;
            crc5 = ~c;
        end
    endfunction
    function automatic [15:0] crc16_byte(input [15:0] crc, input [7:0] d);
        reg [15:0] c;
        integer i;
        begin
            c = crc;
            for (i = 0; i < 8; i = i + 1)
                c = (c[0] ^ d[i]) ? (c >> 1) ^ 16'ha001 : c >> 1;
            crc16_byte = c;
        end
    endfunction

    // Sequence stages.
    localparam [3:0] S_PHY_RESET = 4'd0, S_ID = 4'd1, S_HOST = 4'd2, S_ATTACH = 4'd3,
                     S_BUS_RESET = 4'd4, S_RECOVER = 4'd5, S_CONTROL = 4'd6, S_POLL = 4'd7,
                     S_FAIL = 4'd8;

    localparam [3:0] PID_OUT = 4'h1, PID_ACK = 4'h2, PID_DATA0 = 4'h3, PID_SOF = 4'h5,
                     PID_IN = 4'h9, PID_NAK = 4'ha, PID_DATA1 = 4'hb, PID_SETUP = 4'hd,
                     PID_STALL = 4'he;

    // ------------------------------------------------------------------
    // Frames, bus timing and line state
    // ------------------------------------------------------------------
    reg [16:0] frame_clock;
    reg [10:0] frame_number;
    reg frames_on, sof_pending, frame_tick;
    reg [1:0] last_line;
    reg bus_busy;
    reg [13:0] busy_clocks;
    reg [11:0] since_j;
    // Frame ticks with SE0 on the line, up to 2.
    reg [1:0] se0_frames;
    wire [1:0] j_state = low_speed ? 2'b10 : 2'b01;
    wire j_event = rx_cmd && linestate == j_state && last_line == 2'b00;
    // Clocks from the end of a packet (SE0 to J) to the next packet sent,
    // and to the response timeout (ULPI 1.1 table 10).
    wire [11:0] gap = low_speed ? 12'd100 : 12'd10;
    wire [11:0] timeout = low_speed ? 12'd1500 : 12'd160;
    // Clocks from the end of a received packet to the ACK when the line
    // state report of the end of packet is missing.
    wire [11:0] ack_delay = low_speed ? 12'd100 : 12'd6;
    wire slot_free = !bus_busy && since_j >= gap && !rx_active && !link_busy;

    always @(posedge clk) begin
        frame_tick <= 0;
        if (frame_clock == 17'(FRAME_CLOCKS - 1)) begin
            frame_clock <= 0;
            frame_number <= frame_number + 11'd1;
            frame_tick <= 1;
        end else begin
            frame_clock <= frame_clock + 17'd1;
        end
        if (rx_cmd)
            last_line <= linestate;
        if (j_event)
            since_j <= 0;
        else if (since_j != 12'hfff)
            since_j <= since_j + 12'd1;
        if (linestate != 2'b00 || stage == S_BUS_RESET)
            se0_frames <= 0;
        else if (frame_tick && !se0_frames[1])
            se0_frames <= se0_frames + 2'd1;
        if (reset) begin
            frame_clock <= 0;
            frame_number <= 0;
        end
    end

    // ------------------------------------------------------------------
    // Transactions
    // ------------------------------------------------------------------
    localparam [1:0] K_SETUP = 2'd0, K_IN = 2'd1, K_OUT = 2'd2;
    localparam [3:0] R_ACK = 4'd0, R_DATA = 4'd1, R_NAK = 4'd2, R_STALL = 4'd3,
                     R_TIMEOUT = 4'd4, R_ERROR = 4'd5, R_REPEAT = 4'd6;
    localparam [3:0] E_IDLE = 4'd0, E_PREP = 4'd1, E_SLOT = 4'd2, E_SOF = 4'd3, E_TOKEN = 4'd4,
                     E_DATA_SLOT = 4'd5, E_DATA = 4'd6, E_RESPONSE = 4'd7, E_RECEIVE = 4'd8,
                     E_ACK_SLOT = 4'd9, E_ACK = 4'd10;
    reg [3:0] engine, sof_return;
    reg xact_go, xact_pending, xact_done;
    reg [1:0] xact_kind;
    reg [6:0] xact_addr;
    reg [3:0] xact_ep;
    reg xact_toggle;
    reg [3:0] xact_result;
    reg [63:0] setup;
    // One CRC register: the setup data CRC from E_PREP until the data
    // packet is sent, then the CRC of the packet received.
    reg [15:0] crc;
    reg [3:0] prep_index;
    reg [11:0] wait_clocks;
    reg [6:0] rx_count;
    reg [7:0] rx_pid;
    reg j_after_rx;
    reg [7:0] buffer [0:63];
    // Bytes 0 to 2 and 7 of the last packet received, also in the buffer,
    // kept in registers so that the parser has the only buffer read port.
    reg [23:0] first_bytes;
    reg [7:0] byte7;
    reg [6:0] packet_length;
    wire crc_rx = engine == E_RECEIVE;
    wire [15:0] crc_next = crc16_byte(crc, crc_rx ? rx_data : setup[{prep_index[2:0], 3'b0} +: 8]);
    wire [10:0] token_bits = engine == E_SOF ? frame_number : {xact_ep, xact_addr};

    always @(*) begin
        tx_byte = 8'h00;
        if (engine == E_SOF || engine == E_TOKEN)
            tx_byte = tx_index == 0 ? token_bits[7:0] : {crc5(token_bits), token_bits[10:8]};
        else if (xact_kind == K_SETUP)
            tx_byte = tx_index[3] ? (tx_index[0] ? ~crc[15:8] : ~crc[7:0]) : setup[{tx_index[2:0], 3'b0} +: 8];
    end

    always @(posedge clk) begin
        tx_start <= 0;
        xact_done <= 0;
        // The line is busy from a packet sent to the SE0 to J report that
        // ends it, or for at most 16 packet bytes.
        if (tx_start) begin
            bus_busy <= 1;
            busy_clocks <= 0;
        end else if (j_event || busy_clocks == (low_speed ? 14'd16000 : 14'd2000)) begin
            bus_busy <= 0;
        end else begin
            busy_clocks <= busy_clocks + 14'd1;
        end
        if (xact_go)
            xact_pending <= 1;
        if (frame_tick && frames_on && !low_speed)
            sof_pending <= 1;
        if (rx_valid) begin
            if (rx_count == 0)
                rx_pid <= rx_data;
            else if (rx_count <= 7'd64)
                buffer[rx_count[5:0] - 6'd1] <= rx_data;
            if (rx_count >= 7'd1 && rx_count <= 7'd3)
                first_bytes <= {rx_data, first_bytes[23:8]};
            if (rx_count == 7'd8)
                byte7 <= rx_data;
            if (rx_count != 0 && crc_rx)
                crc <= crc_next;
            if (rx_count != 7'd127)
                rx_count <= rx_count + 7'd1;
        end
        if (j_event)
            j_after_rx <= 1;
        case (engine)
            E_IDLE:
                if (xact_pending) begin
                    xact_pending <= 0;
                    crc <= 16'hffff;
                    prep_index <= 0;
                    engine <= xact_kind == K_SETUP ? E_PREP : E_SLOT;
                end else if (sof_pending && slot_free && !tx_start && !xact_go) begin
                    sof_pending <= 0;
                    tx_start <= 1;
                    tx_pid <= PID_SOF;
                    tx_len <= 4'd2;
                    sof_return <= E_IDLE;
                    engine <= E_SOF;
                end
            E_PREP: begin
                crc <= crc_next;
                prep_index <= prep_index + 4'd1;
                if (prep_index == 4'd7)
                    engine <= E_SLOT;
            end
            E_SLOT:
                // A transaction starts early enough in the frame to end in it.
                if (slot_free && !tx_start) begin
                    if (sof_pending) begin
                        sof_pending <= 0;
                        tx_start <= 1;
                        tx_pid <= PID_SOF;
                        tx_len <= 4'd2;
                        sof_return <= E_SLOT;
                        engine <= E_SOF;
                    end else if (frame_clock < 17'(FRAME_CLOCKS * 4 / 5)) begin
                        tx_start <= 1;
                        tx_pid <= xact_kind == K_SETUP ? PID_SETUP : xact_kind == K_IN ? PID_IN : PID_OUT;
                        tx_len <= 4'd2;
                        engine <= E_TOKEN;
                    end
                end
            E_SOF:
                if (tx_done || tx_abort)
                    engine <= sof_return;
            E_TOKEN:
                if (tx_abort) begin
                    xact_result <= R_ERROR;
                    xact_done <= 1;
                    engine <= E_IDLE;
                end else if (tx_done) begin
                    engine <= xact_kind == K_IN ? E_RESPONSE : E_DATA_SLOT;
                    wait_clocks <= 0;
                    rx_count <= 0;
                end
            E_DATA_SLOT:
                if (slot_free && !tx_start) begin
                    tx_start <= 1;
                    tx_pid <= xact_toggle ? PID_DATA1 : PID_DATA0;
                    tx_len <= xact_kind == K_SETUP ? 4'd10 : 4'd2;
                    engine <= E_DATA;
                end
            E_DATA:
                if (tx_abort) begin
                    xact_result <= R_ERROR;
                    xact_done <= 1;
                    engine <= E_IDLE;
                end else if (tx_done) begin
                    engine <= E_RESPONSE;
                    wait_clocks <= 0;
                    rx_count <= 0;
                end
            E_RESPONSE:
                // The timeout runs from the end of the packet sent.
                if (rx_active) begin
                    crc <= 16'hffff;
                    j_after_rx <= 0;
                    engine <= E_RECEIVE;
                end else if (!bus_busy) begin
                    wait_clocks <= wait_clocks + 12'd1;
                    if (wait_clocks == timeout) begin
                        xact_result <= R_TIMEOUT;
                        xact_done <= 1;
                        engine <= E_IDLE;
                    end
                end
            E_RECEIVE:
                if (!rx_active) begin
                    packet_length <= rx_count - 7'd3;
                    if (rx_error || rx_count == 0 || rx_pid[3:0] != ~rx_pid[7:4]) begin
                        xact_result <= R_ERROR;
                        xact_done <= 1;
                        engine <= E_IDLE;
                    end else if (rx_count == 1) begin
                        xact_result <= rx_pid[3:0] == PID_ACK ? R_ACK :
                                       rx_pid[3:0] == PID_NAK ? R_NAK :
                                       rx_pid[3:0] == PID_STALL ? R_STALL : R_ERROR;
                        xact_done <= 1;
                        engine <= E_IDLE;
                    end else if (xact_kind == K_IN && rx_count >= 7'd3 && rx_count <= 7'd67 &&
                                 crc == 16'hb001 &&
                                 (rx_pid[3:0] == PID_DATA0 || rx_pid[3:0] == PID_DATA1)) begin
                        // A good data packet is acknowledged. One with the
                        // other toggle repeats a packet whose ACK was lost.
                        xact_result <= (rx_pid[3:0] == PID_DATA1) == xact_toggle ? R_DATA : R_REPEAT;
                        wait_clocks <= 0;
                        engine <= E_ACK_SLOT;
                    end else begin
                        xact_result <= R_ERROR;
                        xact_done <= 1;
                        engine <= E_IDLE;
                    end
                end
            E_ACK_SLOT: begin
                wait_clocks <= wait_clocks + 12'd1;
                if (((j_after_rx && since_j >= gap) || wait_clocks == ack_delay) && !link_busy && !tx_start) begin
                    tx_start <= 1;
                    tx_pid <= PID_ACK;
                    tx_len <= 4'd0;
                    engine <= E_ACK;
                end
            end
            E_ACK:
                if (tx_done || tx_abort) begin
                    xact_done <= 1;
                    engine <= E_IDLE;
                end
            default:
                engine <= E_IDLE;
        endcase
        if (reset) begin
            engine <= E_IDLE;
            sof_pending <= 0;
            bus_busy <= 0;
            xact_pending <= 0;
        end
    end

    // ------------------------------------------------------------------
    // Configuration descriptor parser, one byte a clock from the buffer
    // ------------------------------------------------------------------
    reg parse_go, parse_reset, parsing;
    reg [5:0] parse_index;
    reg [7:0] desc_length, desc_type, desc_offset;
    reg [7:0] interface_number, interface_alt, interface_class, interface_subclass, endpoint_address;
    reg interface_mouse, mouse_found, parse_stopped;
    reg [7:0] config_value, mouse_interface;
    wire [7:0] parse_byte = buffer[parse_index];

    always @(posedge clk) begin
        if (parse_reset) begin
            parsing <= 0;
            desc_offset <= 0;
            parse_stopped <= 0;
            interface_mouse <= 0;
            mouse_found <= 0;
            config_value <= 8'd1;
            mouse_interface <= 0;
            mouse_ep <= 0;
        end else if (parse_go) begin
            parsing <= packet_length != 0;
            parse_index <= 0;
        end else if (parsing) begin
            parse_index <= parse_index + 6'd1;
            if (parse_index + 7'd1 == {1'b0, packet_length[5:0]} || parse_index == 6'd63)
                parsing <= 0;
            if (!parse_stopped) begin
                if (desc_offset == 0) begin
                    desc_length <= parse_byte;
                    if (parse_byte < 8'd2)
                        parse_stopped <= 1;
                end
                if (desc_offset == 1)
                    desc_type <= parse_byte;
                if (desc_offset >= 2) begin
                    case (desc_type)
                        8'd2: if (desc_offset == 5) config_value <= parse_byte;
                        8'd4: case (desc_offset)
                            8'd2: interface_number <= parse_byte;
                            8'd3: interface_alt <= parse_byte;
                            8'd5: interface_class <= parse_byte;
                            8'd6: interface_subclass <= parse_byte;
                            8'd7: interface_mouse <= interface_alt == 0 && interface_class == 8'd3 &&
                                                     interface_subclass == 8'd1 && parse_byte == 8'd2;
                            default: ;
                        endcase
                        8'd5: case (desc_offset)
                            8'd2: endpoint_address <= parse_byte;
                            8'd3: if (interface_mouse && !mouse_found && endpoint_address[7] &&
                                      parse_byte[1:0] == 2'b11) begin
                                mouse_found <= 1;
                                mouse_interface <= interface_number;
                                mouse_ep <= endpoint_address[3:0];
                            end
                            default: ;
                        endcase
                        default: ;
                    endcase
                end
                desc_offset <= desc_offset == 0 ? 8'd1 :
                               desc_offset + 8'd1 == desc_length ? 8'd0 : desc_offset + 8'd1;
            end
        end
    end

    // ------------------------------------------------------------------
    // Sequence
    // ------------------------------------------------------------------
    // Control requests, in order.
    localparam [2:0] Q_DEVICE = 3'd0, Q_ADDRESS = 3'd1, Q_CONFIG = 3'd2, Q_SET_CONFIG = 3'd3,
                     Q_PROTOCOL = 3'd4, Q_IDLE = 3'd5;
    localparam [2:0] C_SETUP = 3'd0, C_DATA = 3'd1, C_STATUS = 3'd2, C_PARSE = 3'd3, C_NEXT = 3'd4;
    reg [2:0] step;
    reg [2:0] request, control;
    // Frames left to wait, at least n milliseconds for frames(n).
    reg [8:0] timer;
    function automatic [8:0] frames(input integer ms);
        frames = 9'(ms / WAIT_DIVIDE + 1);
    endfunction
    reg [6:0] device_address;
    reg [8:0] received;
    reg [5:0] retries;
    reg [4:0] poll_errors;
    reg data_toggle, poll_toggle, wait_frame, reg_pending;
    wire request_in = request == Q_DEVICE || request == Q_CONFIG;
    wire [8:0] request_length = request == Q_DEVICE ? 9'd8 : 9'd255;

    // Setup packets, byte 0 in bits 7:0: GET_DESCRIPTOR (device, 8 bytes),
    // SET_ADDRESS 1, GET_DESCRIPTOR (configuration, 255 bytes),
    // SET_CONFIGURATION, SET_PROTOCOL (boot) and SET_IDLE (0).
    always @(*) begin
        case (request)
            Q_DEVICE:     setup = 64'h0008_0000_0100_0680;
            Q_ADDRESS:    setup = 64'h0000_0000_0001_0500;
            Q_CONFIG:     setup = 64'h00ff_0000_0200_0680;
            Q_SET_CONFIG: setup = {32'h0000_0000, 8'h00, config_value, 16'h0900};
            Q_PROTOCOL:   setup = {24'h000000, mouse_interface, 32'h0000_0b21};
            default:      setup = {24'h000000, mouse_interface, 32'h0000_0a21};
        endcase
    end

    // One PHY register access at a time.
    reg reg_go, reg_go_read;
    reg [5:0] reg_go_addr;
    reg [7:0] reg_go_value;
    wire reg_free = !reg_pending && !reg_start && !reg_go;

    always @(posedge clk) begin
        reg_start <= 0;
        reg_go <= 0;
        xact_go <= 0;
        parse_go <= 0;
        parse_reset <= 0;
        report <= 0;
        if (reg_done)
            reg_pending <= 0;
        if (reg_go) begin
            reg_start <= 1;
            reg_read <= reg_go_read;
            reg_addr <= reg_go_addr;
            reg_wdata <= reg_go_value;
            reg_pending <= 1;
        end
        if (timer != 0 && frame_tick)
            timer <= timer - 9'd1;
        if (xact_done)
            last_result <= xact_result;
        case (stage)
            S_PHY_RESET:
                // Reset the PHY, then wait 2 ms.
                if (step == 0) begin
                    reg_go <= 1;
                    reg_go_read <= 0;
                    reg_go_addr <= 6'h04;
                    reg_go_value <= 8'h60;
                    step <= 1;
                end else if (step == 1 && reg_free) begin
                    timer <= frames(2);
                    step <= 2;
                end else if (step == 2 && timer == 0) begin
                    stage <= S_ID;
                    step <= 0;
                end
            S_ID:
                // Vendor and product ID, registers 0 to 3.
                if (reg_free) begin
                    if (step != 0)
                        phy_id <= {reg_rdata, phy_id[31:8]};
                    if (step == 4) begin
                        stage <= S_HOST;
                        step <= 0;
                    end else begin
                        reg_go <= 1;
                        reg_go_read <= 1;
                        reg_go_addr <= {4'b0, step[1:0]};
                        reg_go_value <= 8'h00;
                        step <= step + 3'd1;
                    end
                end
            S_HOST:
                // VBUS on and both pull-downs (OTG control), then the full
                // speed host settings (function control).
                if (reg_free) begin
                    if (step == 0) begin
                        reg_go <= 1;
                        reg_go_read <= 0;
                        reg_go_addr <= 6'h0a;
                        reg_go_value <= 8'h66;
                        step <= 1;
                    end else if (step == 1) begin
                        reg_go <= 1;
                        reg_go_read <= 0;
                        reg_go_addr <= 6'h04;
                        reg_go_value <= 8'h45;
                        step <= 2;
                    end else begin
                        frames_on <= 0;
                        low_speed <= 0;
                        timer <= frames(100);
                        stage <= S_ATTACH;
                        step <= 0;
                    end
                end
            S_ATTACH:
                // A device pulls D+ (full speed) or D- (low speed) high.
                // The line must stay that way for 100 ms.
                if (linestate == 2'b00 || linestate == 2'b11) begin
                    timer <= frames(100);
                end else if (timer == 0) begin
                    low_speed <= linestate == 2'b10;
                    stage <= S_BUS_RESET;
                    step <= 0;
                end
            S_BUS_RESET:
                // Drive SE0 for 50 ms through the high speed terminations.
                if (step == 0) begin
                    reg_go <= 1;
                    reg_go_read <= 0;
                    reg_go_addr <= 6'h04;
                    reg_go_value <= 8'h50;
                    step <= 1;
                end else if (step == 1 && reg_free) begin
                    timer <= frames(50);
                    step <= 2;
                end else if (step == 2 && timer == 0) begin
                    reg_go <= 1;
                    reg_go_read <= 0;
                    reg_go_addr <= 6'h04;
                    reg_go_value <= low_speed ? 8'h46 : 8'h45;
                    step <= 3;
                end else if (step == 3 && reg_free) begin
                    frames_on <= 1;
                    timer <= frames(10);
                    device_address <= 0;
                    max_packet <= 8'd8;
                    stage <= S_RECOVER;
                end
            S_RECOVER:
                if (timer == 0) begin
                    request <= Q_DEVICE;
                    control <= C_SETUP;
                    retries <= 0;
                    parse_reset <= 1;
                    stage <= S_CONTROL;
                    step <= 0;
                end
            S_CONTROL:
                // One control transfer: setup, optional data in, status.
                if (step == 0) begin
                    if (control == C_PARSE) begin
                        if (!parse_go && !parsing)
                            control <= received >= request_length || packet_length < max_packet ? C_STATUS : C_DATA;
                    end else if (control == C_NEXT) begin
                        if (timer == 0) begin
                            retries <= 0;
                            control <= C_SETUP;
                            case (request)
                                Q_DEVICE: begin
                                    request <= Q_ADDRESS;
                                end
                                Q_ADDRESS: begin
                                    device_address <= 7'd1;
                                    request <= Q_CONFIG;
                                end
                                Q_CONFIG:
                                    if (mouse_found) begin
                                        request <= Q_SET_CONFIG;
                                    end else begin
                                        stage <= S_FAIL;
                                    end
                                Q_SET_CONFIG: request <= Q_PROTOCOL;
                                Q_PROTOCOL: request <= Q_IDLE;
                                default: begin
                                    poll_toggle <= 0;
                                    poll_errors <= 0;
                                    stage <= S_POLL;
                                end
                            endcase
                        end
                    end else if (!wait_frame || frame_tick) begin
                        wait_frame <= 0;
                        xact_addr <= device_address;
                        xact_ep <= 4'd0;
                        case (control)
                            C_SETUP: begin
                                xact_kind <= K_SETUP;
                                xact_toggle <= 0;
                            end
                            C_DATA: begin
                                xact_kind <= K_IN;
                                xact_toggle <= data_toggle;
                            end
                            default: begin
                                xact_kind <= request_in ? K_OUT : K_IN;
                                xact_toggle <= 1;
                            end
                        endcase
                        xact_go <= 1;
                        step <= 1;
                    end
                end else if (xact_done) begin
                    step <= 0;
                    if (xact_result == R_STALL) begin
                        // Devices without SET_IDLE or SET_PROTOCOL stall them.
                        if (request == Q_PROTOCOL || request == Q_IDLE)
                            control <= C_NEXT;
                        else
                            stage <= S_FAIL;
                    end else if (xact_result == R_NAK || xact_result == R_TIMEOUT ||
                                 xact_result == R_ERROR || xact_result == R_REPEAT) begin
                        wait_frame <= xact_result != R_REPEAT;
                        retries <= retries + 6'd1;
                        if (retries == 6'd63)
                            stage <= S_FAIL;
                    end else begin
                        retries <= 0;
                        case (control)
                            C_SETUP: begin
                                received <= 0;
                                data_toggle <= 1;
                                control <= request_in ? C_DATA : C_STATUS;
                            end
                            C_DATA: begin
                                data_toggle <= !data_toggle;
                                received <= received + {2'b0, packet_length};
                                if (request == Q_DEVICE && received == 0)
                                    max_packet <= byte7;
                                if (request == Q_CONFIG)
                                    parse_go <= 1;
                                control <= C_PARSE;
                            end
                            default: begin
                                // SET_ADDRESS takes effect after the status
                                // stage. Allow 2 ms before the next request.
                                timer <= frames(2);
                                control <= C_NEXT;
                            end
                        endcase
                    end
                end
            S_POLL:
                if (step == 0) begin
                    if (frame_tick) begin
                        xact_kind <= K_IN;
                        xact_addr <= device_address;
                        xact_ep <= mouse_ep;
                        xact_toggle <= poll_toggle;
                        xact_go <= 1;
                        step <= 1;
                    end
                end else if (xact_done) begin
                    step <= 0;
                    if (xact_result == R_DATA) begin
                        poll_toggle <= !poll_toggle;
                        poll_errors <= 0;
                        if (packet_length >= 7'd3) begin
                            buttons <= first_bytes[2:0];
                            dx <= first_bytes[15:8];
                            dy <= first_bytes[23:16];
                            report <= 1;
                        end
                    end else if (xact_result == R_STALL) begin
                        stage <= S_FAIL;
                    end else if (xact_result == R_TIMEOUT || xact_result == R_ERROR) begin
                        poll_errors <= poll_errors + 5'd1;
                        if (poll_errors == 5'd31)
                            stage <= S_FAIL;
                    end
                end
            S_FAIL:
                // Wait 500 ms, then wait for a device again.
                if (step == 0) begin
                    failures <= failures + 8'd1;
                    frames_on <= 0;
                    timer <= frames(500);
                    step <= 1;
                end else if (timer == 0 && engine == E_IDLE) begin
                    stage <= S_HOST;
                    step <= 1;
                end
            default:
                stage <= S_PHY_RESET;
        endcase
        // A device that disconnects leaves SE0 on the line.
        if ((stage == S_RECOVER || stage == S_CONTROL || stage == S_POLL) && se0_frames[1]) begin
            stage <= S_FAIL;
            step <= 0;
        end
        if (reset) begin
            stage <= S_PHY_RESET;
            step <= 0;
            reg_pending <= 0;
            frames_on <= 0;
            low_speed <= 0;
            failures <= 0;
            wait_frame <= 0;
            parse_reset <= 1;
            phy_id <= 0;
            last_result <= 0;
            max_packet <= 8'd8;
        end
    end
endmodule

// The link and the host together.
module usb_mouse #(
    parameter integer FRAME_CLOCKS = 60000,
    parameter integer WAIT_DIVIDE = 1
) (
    input  wire        clk,
    input  wire        reset,
    input  wire        ulpi_dir,
    input  wire        ulpi_nxt,
    input  wire [7:0]  ulpi_data_in,
    output wire [7:0]  ulpi_data_out,
    output wire        ulpi_stp,
    output wire        report,
    output wire [2:0]  buttons,
    output wire [7:0]  dx,
    output wire [7:0]  dy,
    output wire [3:0]  stage,
    output wire        low_speed,
    output wire [31:0] phy_id,
    output wire [3:0]  last_result,
    output wire [7:0]  failures,
    output wire [3:0]  mouse_ep,
    output wire [7:0]  max_packet
);
    wire reg_start, reg_read, reg_done, link_busy, tx_start, tx_done, tx_abort;
    wire rx_active, rx_valid, rx_error, rx_cmd;
    wire [5:0] reg_addr;
    wire [7:0] reg_wdata, reg_rdata, tx_byte, rx_data;
    wire [3:0] tx_pid, tx_len, tx_index;
    wire [1:0] linestate;
    usb_ulpi_link link (
        .clk(clk), .reset(reset), .dir(ulpi_dir), .nxt(ulpi_nxt), .data_in(ulpi_data_in),
        .data_out(ulpi_data_out), .stp(ulpi_stp), .busy(link_busy),
        .reg_start(reg_start), .reg_read(reg_read), .reg_addr(reg_addr), .reg_wdata(reg_wdata),
        .reg_done(reg_done), .reg_rdata(reg_rdata),
        .tx_start(tx_start), .tx_pid(tx_pid), .tx_len(tx_len), .tx_index(tx_index), .tx_byte(tx_byte),
        .tx_done(tx_done), .tx_abort(tx_abort),
        .rx_active(rx_active), .rx_valid(rx_valid), .rx_data(rx_data), .rx_error(rx_error),
        .linestate(linestate), .rx_cmd(rx_cmd)
    );
    usb_mouse_host #(.FRAME_CLOCKS(FRAME_CLOCKS), .WAIT_DIVIDE(WAIT_DIVIDE)) host (
        .clk(clk), .reset(reset),
        .reg_start(reg_start), .reg_read(reg_read), .reg_addr(reg_addr), .reg_wdata(reg_wdata),
        .reg_done(reg_done), .reg_rdata(reg_rdata), .link_busy(link_busy),
        .tx_start(tx_start), .tx_pid(tx_pid), .tx_len(tx_len), .tx_index(tx_index), .tx_byte(tx_byte),
        .tx_done(tx_done), .tx_abort(tx_abort),
        .rx_active(rx_active), .rx_valid(rx_valid), .rx_data(rx_data), .rx_error(rx_error),
        .linestate(linestate), .rx_cmd(rx_cmd),
        .report(report), .buttons(buttons), .dx(dx), .dy(dy),
        .stage(stage), .low_speed(low_speed), .phy_id(phy_id), .last_result(last_result),
        .failures(failures), .mouse_ep(mouse_ep), .max_packet(max_packet)
    );
endmodule
