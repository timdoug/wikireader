// S1C33E07 master SPI registers at 0x00301700. Transfers are MSB first.
//
// With FAST_LINK, while link_enable is high, a character of whole bytes is
// exchanged a byte at a time over the parallel link instead of shifted on
// SCK: link_strobe carries link_tx out and takes link_rx in on the same
// clock, whenever link_ready is high. The registers, DMA requests and
// inter-character wait are unchanged.
module wikireader_spi #(
    parameter FAST_LINK = 0,
    // 1: SCK runs at twice the rate the control register selects, clk / 2
    // at its fastest.
    parameter FAST_SCK = 0
) (
    input wire clk, reset, clock_enable,
    input wire access, write,
    input wire [2:0] word_addr,
    input wire [31:0] wdata,
    output reg [31:0] rdata,
    output wire dma_tx_request, dma_tx_ready, dma_rx_valid,
    output wire [31:0] dma_rx_data,
    input wire dma_tx_valid, dma_rx_ready,
    input wire [31:0] dma_tx_data,
    output wire sck, mosi,
    input wire miso,
    input wire link_enable, link_ready,
    input wire [7:0] link_rx,
    output reg link_strobe,
    output wire [7:0] link_tx
);
    reg [14:0] ctl, rx_mask;
    reg [15:0] wait_clocks;
    reg [4:0] interrupt_enable;
    reg [31:0] queued_data, tx_shift, rx_shift, rx_data;
    reg queued, rx_full, rx_overflow, shifting, trailing;
    reg [4:0] last_bit, bit_index;
    reg [7:0] half_period, half_count;
    reg [17:0] wait_halves;
    reg fast;
    reg [2:0] bytes_left;
    assign link_tx = tx_shift[31:24];
    // A character uses the link when its length is a whole number of bytes.
    wire use_link = FAST_LINK && link_enable && ctl[12:10] == 3'b111;

    wire enabled = clock_enable && ctl[1:0] == 2'b11;
    wire cpu_tx_write = access && write && word_addr == 1;
    wire cpu_rx_read = access && !write && word_addr == 0;
    wire launch = enabled && !shifting && queued && wait_halves == 0;
    assign dma_tx_request = launch;
    assign dma_tx_ready = enabled && !cpu_tx_write && (!queued || launch);
    assign dma_rx_valid = enabled && !cpu_rx_read && rx_full;
    assign dma_rx_data = rx_data;
    wire tx_write = cpu_tx_write || (dma_tx_valid && dma_tx_ready);
    wire rx_read = cpu_rx_read || (dma_rx_valid && dma_rx_ready);
    wire [31:0] sample = {rx_shift[30:0], miso};
    wire [31:0] valid_rx = !rx_mask[1] ? 32'hffffffff :
                           32'hffffffff >> (5'd31 - rx_mask[14:10]);

    assign sck = ctl[8] ^ (shifting && trailing);
    // Serial-only builds shift the unaligned word past a fixed tap for
    // the whole character. The parallel link needs the top byte aligned.
    assign mosi = shifting ? (FAST_LINK ? tx_shift[31] : tx_shift[last_bit]) : 1'b1;
    always @* begin
        rdata = 0;
        if (clock_enable) begin
            case (word_addr)
                0: rdata = rx_data;
                2: rdata = {17'b0, ctl};
                4: rdata = {16'b0, wait_clocks};
                5: rdata = {25'b0, shifting || queued, 1'b0, !queued, rx_overflow, rx_full, 2'b0};
                6: rdata = {27'b0, interrupt_enable};
                7: rdata = {17'b0, rx_mask};
                default: rdata = 0;
            endcase
        end
    end

    always @(posedge clk) begin
        if (reset) begin
            ctl <= 0;
            rx_mask <= 0;
            wait_clocks <= 0;
            interrupt_enable <= 0;
            queued <= 0;
            queued_data <= 0;
            tx_shift <= 0;
            rx_shift <= 0;
            rx_data <= 0;
            rx_full <= 0;
            rx_overflow <= 0;
            shifting <= 0;
            trailing <= 0;
            last_bit <= 0;
            bit_index <= 0;
            half_period <= 1;
            half_count <= 1;
            wait_halves <= 0;
            fast <= 0;
            bytes_left <= 0;
            link_strobe <= 0;
        end else if (clock_enable) begin
            link_strobe <= 0;
            if (rx_read) begin
                rx_full <= 0;
                rx_overflow <= 0;
            end
            if (access && write) begin
                case (word_addr)
                    2: ctl <= wdata[14:0] & 15'h7f7f;
                    4: wait_clocks <= wdata[15:0];
                    6: interrupt_enable <= wdata[4:0];
                    7: rx_mask <= wdata[14:0] & 15'h7c02;
                    default: begin end
                endcase
            end

            if (launch) begin
                queued <= 0;
                tx_shift <= FAST_LINK ? queued_data << (5'd31 - ctl[14:10]) : queued_data;
                rx_shift <= 0;
                last_bit <= ctl[14:10];
                bit_index <= 0;
                half_period <= ((FAST_SCK ? 8'd1 : 8'd2) << ctl[6:4]) - 1'b1;
                half_count <= ((FAST_SCK ? 8'd1 : 8'd2) << ctl[6:4]) - 1'b1;
                shifting <= 1;
                trailing <= 0;
                fast <= use_link;
                bytes_left <= {1'b0, ctl[14:13]};
            end else if (shifting && enabled && fast) begin
                if (link_strobe) begin
                    rx_shift <= {rx_shift[23:0], link_rx};
                    tx_shift <= tx_shift << 8;
                    if (bytes_left == 0) begin
                        rx_data <= {rx_shift[23:0], link_rx} & valid_rx;
                        rx_full <= 1;
                        rx_overflow <= !rx_read && (rx_full || rx_overflow);
                        shifting <= 0;
                        fast <= 0;
                        wait_halves <= {1'b0, wait_clocks, 1'b0} + 18'd2;
                    end else begin
                        bytes_left <= bytes_left - 1'b1;
                    end
                end else if (link_ready) begin
                    link_strobe <= 1;
                end
            end else if (shifting && enabled) begin
                if (half_count != 0) begin
                    half_count <= half_count - 1'b1;
                end else begin
                    half_count <= half_period;
                    trailing <= !trailing;
                    if (trailing == ctl[9])
                        rx_shift <= sample;
                    if (trailing) begin
                        if (bit_index == last_bit) begin
                            rx_data <= (ctl[9] ? sample : rx_shift) & valid_rx;
                            rx_full <= 1;
                            rx_overflow <= !rx_read && (rx_full || rx_overflow);
                            shifting <= 0;
                            wait_halves <= {1'b0, wait_clocks, 1'b0} + 18'd2;
                        end else begin
                            bit_index <= bit_index + 1'b1;
                            if (!ctl[9])
                                tx_shift <= tx_shift << 1;
                        end
                    end else if (ctl[9] && bit_index != 0) begin
                        tx_shift <= tx_shift << 1;
                    end
                end
            end else if (wait_halves != 0) begin
                if (half_count != 0)
                    half_count <= half_count - 1'b1;
                else begin
                    half_count <= half_period;
                    wait_halves <= wait_halves - 1'b1;
                end
            end
            if (tx_write && (!queued || launch)) begin
                queued_data <= cpu_tx_write ? wdata : dma_tx_data;
                queued <= 1;
            end
        end
    end
endmodule
