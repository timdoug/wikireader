// Board-facing peripherals needed by the stock flash boot programs.
module wikireader_boot_io #(
    parameter RUNTIME_IO = 1,
    parameter integer RAM_BITS = 25,
    parameter SD_DMA = 0,
    // A board's own SD card can take bytes over the SPI controller's
    // parallel link while it alone is selected.
    parameter SD_LINK = 0,
    // The SPI controller's SCK at twice the selected rate (wikireader_spi).
    parameter FAST_SCK = 0,
    parameter integer CLOCK_HZ = 27000000,
    // The 16-bit timers count at TIMER_HZ, the guest's MCLK from the PLL,
    // when the clock runs faster than that, and slower when CLKCNTL selects
    // a slower MCLK (wikireader_timer_tick).
    parameter integer TIMER_HZ = CLOCK_HZ,
    // Read the GPIO, interrupt, clock and SDRAM registers back from a RAM
    // outside the block, as in wikireader_lcdc.
    parameter SHARED_STORAGE = 0,
    // The timer channels built (wikireader_timer16).
    parameter [5:0] TIMER_CHANNELS = 6'h3f,
    // The board revision straps on PA3-PA0. The firmware reads revision
    // 8 ^ straps: 7 is the 32 MiB WikiReader and 14 the OneChipBook-12.
    parameter [3:0] BOARD_STRAPS = 4'hf,
    // A PS/2 keyboard port at 0x301e00 with the request on port input 0
    // (wikireader_ps2_port.sv). The firmware reads the port on the board
    // revisions that come with one.
    parameter PS2_PORT = 0,
    // An Ethernet MAC at 0x302000 with the packet buffers at 0x304000 and
    // the request on port input 1 (wikireader_ethernet.sv).
    parameter ETHERNET = 0
) (
    input wire clk, reset,
    input wire access, write,
    input wire [15:0] addr,
    input wire [1:0] size,
    input wire [31:0] wdata,
    output reg [31:0] rdata,
    output wire [3:0] storage_lanes,
    output wire [31:0] storage_wdata,
    input wire [31:0] storage_word,
    input wire [2:0] buttons,
    input wire sd_miso, console_rx, touch_rx,
    // A scan code byte from the keyboard of the board, used with PS2_PORT.
    input wire ps2_valid,
    input wire [7:0] ps2_byte,
    // The address of the request that the fabric accepts on this clock, one
    // clock ahead of addr: the read address of the packet buffers.
    input wire [15:0] early_addr,
    // The RMII PHY and the MDIO bus, used with ETHERNET.
    input wire eth_clk, eth_crs_dv, eth_rx_er, eth_mdio_in,
    input wire [1:0] eth_rxd,
    output wire eth_tx_en, eth_mdc, eth_mdio_out, eth_mdio_drive,
    output wire [1:0] eth_txd,
    output wire sd_clk, sd_mosi, sd_cs_n, console_tx,
    output wire sdram_command,
    output wire irq_valid, wake, slp_auto_wake,
    // P63 driven high (wikireader_gpio).
    output wire power_off,
    output wire [7:0] irq_vector,
    output wire [3:0] irq_level,
    output wire dma_valid, dma_write,
    output wire [31:0] dma_addr, dma_wdata,
    output wire [1:0] dma_size,
    input wire dma_ready,
    input wire [31:0] dma_rdata,
    output wire sd_link_strobe,
    output wire [7:0] sd_link_tx,
    input wire sd_link_ready,
    input wire [7:0] sd_link_rx
);
    wire gpio_selected = addr >= 16'h0380 && addr < 16'h03d8;
    wire spi_selected = addr[15:5] == 11'h0b8;
    wire uart_selected = addr[15:4] == 12'h0b0;
    wire touch_selected = addr[15:4] == 12'h0b1;
    wire timer_selected = addr[15:7] == 9'h00f;
    wire itc_selected = addr >= 16'h0260 && addr < 16'h02a0;
    wire ps2_selected = PS2_PORT && addr[15:3] == 13'h03c0;
    wire [31:0] ps2_word;
    wire ps2_interrupt;
    generate if (PS2_PORT) begin : ps2
        wikireader_ps2_port port (
            .clk(clk), .reset(reset), .access(access && ps2_selected), .write(write),
            .word(addr[2]), .wdata(wdata[7:0]), .rdata(ps2_word),
            .rx_valid(ps2_valid), .rx_byte(ps2_byte), .request(), .interrupt(ps2_interrupt)
        );
    end else begin : no_ps2
        assign ps2_word = 0;
        assign ps2_interrupt = 0;
    end endgenerate

    wire eth_selected = ETHERNET && addr[15:11] == 5'b00100;
    wire eth_buffer_selected = ETHERNET && addr >= 16'h4000 && addr < 16'h6a00;
    wire [31:0] eth_word, eth_buffer_word;
    wire eth_interrupt;
    generate if (ETHERNET) begin : ethernet
        wikireader_ethernet #(.BUFFER_BASE(32'h00304000)) mac (
            .clk(clk), .reset(reset), .access(access && eth_selected), .write(write),
            .index(addr[10:2]), .wdata(wdata), .rdata(eth_word),
            .buffer_access(access && eth_buffer_selected), .buffer_addr({1'b0, addr[13:0]}),
            .size(size), .buffer_early({1'b0, early_addr[13:2]}), .buffer_rdata(eth_buffer_word),
            .interrupt(eth_interrupt),
            .mdc(eth_mdc), .mdio_out(eth_mdio_out), .mdio_drive(eth_mdio_drive), .mdio_in(eth_mdio_in),
            .rmii_clk(eth_clk), .rmii_crs_dv(eth_crs_dv), .rmii_rx_er(eth_rx_er), .rmii_rxd(eth_rxd),
            .rmii_tx_en(eth_tx_en), .rmii_txd(eth_txd)
        );
    end else begin : no_ethernet
        assign eth_word = 0;
        assign eth_buffer_word = 0;
        assign eth_interrupt = 0;
        assign eth_tx_en = 0;
        assign eth_txd = 0;
        assign eth_mdc = 0;
        assign eth_mdio_out = 0;
        assign eth_mdio_drive = 0;
    end endgenerate
    // The clock and SDRAM registers are read back from the register RAM.
    // Flip-flops hold the four whose bits act on the board.
    reg [31:0] gatedclk1, opt;
    assign slp_auto_wake = !opt[0];
    // CLKCNTL MCLKDIV, OSC3DIV and OSCSEL. The reset value selects OSC3.
    reg [5:0] clock_setting;

    wire timer_tick;
    wikireader_timer_tick #(.CLOCK_HZ(CLOCK_HZ), .TIMER_HZ(TIMER_HZ)) timer_divider (
        .clk(clk), .reset(reset), .clock_setting(clock_setting), .tick(timer_tick)
    );
    reg [7:0] protect;
    wire [31:0] gpio_data, spi_data;
    wire [7:0] uart_data, touch_data;
    wire [15:0] timer_data;
    wire [31:0] itc_data;
    wire dma_selected, spi_dma_tx_request, spi_dma_tx_ready, spi_dma_rx_valid;
    wire spi_dma_tx_valid, spi_dma_rx_ready;
    wire [31:0] dma_io_data, spi_dma_rx_data, spi_dma_tx_data;
    wire [2:0] console_events;
    wire key_event;
    wire spi_clk, spi_mosi, flash_cs_n, flash_miso, sd_select_n, sd_buffer;
    assign sd_cs_n = sd_select_n || !sd_buffer;
    assign sd_clk = spi_clk && sd_buffer;
    assign sd_mosi = spi_mosi || !sd_buffer;

    wire [3:0] gpio_lanes, itc_lanes, own_lanes;
    wire [31:0] gpio_storage_data, itc_storage_data, own_storage_data;
    // One block at a time is accessed.
    assign storage_lanes = gpio_lanes | itc_lanes | own_lanes;
    assign storage_wdata = gpio_selected ? gpio_storage_data : itc_selected ? itc_storage_data :
                           own_storage_data;

    wikireader_gpio #(.SHARED_STORAGE(SHARED_STORAGE)) gpio (
        .clk(clk), .reset(reset), .write(access && write && gpio_selected),
        .addr(addr[6:0]), .size(size), .wdata(wdata), .rdata(gpio_data),
        .storage_lanes(gpio_lanes), .storage_wdata(gpio_storage_data), .storage_word(storage_word),
        .buttons(buttons),
        .flash_cs_n(flash_cs_n), .sd_cs_n(sd_select_n), .sd_buffer(sd_buffer), .key_event(key_event),
        .power_off(power_off)
    );
    wikireader_spi #(.FAST_LINK(SD_LINK), .FAST_SCK(FAST_SCK)) spi (
        .clk(clk), .reset(reset), .access(access && spi_selected), .write(write),
        .clock_enable(gatedclk1[6]), .word_addr(addr[4:2]), .wdata(wdata), .rdata(spi_data),
        .dma_tx_request(spi_dma_tx_request), .dma_tx_ready(spi_dma_tx_ready),
        .dma_rx_valid(spi_dma_rx_valid), .dma_rx_data(spi_dma_rx_data),
        .dma_tx_valid(spi_dma_tx_valid), .dma_rx_ready(spi_dma_rx_ready), .dma_tx_data(spi_dma_tx_data),
        .sck(spi_clk), .mosi(spi_mosi), .miso(!flash_cs_n ? flash_miso : sd_cs_n || sd_miso),
        .link_enable(SD_LINK && !sd_cs_n && flash_cs_n), .link_ready(sd_link_ready),
        .link_rx(sd_link_rx), .link_strobe(sd_link_strobe), .link_tx(sd_link_tx)
    );
    generate if (SD_DMA) begin : sd_dma
        wikireader_sd_dma #(.RAM_BITS(RAM_BITS)) controller (
            .clk(clk), .reset(reset), .write(access && write), .size(size), .addr(addr), .wdata(wdata),
            .selected(dma_selected), .rdata(dma_io_data),
            .spi_tx_request(spi_dma_tx_request), .spi_tx_ready(spi_dma_tx_ready),
            .spi_rx_valid(spi_dma_rx_valid), .spi_rx_data(spi_dma_rx_data),
            .spi_tx_valid(spi_dma_tx_valid), .spi_rx_ready(spi_dma_rx_ready), .spi_tx_data(spi_dma_tx_data),
            .mem_valid(dma_valid), .mem_write(dma_write), .mem_addr(dma_addr),
            .mem_size(dma_size), .mem_wdata(dma_wdata), .mem_ready(dma_ready), .mem_rdata(dma_rdata)
        );
    end else begin : no_sd_dma
        assign dma_selected = 0;
        assign dma_io_data = 0;
        assign spi_dma_tx_valid = 0;
        assign spi_dma_rx_ready = 0;
        assign spi_dma_tx_data = 0;
        assign dma_valid = 0;
        assign dma_write = 0;
        assign dma_addr = 0;
        assign dma_size = 0;
        assign dma_wdata = 0;
    end endgenerate
    wikireader_flash flash (
        .clk(clk), .reset(reset), .cs_n(flash_cs_n),
        .sck(spi_clk), .mosi(spi_mosi), .miso(flash_miso)
    );
    wikireader_console #(.CLOCK_HZ(CLOCK_HZ)) console (
        .clk(clk), .reset(reset), .enable(gatedclk1[25] && gatedclk1[5]),
        .access(access && uart_selected), .write(write), .addr(addr[3:0]), .wdata(wdata[7:0]),
        .rdata(uart_data), .rx(console_rx), .tx(console_tx), .events(console_events),
        .rx_busy()
    );
    generate if (RUNTIME_IO) begin : runtime
        wire [5:0] timer_a, timer_b;
        wire [2:0] touch_events;
        wikireader_console #(.CLOCK_HZ(CLOCK_HZ), .BAUD(9600)) touch_panel (
            .clk(clk), .reset(reset), .enable(gatedclk1[25] && gatedclk1[5]),
            .access(access && touch_selected), .write(write), .addr(addr[3:0]), .wdata(wdata[7:0]),
            .rdata(touch_data), .rx(touch_rx), .tx(), .events(touch_events), .rx_busy()
        );
        wikireader_timer16 #(.CHANNELS(TIMER_CHANNELS)) timers (
            .clk(clk), .reset(reset), .write(access && write && timer_selected),
            .clock_enable(gatedclk1[18:13] & {6{timer_tick}}), .offset(addr[6:0]), .wdata(wdata[15:0]),
            .rdata(timer_data), .compare_a(timer_a), .compare_b(timer_b)
        );
        wikireader_itc #(.SHARED_STORAGE(SHARED_STORAGE)) itc (
            .clk(clk), .reset(reset), .write(access && write && itc_selected),
            .offset(addr[5:0] ^ 6'h20), .size(size), .wdata(wdata), .rdata(itc_data),
            .storage_lanes(itc_lanes), .storage_wdata(itc_storage_data), .storage_word(storage_word),
            .timer_a(timer_a), .timer_b(timer_b), .serial_flags({touch_events, console_events}),
            .key_event(key_event), .input_events({3'b0, eth_interrupt, ps2_interrupt}),
            .irq_valid(irq_valid), .wake(wake), .irq_vector(irq_vector), .irq_level(irq_level)
        );
    end else begin : loader_only
        assign timer_data = 0;
        assign touch_data = 0;
        assign itc_data = 0;
        assign itc_lanes = 0;
        assign itc_storage_data = 0;
        assign irq_valid = 0;
        assign wake = 0;
        assign irq_vector = 0;
        assign irq_level = 0;
    end endgenerate

    reg [31:0] sdram_ref;
    reg [4:0] sdram_ini;
    reg sdram_initialized;
    assign sdram_command = sdram_ini[2:0] != 0;
    // The DDR3 controller keeps refreshing memory across guest HALT. Report
    // that the refresh handoff is safe when the Epson guest requests it.
    wire clock_selected = addr[15:5] == 11'h0d8 && addr[4:2] <= 3'd5 && addr[1:0] == 0;
    wire sdram_selected = addr == 16'h1604 || addr == 16'h1608 || addr == 16'h1610;
    wire [31:0] stored_word;
    wire [3:0] stored_lanes = {4{access && write && (sdram_selected || (clock_selected && protect == 8'h96))}};
    wire [31:0] stored_data = addr == 16'h1608 ? wdata & 32'h01ff0fff : wdata;
    assign own_lanes = SHARED_STORAGE ? stored_lanes : 4'b0;
    assign own_storage_data = stored_data;
    generate if (SHARED_STORAGE) begin : shared
        assign stored_word = storage_word;
    end else begin : local_ram
        wikireader_reg_ram #(.ADDR_BITS(4), .INITIAL({352'b0, 32'h0000f000, 32'h00101804,
                                                      32'h00770003, 32'h3f0fffff, 32'h00000008})) storage (
            .clk(clk), .reset(reset), .lanes(stored_lanes),
            .waddr({sdram_selected, addr[4:2]}), .raddr({sdram_selected, addr[4:2]}),
            .wdata(stored_data), .rdata(stored_word)
        );
    end endgenerate

    // USB power and the RGB panel have no corresponding battery, thermistor
    // or contrast rail. Publish nominal inputs for the firmware's ADC sweep.
    reg [15:0] adc_clk, adc_channels, adc_ctrl, adc_adv;
    reg [4:0] adc_ready;
    always @* begin
        if (gpio_selected) rdata = gpio_data;
        else if (spi_selected) rdata = spi_data;
        else if (uart_selected) rdata = {24'b0, uart_data};
        else if (touch_selected) rdata = {24'b0, touch_data};
        else if (timer_selected) rdata = {16'b0, timer_data};
        else if (dma_selected) rdata = dma_io_data;
        else if (itc_selected) rdata = itc_data;
        else if (ps2_selected) rdata = ps2_word;
        else if (eth_selected) rdata = eth_word;
        else if (eth_buffer_selected) rdata = eth_buffer_word;
        else begin
            rdata = 0;
            case (addr)
                16'h0520: rdata = {16'b0, adc_clk};
                // Standard mode keeps the last conversion, the start channel's,
                // in the data register.
                16'h0540: rdata = adc_channels[10:8] == 0 ? 32'd832 :
                                  adc_channels[10:8] == 1 ? 32'd502 : 32'd512;
                16'h0542: rdata = {16'b0, adc_channels};
                16'h0544: rdata = {16'b0, adc_ctrl};
                16'h0546: rdata = {27'b0, adc_ready};
                16'h0548: rdata = 32'd832;
                16'h054a: rdata = 32'd502;
                16'h054c, 16'h054e, 16'h0550: rdata = 32'd512;
                16'h055e: rdata = {16'b0, adc_adv};
                16'h0c01: rdata = {28'b0, BOARD_STRAPS};
                16'h1600: rdata = {27'b0, sdram_ini[4], sdram_initialized, sdram_ini[2:0]};
                // wremu's read-only capacity extension in the reserved CTL bits.
                16'h1604: rdata = RAM_BITS == 27 ? {16'h5751, stored_word[15:0]} : stored_word;
                16'h1610, 16'h1b00, 16'h1b04, 16'h1b08, 16'h1b0c, 16'h1b10, 16'h1b14:
                    rdata = stored_word;
                16'h1608: rdata = {stored_word[31:26], stored_word[25] || sdram_ref[23], stored_word[24:0]};
                16'h1b24: rdata = {24'b0, protect};
                default: begin end
            endcase
        end
    end

    wire adc_start = wdata[2:1] == 2'b11 && adc_clk[3];
    function automatic [4:0] adc_channel_mask(input [15:0] channels);
        integer i;
        for (i = 0; i < 5; i = i + 1)
            adc_channel_mask[i] = i[2:0] >= channels[10:8] && i[2:0] <= channels[13:11];
    endfunction
    always @(posedge clk) begin
        if (reset) begin
            protect <= 0;
            gatedclk1 <= 32'h3f0fffff;
            clock_setting <= 0;
            opt <= 0;
            adc_clk <= 0;
            adc_channels <= 0;
            adc_ctrl <= 16'h0310;
            adc_adv <= 0;
            adc_ready <= 0;
            sdram_ini <= 0;
            sdram_initialized <= 0;
            sdram_ref <= 0;
        end else if (access) begin
            if (write) begin
                case (addr)
                    16'h0520: adc_clk <= wdata[15:0] & 16'h000f;
                    16'h0542: adc_channels <= wdata[15:0] & 16'h3f38;
                    16'h0544: begin
                        adc_ctrl <= wdata[15:0] & 16'hf374;
                        if (adc_start)
                            adc_ready <= adc_ready | adc_channel_mask(adc_channels);
                    end
                    16'h055e: adc_adv <= wdata[15:0] & 16'h0100;
                    16'h1600: begin
                        sdram_ini <= wdata[4:0];
                        if (!wdata[4] || wdata[2])
                            sdram_initialized <= wdata[4] && wdata[2];
                    end
                    16'h1608: sdram_ref <= wdata & 32'h01ff0fff;
                    16'h1b04: if (protect == 8'h96) gatedclk1 <= wdata;
                    16'h1b08: if (protect == 8'h96) clock_setting <= {wdata[12], wdata[10:8], wdata[3:2]};
                    16'h1b14: if (protect == 8'h96) opt <= wdata;
                    16'h1b24: protect <= wdata[7:0];
                    default: begin end
                endcase
            end else begin
                case (addr)
                    16'h0548: adc_ready[0] <= 0;
                    16'h054a: adc_ready[1] <= 0;
                    16'h054c: adc_ready[2] <= 0;
                    16'h054e: adc_ready[3] <= 0;
                    16'h0550: adc_ready[4] <= 0;
                    default: begin end
                endcase
            end
        end
    end
endmodule
