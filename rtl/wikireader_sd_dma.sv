// The SD driver's advanced HSDMA channels 2/3 and SPI receive-paced IDMA 0x24.
module wikireader_sd_dma #(parameter integer RAM_BITS = 25) (
    input wire clk, reset,
    input wire write,
    // Transfer size of the register access: 2 marks a 32-bit one.
    input wire [1:0] size,
    input wire [15:0] addr,
    input wire [31:0] wdata,
    output reg selected,
    output reg [31:0] rdata,

    input wire spi_tx_request, spi_tx_ready, spi_rx_valid,
    input wire [31:0] spi_rx_data,
    output wire spi_tx_valid, spi_rx_ready,
    output wire [31:0] spi_tx_data,

    output reg mem_valid, mem_write,
    output reg [31:0] mem_addr, mem_wdata,
    output reg [1:0] mem_size,
    input wire mem_ready,
    input wire [31:0] mem_rdata
);
    localparam [31:0] SPI_RXD = 32'h0030_1700, SPI_TXD = 32'h0030_1704;
    localparam [1:0] BYTE = 0, WORD = 2;
    typedef enum logic [3:0] {
        IDLE, RX_STORE, TX_LOAD, TX_SEND, IDMA_CONTROL, IDMA_COUNT,
        IDMA_SOURCE, IDMA_DESTINATION, IDMA_LOAD, IDMA_SEND, IDMA_WRITEBACK
    } state_t;
    state_t state;

    reg [23:0] tx_count, rx_count;
    reg tx_enabled, rx_enabled, tx_dual, rx_dual, tx_word, rx_word, tx_increment, rx_increment;
    reg [31:0] tx_source, tx_destination, rx_source, rx_destination;
    reg advanced, tx_pending, tx_done, rx_done;
    reg [7:0] selectors;

    reg [31:0] idma_base, descriptor_addr;
    reg idma_enabled, idma_request, idma_armed, idma_pending;
    reg [1:0] descriptor_size;
    // The IDMA source is dead once its load returns. Reuse the read
    // register for the SPI word. RX stores and IDMA count writebacks
    // never overlap, so they can share the memory write register too.
    reg [31:0] read_data, store_data;

    function automatic ram_address(input [31:0] address);
        // External RAM at 0x10000000, 0x0000-0x1fff, 0x80000-0x82fff and
        // 0x84000-0x847ff, as equalities on the high address bits.
        ram_address = address[31:RAM_BITS] == (32-RAM_BITS)'(32'h10000000 >> RAM_BITS) || address[31:13] == 19'h0 ||
                      (address[31:14] == 18'h20 && address[13:12] != 2'd3) ||
                      address[31:11] == 21'h108;
    endfunction

    wire tx_active = advanced && tx_enabled && tx_dual && tx_count != 0 &&
                     selectors[3:0] == 9 && tx_destination == SPI_TXD;
    wire rx_active = advanced && rx_enabled && rx_dual && rx_count != 0 &&
                     selectors[7:4] == 9 && rx_source == SPI_RXD;
    wire idma_active = idma_enabled && idma_request && idma_armed;
    wire [31:0] next_descriptor = idma_base + 32'h240;
    assign spi_rx_ready = state == IDLE && rx_active && ram_address(rx_destination) &&
                          (!rx_word || rx_destination[1:0] == 0);
    assign spi_tx_valid = (state == TX_SEND && tx_active) ||
                          (state == IDMA_SEND && idma_active);
    assign spi_tx_data = read_data;

    // TX_SEND keeps the load address on the idle bus for the increment.
    wire [31:0] next_address = mem_addr + (mem_size == WORD ? 32'd4 : 32'd1);
    wire [15:0] address_high = addr[1] ? wdata[15:0] : wdata[31:16];

    always @* begin
        selected = 1'b1;
        rdata = 0;
        case (addr)
            16'h0281: rdata = {28'b0, rx_done, tx_done, 2'b0};
            16'h0299: rdata = {24'b0, selectors};
            16'h029b: rdata = {27'b0, idma_request, 4'b0};
            16'h029c: rdata = {27'b0, idma_armed, 4'b0};
            16'h1100: rdata = {16'b0, idma_base[15:0]};
            16'h1102: rdata = {16'b0, idma_base[31:16]};
            16'h1105: rdata = {31'b0, idma_enabled};
            16'h1140: rdata = {16'b0, tx_count[15:0]};
            16'h1142: rdata = {16'b0, tx_dual, 7'b0, tx_count[23:16]};
            16'h1146: rdata = {18'b0, tx_increment, 13'b0};
            16'h114c: rdata = {31'b0, tx_enabled};
            16'h114e: rdata = {31'b0, tx_pending};
            16'h1150: rdata = {16'b0, rx_count[15:0]};
            16'h1152: rdata = {16'b0, rx_dual, 7'b0, rx_count[23:16]};
            16'h115a: rdata = {18'b0, rx_increment, 13'b0};
            16'h115c: rdata = {31'b0, rx_enabled};
            16'h115e: rdata = {31'b0, spi_rx_valid};
            16'h1182: rdata = {31'b0, tx_word};
            16'h1184: rdata = size == WORD ? tx_source : {16'b0, tx_source[15:0]};
            16'h1186: rdata = {16'b0, tx_source[31:16]};
            16'h1188: rdata = size == WORD ? tx_destination : {16'b0, tx_destination[15:0]};
            16'h118a: rdata = {16'b0, tx_destination[31:16]};
            16'h1192: rdata = {31'b0, rx_word};
            16'h1194: rdata = size == WORD ? rx_source : {16'b0, rx_source[15:0]};
            16'h1196: rdata = {16'b0, rx_source[31:16]};
            16'h1198: rdata = size == WORD ? rx_destination : {16'b0, rx_destination[15:0]};
            16'h119a: rdata = {16'b0, rx_destination[31:16]};
            16'h119c: rdata = {31'b0, advanced};
            default: selected = 1'b0;
        endcase
    end

    always @* begin
        mem_valid = 1;
        mem_write = 0;
        mem_addr = descriptor_addr;
        mem_size = WORD;
        mem_wdata = store_data;
        case (state)
            RX_STORE: begin
                mem_addr = rx_destination;
                mem_size = rx_word ? WORD : BYTE;
                mem_write = 1;
            end
            TX_LOAD, TX_SEND: begin
                mem_valid = state == TX_LOAD;
                mem_addr = tx_source;
                mem_size = tx_word ? WORD : BYTE;
            end
            IDMA_CONTROL: begin end
            // A descriptor is 16-byte aligned, so its fields differ only in
            // the low address bits.
            IDMA_COUNT: mem_addr = {descriptor_addr[31:4], 4'd4};
            IDMA_SOURCE: mem_addr = {descriptor_addr[31:4], 4'd8};
            IDMA_DESTINATION: mem_addr = {descriptor_addr[31:4], 4'd12};
            IDMA_LOAD: begin
                mem_addr = read_data;
                mem_size = descriptor_size;
            end
            IDMA_WRITEBACK: begin
                mem_addr = {descriptor_addr[31:4], 4'd4};
                mem_write = 1;
            end
            default: mem_valid = 0;
        endcase
    end

    always @(posedge clk) begin
        if (reset) begin
            state <= IDLE;
            tx_count <= 0;
            rx_count <= 0;
            tx_enabled <= 0;
            rx_enabled <= 0;
            tx_dual <= 0;
            rx_dual <= 0;
            tx_word <= 0;
            rx_word <= 0;
            tx_increment <= 0;
            rx_increment <= 0;
            tx_source <= 0;
            tx_destination <= 0;
            rx_source <= 0;
            rx_destination <= 0;
            advanced <= 0;
            tx_pending <= 0;
            tx_done <= 0;
            rx_done <= 0;
            selectors <= 0;
            idma_base <= 0;
            idma_enabled <= 0;
            idma_request <= 0;
            idma_armed <= 0;
            idma_pending <= 0;
        end else begin
            // TX-empty is edge-triggered. Wait for the CPU's first character.
            if (spi_tx_request && tx_active)
                tx_pending <= 1;
            if (write) begin
                case (addr)
                    16'h0281: begin
                        tx_done <= tx_done && !wdata[2];
                        rx_done <= rx_done && !wdata[3];
                    end
                    16'h0299: selectors <= wdata[7:0];
                    16'h029b: idma_request <= wdata[4];
                    16'h029c: idma_armed <= wdata[4];
                    16'h1100: if (!idma_enabled) idma_base[15:0] <= wdata[15:0];
                    16'h1102: if (!idma_enabled) idma_base[31:16] <= wdata[15:0];
                    16'h1105: begin
                        idma_enabled <= wdata[0];
                        if (!wdata[0]) idma_pending <= 0;
                    end
                    16'h1140: tx_count[15:0] <= wdata[15:0];
                    16'h1142: begin
                        tx_dual <= wdata[15];
                        tx_count[23:16] <= wdata[7:0];
                    end
                    16'h1146: tx_increment <= wdata[13];
                    16'h114c: begin
                        tx_enabled <= wdata[0];
                        if (!wdata[0]) tx_pending <= 0;
                    end
                    16'h114e: if (wdata[0]) tx_pending <= 0;
                    16'h1150: rx_count[15:0] <= wdata[15:0];
                    16'h1152: begin
                        rx_dual <= wdata[15];
                        rx_count[23:16] <= wdata[7:0];
                    end
                    16'h115a: rx_increment <= wdata[13];
                    16'h115c: rx_enabled <= wdata[0];
                    16'h1182: tx_word <= wdata[0];
                    16'h1184, 16'h1186: begin
                        if (!addr[1])
                            tx_source[15:0] <= wdata[15:0];
                        if (addr[1] || size == WORD)
                            tx_source[31:16] <= address_high;
                    end
                    16'h1188, 16'h118a: begin
                        if (!addr[1])
                            tx_destination[15:0] <= wdata[15:0];
                        if (addr[1] || size == WORD)
                            tx_destination[31:16] <= address_high;
                    end
                    16'h1192: rx_word <= wdata[0];
                    16'h1194, 16'h1196: begin
                        if (!addr[1])
                            rx_source[15:0] <= wdata[15:0];
                        if (addr[1] || size == WORD)
                            rx_source[31:16] <= address_high;
                    end
                    16'h1198, 16'h119a: begin
                        if (!addr[1])
                            rx_destination[15:0] <= wdata[15:0];
                        if (addr[1] || size == WORD)
                            rx_destination[31:16] <= address_high;
                    end
                    16'h119c: advanced <= wdata[0];
                    default: begin end
                endcase
            end

            case (state)
                IDLE: begin
                    if (spi_rx_valid && spi_rx_ready) begin
                        store_data <= spi_rx_data;
                        idma_pending <= idma_active;
                        state <= RX_STORE;
                    end else if (tx_pending && tx_active && ram_address(tx_source) &&
                                 (!tx_word || tx_source[1:0] == 0)) begin
                        tx_pending <= 0;
                        state <= TX_LOAD;
                    end else if (idma_pending && idma_active) begin
                        idma_pending <= 0;
                        descriptor_addr <= next_descriptor;
                        // All RAM regions contain whole 16-byte descriptors.
                        if (idma_base[3:0] == 0 && ram_address(next_descriptor))
                            state <= IDMA_CONTROL;
                    end
                end
                RX_STORE: if (mem_ready) begin
                    rx_count <= rx_count - 1'b1;
                    if (rx_increment)
                        rx_destination <= next_address;
                    if (rx_count == 1) begin
                        rx_enabled <= 0;
                        rx_done <= 1;
                    end
                    state <= IDLE;
                end
                TX_LOAD: if (mem_ready) begin
                    read_data <= mem_rdata;
                    state <= TX_SEND;
                end
                TX_SEND: if (!tx_active || spi_tx_ready) begin
                    if (tx_active) begin
                        tx_count <= tx_count - 1'b1;
                        if (tx_increment)
                            tx_source <= next_address;
                        if (tx_count == 1) begin
                            tx_enabled <= 0;
                            tx_done <= 1;
                        end
                    end
                    state <= IDLE;
                end
                IDMA_CONTROL: if (mem_ready) begin
                    descriptor_size <= mem_rdata[17:16];
                    // SD transfers one unit per trigger with fixed addresses.
                    if (mem_rdata == 0 || mem_rdata == 32'h0002_0000)
                        state <= IDMA_COUNT;
                    else
                        state <= IDLE;
                end
                IDMA_COUNT: if (mem_ready) begin
                    store_data <= mem_rdata - 32'd1;
                    if (mem_rdata != 0)
                        state <= IDMA_SOURCE;
                    else
                        state <= IDLE;
                end
                // The source is checked from its register, a clock after
                // it arrives, while the destination is read.
                IDMA_SOURCE: if (mem_ready) begin
                    read_data <= mem_rdata;
                    state <= IDMA_DESTINATION;
                end
                IDMA_DESTINATION: if (mem_ready) begin
                    if (mem_rdata == SPI_TXD && ram_address(read_data) &&
                        (descriptor_size == BYTE || read_data[1:0] == 0))
                        state <= IDMA_LOAD;
                    else
                        state <= IDLE;
                end
                IDMA_LOAD: if (mem_ready) begin
                    read_data <= mem_rdata;
                    state <= IDMA_SEND;
                end
                IDMA_SEND: begin
                    if (!idma_active)
                        state <= IDLE;
                    else if (spi_tx_ready)
                        state <= IDMA_WRITEBACK;
                end
                IDMA_WRITEBACK: if (mem_ready) begin
                    if (store_data == 0)
                        idma_armed <= 0;
                    state <= IDLE;
                end
                default: state <= IDLE;
            endcase
        end
    end
endmodule
