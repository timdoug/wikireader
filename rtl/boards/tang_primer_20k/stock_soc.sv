// Stock board fabric up to the DDR3 application port.
module wikireader_primer20k_stock_soc #(
    parameter GOWIN_RAM = 0,
    parameter SD_DMA = 1,
    parameter SD_LINK = 0,
    parameter WIDE_FETCH = 0,
    parameter PIPE_RAM_WRITE = 0,
    // app_clk is the same clock as clk.
    parameter SAME_CLOCK = 0,
    parameter integer CACHE_INDEX_BITS = 10,
    parameter integer RAM_BITS = 25,
    // A data access through the cache completes from a register one cycle
    // after the tag compare. The core advances its pipeline on d_ready, so
    // a combinational answer puts the tag block RAM ahead of most core state.
    parameter REGISTER_D_READY = 1,
    // The 480x272 RGB panel and the GT911 touch controller. Without them the
    // guest touch serial line stays high unless USB is set, the panel and
    // touch pins are held low or released, and the display scan stays idle
    // unless HDMI is set.
    parameter PANEL = 1,
    // DVI output on the Dock HDMI connector (dvi_output.sv), used without
    // PANEL. The board serializes tmds_* at five times pixel_clk.
    parameter HDMI = 0,
    // A USB mouse on the Dock ULPI PHY as the touch panel and buttons, with
    // the pointer drawn on the DVI output (usb_host.sv, usb_pointer.sv),
    // used without PANEL. usb_clk is the inverted PHY clock.
    parameter USB = 0,
    // The boot ROM in the upper half of the shared register RAM, which saves
    // a block RAM on the Primer. In the Vivado build that half reads as
    // zeros, so the KV260 keeps the boot ROM in a block RAM of its own.
    parameter PACK_BOOT_ROM = 1,
    parameter integer CLOCK_HZ = 60000000,
    parameter integer PANEL_DIV = 6,
    parameter integer TIMER_HZ = CLOCK_HZ,
    // The Ethernet MAC for the RTL8201F of the Dock (wikireader_ethernet.sv).
    parameter ETHERNET = 0
) (
    input  wire         clk, app_clk, reset_n, pixel_clk, usb_clk,
    input  wire         ulpi_dir, ulpi_nxt,
    input  wire [7:0]   ulpi_data_in,
    output wire [7:0]   ulpi_data_out,
    output wire         ulpi_stp,
    input  wire [2:0]   buttons,
    input  wire         uart_rx, touch_rx, sd_miso,
    input  wire         touch_scl_in, touch_sda_in,
    // The RMII PHY and the MDIO bus, used with ETHERNET. eth_clk is the
    // 50 MHz reference clock from the PHY.
    input  wire         eth_clk, eth_crs_dv, eth_rx_er, eth_mdio_in,
    input  wire [1:0]   eth_rxd,
    output wire         eth_tx_en, eth_mdc, eth_mdio_out, eth_mdio_drive,
    output wire [1:0]   eth_txd,
    // A one-clock power_press switches a powered-off guest on. guest_on is
    // low while the guest is off.
    input  wire         power_press,
    output wire         guest_on,
    // The SD card's byte link, used with SD_LINK.
    output wire         sd_link_strobe,
    output wire [7:0]   sd_link_tx,
    input  wire         sd_link_ready,
    input  wire [7:0]   sd_link_rx,
    output wire         touch_scl_low, touch_sda_low, touch_reset_n, touch_int_low,
    output wire         uart_tx, sd_clk, sd_mosi, sd_cs_n,
    output wire [1:0]   led_n,
    output wire         lcd_dclk, lcd_de, lcd_hs, lcd_vs, lcd_bl,
    output wire [4:0]   lcd_r, lcd_b,
    output wire [5:0]   lcd_g,
    output wire [9:0]   tmds_blue, tmds_green, tmds_red,
    output wire         retire_valid,
    output wire [31:0]  retire_pc,
`ifdef VERILATOR
    output wire [4:0]   profile_activity,
`endif

`ifdef PRIMER_OPEN_DDR3_SIM
    output wire         app_calibrated, cke, cs_n, ras_n, cas_n, we_n, wren, rden, align,
    output wire [2:0]   bank,
    output wire [12:0]  addr,
    output wire [3:0]   enables,
    output wire [31:0]  wdata,
    input wire          valid, last, calibrated,
    input wire [31:0]   rdata
);
    wire app_wr_ready, app_cmd_ready, app_rd_valid, app_cmd_en, app_wr_en;
    wire [2:0] app_cmd;
    wire [27:0] app_addr;
    wire [15:0] app_mask;
    wire [127:0] app_rdata, app_wdata;
    primer_open_ddr3_controller #(.REFRESH_CYCLES(760)) memory (.reset(!reset_n), .rst_n(), .odt(), .wstb(), .*);
`else
    input  wire         app_calibrated, app_cmd_ready, app_wr_ready, app_rd_valid,
    output wire         app_cmd_en, app_wr_en,
    output wire [2:0]   app_cmd,
    output wire [27:0]  app_addr,
    output wire [127:0] app_wdata,
    output wire [15:0]  app_mask,
    input  wire [127:0] app_rdata
);
`endif
    wire i_req, i_ready, d_valid, d_write, d_busy, d_store_busy, d_ready, cache_d_ready;
    wire [RAM_BITS-1:0] i_addr, d_addr;
    wire [15:0] i_rdata, i_upper;
    wire [1:0] d_size;
    wire [31:0] d_wdata, d_rdata, cache_d_rdata;

    // The WikiReader power switch. The guest powers off by driving P63
    // high, which cuts the supply on the WikiReader board. Here the guest
    // is then held in reset, with the guest image blank, until a mouse
    // button is pressed or power_press is raised (on the KV260, by a touch
    // from the ARM), and boots again from the flash, as a WikiReader
    // does when the power switch is pressed. The guest buttons leave out
    // the mouse buttons until the ones that switched the power on are
    // released, or the boot loader would read them as a menu choice.
    wire power_off, mouse_press;
    wire [2:0] mouse_buttons;
    reg powered = 1, power_press_held = 0;
    always @(posedge clk) begin
        if (!reset_n) begin
            powered <= 1;
            power_press_held <= 0;
        end else if (!powered && (mouse_press || power_press)) begin
            powered <= 1;
            power_press_held <= 1;
        end else begin
            if (power_off)
                powered <= 0;
            if (mouse_buttons == 0)
                power_press_held <= 0;
        end
    end
    wire guest_reset_n = reset_n && powered;
    assign guest_on = powered;
    wire [2:0] guest_buttons = buttons | (power_press_held ? 3'b000 : mouse_buttons);

    generate if (REGISTER_D_READY) begin : d_answer
        reg ready_q;
        reg [31:0] rdata_q;
        always @(posedge clk) begin
            ready_q <= guest_reset_n && cache_d_ready;
            rdata_q <= cache_d_rdata;
        end
        assign d_ready = ready_q;
        assign d_rdata = rdata_q;
    end else begin : d_direct
        assign d_ready = cache_d_ready;
        assign d_rdata = cache_d_rdata;
    end endgenerate
    wire [RAM_BITS-7:0] native_base;
    wire native_req;
    wire [RAM_BITS-5:0] native_line;
    wire [2:0] native_index;
    wire [1:0] native_valid;
    wire [31:0] native_word;
    wire v_req;
    wire [RAM_BITS-5:0] v_line, v_base;
    wire [1:0] v_valid;
    wire [2:0] v_index;
    wire [31:0] v_word;
    if (!HDMI || PANEL) begin : classic_only
        assign native_req = 0;
        assign native_line = 0;
        assign native_index = 0;
    end
    wire guest_touch_rx;
    wire [8:0] pointer_x, pointer_y;
    wire pointer_shown, pointer_toggle;
`ifdef VERILATOR
    // SPI transfer, sleep, a data access waiting on a peripheral or DMA, a
    // data access waiting on DDR3, and an empty decode stage during a line
    // read for the fetch port.
    wire data_wait = soc.pend && !soc.pend_dma && !soc.any_ready;
    assign profile_activity = {
        !sd_cs_n && soc.stock.boot_io.spi.shifting && soc.stock.boot_io.spi.enabled,
        !led_n[0],
        (data_wait && !cache.b_pending) || (soc.c_d_req && soc.c_d_busy && !cache.b_pending),
        cache.b_pending && !cache_d_ready,
        !soc.core.q_valid[0] && cache.fill_pending && !cache.fill_for_data
    };
`endif
    wire fabric_reset, white, black, fetch, load, row_start;
    wire [7:0] x, y, fetch_x;
    generate if (PANEL) begin : panel_io
        primer_touch_input #(.CLOCK_HZ(CLOCK_HZ)) touch (
            .clk(clk), .reset(!reset_n), .external_rx(touch_rx),
            .scl_in(touch_scl_in), .sda_in(touch_sda_in),
            .scl_low(touch_scl_low), .sda_low(touch_sda_low),
            .panel_reset_n(touch_reset_n), .int_low(touch_int_low), .guest_rx(guest_touch_rx)
        );
        panel_480x272 #(.DIV(PANEL_DIV)) panel (
            .clk(clk), .reset(fabric_reset), .dclk(lcd_dclk), .de(lcd_de), .hs(lcd_hs), .vs(lcd_vs),
            .white(white), .guest_x(x), .guest_y(y), .guest_black(black),
            .fetch(fetch), .fetch_x(fetch_x), .load(load), .row_start(row_start)
        );
        assign lcd_bl = !fabric_reset;
        assign {lcd_r, lcd_g, lcd_b} = {16{white}};
        assign {tmds_blue, tmds_green, tmds_red} = 0;
        assign mouse_buttons = 0;
        assign {pointer_x, pointer_y, pointer_shown, pointer_toggle, mouse_press} = 0;
        assign {ulpi_data_out, ulpi_stp} = 0;
    end else begin : no_panel
        if (USB) begin : usb
            // The host runs on the PHY clock from configuration on, so the
            // mouse stays attached across guest resets.
            reg [4:0] usb_reset_count = 0;
            wire usb_reset = !usb_reset_count[4];
            reg report_toggle = 0, attached = 0;
            wire report;
            wire [3:0] stage;
            wire [2:0] report_buttons;
            wire [7:0] dx, dy;
            always @(posedge usb_clk) begin
                if (usb_reset)
                    usb_reset_count <= usb_reset_count + 5'd1;
                if (report)
                    report_toggle <= !report_toggle;
                attached <= stage == 4'd7;
            end
            usb_mouse host (
                .clk(usb_clk), .reset(usb_reset), .ulpi_dir(ulpi_dir), .ulpi_nxt(ulpi_nxt),
                .ulpi_data_in(ulpi_data_in), .ulpi_data_out(ulpi_data_out), .ulpi_stp(ulpi_stp),
                .report(report), .buttons(report_buttons), .dx(dx), .dy(dy), .stage(stage),
                .low_speed(), .phy_id(), .last_result(), .failures(), .mouse_ep(), .max_packet()
            );
            primer_usb_pointer #(.CLOCK_HZ(CLOCK_HZ)) pointer (
                .clk(clk), .reset(!reset_n), .report_toggle(report_toggle), .attached(attached),
                .mouse_buttons(report_buttons), .dx(dx), .dy(dy), .touch_rx(guest_touch_rx),
                .buttons(mouse_buttons), .half_x(pointer_x), .half_y(pointer_y),
                .shown(pointer_shown), .pointer_toggle(pointer_toggle), .press(mouse_press)
            );
        end else begin : no_usb
            assign guest_touch_rx = 1'b1;
            assign mouse_buttons = 0;
            assign {pointer_x, pointer_y, pointer_shown, pointer_toggle, mouse_press} = 0;
            assign {ulpi_data_out, ulpi_stp} = 0;
        end
        assign {touch_scl_low, touch_sda_low, touch_int_low, touch_reset_n} = 4'b0000;
        assign {lcd_dclk, lcd_de, lcd_hs, lcd_vs, lcd_bl, lcd_r, lcd_g, lcd_b} = 0;
        if (HDMI) begin : dvi
            primer_dvi #(.RAM_BITS(RAM_BITS)) video (
                .clk(clk), .reset(fabric_reset), .pixel_clk(pixel_clk),
                .native_base(native_base), .native_req(native_req), .native_line(native_line),
                .native_index(native_index), .native_valid(native_valid), .native_word(native_word),
                .fetch(fetch), .load(load), .row_start(row_start), .fetch_x(fetch_x),
                .guest_x(x), .guest_y(y), .guest_black(black),
                .pointer_x(pointer_x), .pointer_y(pointer_y), .pointer_shown(pointer_shown),
                .pointer_toggle(pointer_toggle),
                .tmds_blue(tmds_blue), .tmds_green(tmds_green), .tmds_red(tmds_red)
            );
        end else begin : no_video
            assign {fetch, load, row_start, x, y, fetch_x} = 0;
            assign {tmds_blue, tmds_green, tmds_red} = 0;
        end
    end endgenerate
    // The LCD, GPIO, interrupt, clock and SDRAM registers read back from one
    // shared RAM, and timer channels 3 and 4, which Grifo, Linux and NuttX
    // leave unused, are left out.
    wikireader_fabric #(
        .RAM_BITS(RAM_BITS), .NATIVE_WIDTH(HDMI && !PANEL ? 1024 : 0),
        .WIDE_FETCH(WIDE_FETCH), .PIPE_RAM_WRITE(PIPE_RAM_WRITE), .STOCK_BOOT(1), .GOWIN_RAM(GOWIN_RAM), .SD_DMA(SD_DMA), .SD_LINK(SD_LINK),
        .SHARED_REG_RAM(1), .PACK_BOOT_ROM(PACK_BOOT_ROM), .TIMER_CHANNELS(6'b100111), .CLOCK_HZ(CLOCK_HZ), .TIMER_HZ(TIMER_HZ),
        .ETHERNET(ETHERNET)
    ) soc (
        .clk(clk), .reset_n(guest_reset_n), .reset(fabric_reset), .led_n(led_n), .power_off(power_off),
        .native_base(native_base), .native_req(native_req), .native_line(native_line),
        .native_index(native_index), .native_valid(native_valid), .native_word(native_word),
        .scan_fetch(fetch), .scan_load(load), .scan_row_start(row_start),
        .scan_fetch_x(fetch_x), .scan_x(x), .scan_y(y), .scan_black(black),
        .buttons(guest_buttons), .uart_rx(uart_rx), .touch_rx(guest_touch_rx), .uart_tx(uart_tx),
        .sd_miso(sd_miso), .sd_clk(sd_clk), .sd_mosi(sd_mosi), .sd_cs_n(sd_cs_n),
        .ps2_valid(1'b0), .ps2_byte(8'h00),
        .eth_clk(eth_clk), .eth_crs_dv(eth_crs_dv), .eth_rx_er(eth_rx_er),
        .eth_mdio_in(eth_mdio_in), .eth_rxd(eth_rxd), .eth_tx_en(eth_tx_en),
        .eth_mdc(eth_mdc), .eth_mdio_out(eth_mdio_out),
        .eth_mdio_drive(eth_mdio_drive), .eth_txd(eth_txd),
        .sd_link_strobe(sd_link_strobe), .sd_link_tx(sd_link_tx),
        .sd_link_ready(sd_link_ready), .sd_link_rx(sd_link_rx),
        .ext_i_req(i_req), .ext_i_addr(i_addr), .ext_i_ready(i_ready), .ext_i_rdata(i_rdata), .ext_i_upper(i_upper),
        .ext_d_valid(d_valid), .ext_d_write(d_write), .ext_d_addr(d_addr), .ext_d_size(d_size),
        .ext_d_wdata(d_wdata), .ext_d_busy(d_busy), .ext_d_store_busy(d_store_busy), .ext_d_ready(d_ready), .ext_d_early(1'b0), .ext_d_rdata(d_rdata),
        .ext_v_req(v_req), .ext_v_line(v_line), .ext_v_base(v_base), .ext_v_valid(v_valid), .ext_v_index(v_index), .ext_v_word(v_word),
        .retire_valid(retire_valid), .retire_pc(retire_pc)
    );
    primer_ddr3_cache #(.LINE_BITS(RAM_BITS-4), .INDEX_BITS(CACHE_INDEX_BITS), .GOWIN_RAM(GOWIN_RAM),
                        .SAME_CLOCK(SAME_CLOCK), .LINE_TRANSFERS(0)) cache (
        .reset_n(guest_reset_n), .cpu_clk(clk),
        .i_req(i_req), .i_addr(i_addr), .i_ready(i_ready), .i_rdata(i_rdata), .i_upper(i_upper),
        .d_window(1'b0), .window_data(128'b0), .window_lanes(16'b0), .window_result(),
        .d_copy(1'b0), .d_store_ready(),
        .d_valid(d_valid), .d_write(d_write), .d_addr(d_addr), .d_size(d_size),
        .d_wdata(d_wdata), .d_busy(d_busy), .d_store_busy(d_store_busy), .d_ready(cache_d_ready), .d_rdata(cache_d_rdata),
        .v_req((PANEL || HDMI) && v_req), .v_line(v_line), .v_base(v_base), .v_valid(v_valid), .v_index(v_index), .v_word(v_word),
        .stream_line(), .stream_hit(1'b0), .stream_data(128'b0), .stream_taken(),
        .app_clk(app_clk), .app_calibrated(app_calibrated),
        .app_cmd_ready(app_cmd_ready), .app_wr_ready(app_wr_ready), .app_cmd_en(app_cmd_en),
        .app_wr_en(app_wr_en), .app_cmd(app_cmd), .app_addr(app_addr), .app_line(),
        .app_wdata(app_wdata), .app_mask(app_mask), .app_rd_valid(app_rd_valid),
        .app_rdata(app_rdata)
    );
endmodule
