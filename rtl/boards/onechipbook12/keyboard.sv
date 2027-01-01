// The link to the keyboard controller of the OneChipBook-12, and what comes
// over it: the WikiReader buttons, a pointer that touches the panel, and
// messages for the guest. keyboard-mcu/README.md describes the messages.
//
// The controller drives the clock. An exchange is 64 clocks: a frame from the
// controller, then a frame from here. A frame is 32 bits, most significant
// bit first:
//
//   bit 31      sequence bit of the message
//   bit 30      sequence bit of the last message accepted from the other side
//   bits 29:24  message type, 0 without a message
//   bits 23:8   data bytes 0 and 1
//   bits 7:0    CRC-8 of the other 24 bits, polynomial 0x07, initially 0xff
//
// Both sides change the data line around a falling clock edge: the controller
// before it, this module after it. A clock line that is idle for 95 us starts
// a new exchange. A frame with a wrong CRC isn't answered.
//
// A message is sent again in each exchange until the sequence bit of the
// answer shows that it was accepted. A message that can't be accepted yet
// isn't confirmed. The guest has one slot each way; the queues are in the
// controller.
//
// Types from the controller:
//   32 to 63    the state of the input: bit 4 shows the pointer, bit 3 is the
//               touch and bits 2:0 are the buttons; x and y in the data bytes
//   31          starts the sequence bits; accepted at all times
//   others      for the guest
// After a reset this module answers with type 31 until the controller sends
// that type.
//
// Each state received while the panel is touched, and the one that ends the
// touch, goes to the guest as a 9600-baud report of the CTP
// (wikireader_ctp.sv). The next state is accepted after the report.
//
// Registers of the guest:
//   word 0, read    bit 31 set with a message, bits 21:16 the type, bits 15:8
//                   data byte 1, bits 7:0 data byte 0; the read removes it
//   word 0, write   a message for the controller in the same layout; ignored
//                   while the last one waits
//   word 1          bit 0 enables the request for a received message and bit 1
//                   the request for a free send slot; bits 8 and 9 read these
//                   two conditions
// irq is high for the first clock of a request: the cause of a port
// input interrupt, whose flag a handler clears before it works until neither
// enabled condition is left.
module onechipbook12_keyboard #(
    parameter integer CLOCK_HZ = 42954545
) (
    input  wire        clk, reset,
    input  wire        link_clk, link_data_in,
    output reg         link_data_out, link_data_drive,

    output reg  [2:0]  buttons,
    output wire        touch_rx,
    output reg  [7:0]  pointer_x, pointer_y,
    output reg         pointer_shown,

    input  wire        access, write, word,
    input  wire [31:0] wdata,
    output wire [31:0] rdata,
    output wire        irq
);
    localparam [5:0] SYNC = 6'd31;

    // The clock line, filtered over four samples.
    reg [2:0] clk_sync, data_sync;
    reg [3:0] clk_history;
    reg clk_level;
    wire fall = clk_history == 4'h0 && clk_level;
    wire rise = clk_history == 4'hf && !clk_level;

    // Falling edges in this exchange, and the clocks since the last edge.
    reg [5:0] bit_count;
    localparam integer IDLE_BITS = $clog2(CLOCK_HZ / 10000) - 1;
    reg [IDLE_BITS-1:0] idle;

    reg [23:0] shift;
    reg [7:0] crc;
    reg received, answer, answered;
    wire bit_out = bit_count[4:3] == 2'b11 ? crc[7] : shift[23];
    wire crc_bit = crc[7] ^ (bit_count[5] ? bit_out : data_sync[2]);

    // The sequence bit of the last message accepted, and of the message sent.
    reg rx_seq, tx_seq, unsynced;
    reg rx_full, tx_full, rx_enable, tx_enable, requested;
    reg [21:0] rx_message, tx_message;
    reg touch, report;
    wire reporting, reported_touch;

    wire [5:0] kind = shift[21:16];
    wire is_sync = kind == SYNC;
    wire is_state = kind[5];
    wire good = received && crc == 0;
    wire take = good && !unsynced && !is_sync && kind != 0 && shift[23] != rx_seq &&
                (is_state ? !reporting && !report : !rx_full);

    always @(posedge clk) begin
        clk_sync <= {clk_sync[1:0], link_clk};
        data_sync <= {data_sync[1:0], link_data_in};
        clk_history <= {clk_history[2:0], clk_sync[2]};
        received <= 0;
        answer <= good;
        report <= 0;

        if (fall || rise) begin
            clk_level <= rise;
            idle <= 0;
        end else if (!(&idle)) begin
            idle <= idle + 1'b1;
        end
        if (fall) begin
            bit_count <= bit_count + 1'b1;
            received <= bit_count == 31;
            crc <= {crc[6:0], 1'b0} ^ (crc_bit ? 8'h07 : 8'h00);
            if (bit_count[4:3] != 2'b11)
                shift <= {shift[22:0], data_sync[2]};
            link_data_out <= bit_out;
            link_data_drive <= bit_count[5] && answered;
        end
        // The line is released once the last clock is high again.
        if (!fall && (bit_count == 0 ? rise : &idle)) begin
            bit_count <= 0;
            crc <= 8'hff;
            answered <= 0;
            link_data_drive <= 0;
        end

        // A frame has arrived.
        if (good) begin
            if (is_sync) begin
                unsynced <= 0;
                rx_seq <= shift[23];
                tx_seq <= !shift[22];
            end else if (tx_full && !unsynced && shift[22] == tx_seq) begin
                tx_full <= 0;
                tx_seq <= !tx_seq;
            end
        end
        if (take) begin
            rx_seq <= shift[23];
            if (is_state) begin
                {pointer_shown, touch, buttons} <= shift[20:16];
                pointer_x <= shift[15:8];
                pointer_y <= shift[7:0];
                report <= touch || shift[19];
            end else begin
                rx_full <= 1;
                rx_message <= {kind, shift[7:0], shift[15:8]};
            end
        end
        // The answer, a clock later.
        if (answer) begin
            shift <= {tx_seq, rx_seq, unsynced ? SYNC : tx_full ? tx_message[21:16] : 6'd0,
                      tx_message[7:0], tx_message[15:8]};
            crc <= 8'hff;
            answered <= 1;
        end

        if (access && !word) begin
            if (!write) begin
                rx_full <= rx_full ? 1'b0 : take && !is_state;
            end else if (!tx_full) begin
                tx_full <= 1;
                tx_message <= wdata[21:0];
            end
        end
        if (access && word && write)
            {tx_enable, rx_enable} <= wdata[1:0];
        requested <= request;

        if (reset) begin
            clk_level <= 1;
            bit_count <= 0;
            idle <= 0;
            crc <= 8'hff;
            received <= 0;
            answer <= 0;
            answered <= 0;
            link_data_drive <= 0;
            unsynced <= 1;
            rx_full <= 0;
            tx_full <= 0;
            rx_enable <= 0;
            tx_enable <= 0;
            requested <= 0;
            report <= 0;
            touch <= 0;
            buttons <= 0;
            pointer_shown <= 0;
            pointer_x <= 120;
            pointer_y <= 104;
        end
    end

    wire request = (rx_enable && rx_full) || (tx_enable && !tx_full);
    assign irq = request && !requested;
    assign rdata = word ? {22'b0, !tx_full, rx_full, 6'b0, tx_enable, rx_enable} :
                          {rx_full, 9'b0, rx_message};

    wikireader_ctp_sender #(.CLOCK_HZ(CLOCK_HZ)) ctp (
        .clk(clk), .reset(reset), .start(report), .down(touch), .x(pointer_x), .y(pointer_y),
        .tx(touch_rx), .sending(reporting), .sent_down(), .sent_x(), .sent_y()
    );
endmodule
