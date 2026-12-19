// Adapt the cache's single outstanding line request to a DDR3 BL8 burst.
module primer_open_ddr3 (
    input wire clk, reset_n,
    output wire app_clk, memory_locked,
    output wire app_calibrated,
    input wire app_cmd_en, app_wr_en,
    input wire [2:0] app_cmd,
    input wire [27:0] app_addr,
    input wire [127:0] app_wdata,
    input wire [15:0] app_mask,
    output wire app_cmd_ready, app_wr_ready,
    output wire [127:0] app_rdata,
    output wire app_rd_valid,
    output wire [12:0] ddr_addr,
    output wire [2:0] ddr_bank,
    output wire ddr_cs, ddr_ras, ddr_cas, ddr_we, ddr_ck, ddr_ck_n,
    output wire ddr_cke, ddr_odt, ddr_reset_n,
    output wire [1:0] ddr_dm,
    inout wire [15:0] ddr_dq,
    inout wire [1:0] ddr_dqs, ddr_dqs_n
);
    wire clk_x2;
    gw2a_rpll #(.FCLKIN("27"), .IDIV_SEL(3), .FBDIV_SEL(28),
        .ODIV_SEL(4), .DYN_SDIV_SEL(2)) mem_pll (
        .clkin(clk), .reset(!reset_n), .clkout(clk_x2), .clockp(), .clockd(app_clk), .lock(memory_locked)
    );

    wire running = reset_n && memory_locked;
    reg [1:0] reset_pipe;
    always @(posedge app_clk or negedge running)
        if (!running) reset_pipe <= 2'b11;
        else reset_pipe <= {reset_pipe[0], 1'b0};
    wire reset = reset_pipe[1];

    wire rst_n, cke, cs_n, ras_n, cas_n, we_n, odt, align, calibrated;
    wire [2:0] bank;
    wire [12:0] addr;
    wire wstb, wren, rden, valid, last;
    wire [3:0] enables;
    wire [31:0] wdata, rdata;
    primer_open_ddr3_controller #(.REFRESH_CYCLES(760)) controller (.*);

    // CK leaves through an IODELAY of CK_DELAY steps. On the Dock the memory
    // test passes from 0 to 48 steps. Without the IODELAY, the last write
    // beats of a burst are lost, and from 56 steps the read calibration
    // does not finish.
    gw2a_ddr3_phy #(.ADDR_BITS(13), .WR_PREFETCH(0), .WRITE_DELAY(2'b01),
        .CLOCK_SHIFT(2'b11), .CK_DELAY(7'd24)) phy (
        .clock(app_clk), .reset(reset), .clk_ddr(clk_x2),
        .dfi_rst_ni(rst_n), .dfi_cke_i(cke), .dfi_cs_ni(cs_n), .dfi_odt_i(odt),
        .dfi_ras_ni(ras_n), .dfi_cas_ni(cas_n), .dfi_we_ni(we_n),
        .dfi_bank_i(bank), .dfi_addr_i(addr), .dfi_align_i(align),
        .dfi_calib_o(calibrated), .dfi_shift_o(), .dfi_wstb_i(wstb), .dfi_wren_i(wren),
        .dfi_mask_i(enables), .dfi_data_i(wdata), .dfi_rden_i(rden),
        .dfi_rvld_o(valid), .dfi_last_o(last), .dfi_data_o(rdata),
        .ddr_ck_po(ddr_ck), .ddr_ck_no(ddr_ck_n), .ddr_rst_no(ddr_reset_n),
        .ddr_cke_o(ddr_cke), .ddr_cs_no(ddr_cs), .ddr_ras_no(ddr_ras),
        .ddr_cas_no(ddr_cas), .ddr_we_no(ddr_we), .ddr_odt_o(ddr_odt),
        .ddr_ba_o(ddr_bank), .ddr_a_o(ddr_addr), .ddr_dm_o(ddr_dm),
        .ddr_dqs_pio(ddr_dqs), .ddr_dqs_nio(ddr_dqs_n), .ddr_dq_io(ddr_dq)
    );
endmodule

module primer_open_ddr3_controller #(parameter REFRESH_CYCLES = 760) (
    input wire app_clk, reset,
    output reg app_calibrated, app_rd_valid,
    input wire app_cmd_en, app_wr_en,
    input wire [2:0] app_cmd,
    input wire [27:0] app_addr,
    input wire [127:0] app_wdata,
    input wire [15:0] app_mask,
    output wire app_cmd_ready, app_wr_ready,
    output wire [127:0] app_rdata,
    output wire rst_n, cke, cs_n, ras_n, cas_n, we_n, odt, align,
    input wire calibrated,
    output wire [2:0] bank,
    output wire [12:0] addr,
    output wire wstb, wren, rden,
    input wire valid, last,
    output wire [3:0] enables,
    output wire [31:0] wdata,
    input wire [31:0] rdata
);
    wire cfg_run, cfg_req, cfg_ready, refresh, ddl_req, ddl_ready;
    wire [2:0] cfg_cmd, cfg_bank, ddl_cmd, ddl_bank;
    wire [12:0] cfg_addr, ddl_addr;
    wire write_ack, read_ack, write_beat, read_beat;
    wire [31:0] read_data;

    localparam IDLE = 0, WRITE_REQ = 1, READ_REQ = 2, WRITING = 3, READING = 4;
    reg [2:0] state;
    reg [1:0] beat;
    reg [25:0] word_addr;
    reg [127:0] line;
    reg [15:0] mask;
    assign app_rdata = line;
    assign app_cmd_ready = app_calibrated && state == IDLE;
    assign app_wr_ready = app_cmd_ready;

    // The last training READ still has data in the PHY when cfg_run rises.
    // Wait through its CAS latency, four data beats and receive pipeline.
    reg [3:0] settle;
    always @(posedge app_clk) begin
        if (reset || !cfg_run) settle <= 0;
        else if (!(&settle)) settle <= settle + 1'b1;
        app_calibrated <= !reset && cfg_run && (&settle);
        app_rd_valid <= 0;
        if (reset) begin
            state <= IDLE;
            beat <= 0;
        end else case (state)
            IDLE: if (app_cmd_ready && app_cmd_en) begin
                // The vendor app address has an unused row bit at bit 23.
                word_addr <= {2'b0, app_addr[24], app_addr[22:0]};
                if (app_cmd == 3'b001) state <= READ_REQ;
                else if (app_cmd == 3'b000 && app_wr_en) begin
                    line <= app_wdata;
                    mask <= ~app_mask;
                    state <= WRITE_REQ;
                end
            end
            WRITE_REQ: if (write_ack) state <= WRITING;
            READ_REQ: if (read_ack) state <= READING;
            WRITING: if (write_beat) begin
                line <= {32'b0, line[127:32]};
                mask <= {4'b0, mask[15:4]};
                beat <= beat + 1'b1;
                if (beat == 3) state <= IDLE;
            end
            READING: if (read_beat) begin
                line <= {read_data, line[127:32]};
                beat <= beat + 1'b1;
                if (beat == 3) begin
                    state <= IDLE;
                    app_rd_valid <= 1;
                end
            end
        endcase
    end

    ddr3_fsm #(.ADDRS(26)) scheduler (
        .arst_n(!reset), .clock(app_clk), .reset(!app_calibrated),
        .mem_wrreq_i(state == WRITE_REQ), .mem_wrlst_i(1'b1), .mem_wrack_o(write_ack),
        .mem_wrerr_o(), .mem_wrtid_i(4'b0), .mem_wradr_i(word_addr),
        .mem_rdreq_i(state == READ_REQ), .mem_rdlst_i(1'b1), .mem_rdack_o(read_ack),
        .mem_rderr_o(), .mem_rdtid_i(4'b0), .mem_rdadr_i(word_addr),
        .cfg_req_i(cfg_req), .cfg_rdy_o(cfg_ready), .cfg_cmd_i(cfg_cmd),
        .cfg_ba_i(cfg_bank), .cfg_adr_i(cfg_addr), .ddl_ref_i(refresh),
        .ddl_req_o(ddl_req), .ddl_seq_o(), .ddl_rdy_i(ddl_ready),
        .ddl_cmd_o(ddl_cmd), .ddl_ba_o(ddl_bank), .ddl_adr_o(ddl_addr)
    );

    ddr3_ddl #(.DDR_ROW_BITS(13), .PHY_WR_DELAY(3), .PHY_RD_DELAY(2),
        .WR_PREFETCH(0), .LOW_LATENCY(1), .DFI_DQ_WIDTH(32), .DFI_DM_WIDTH(4)) timing (
        .clock(app_clk), .reset(reset), .ddr_cke_i(cke), .ddr_cs_ni(cs_n),
        .ctl_seq_i(1'b0), .ctl_req_i(ddl_req), .ctl_rdy_o(ddl_ready),
        .ctl_cmd_i(ddl_cmd), .ctl_ba_i(ddl_bank), .ctl_adr_i(ddl_addr),
        .mem_wvalid_i(state == WRITING), .mem_wready_o(write_beat),
        .mem_wlast_i(beat == 3), .mem_wrmask_i(mask[3:0]), .mem_wrdata_i(line[31:0]),
        .mem_rvalid_o(read_beat), .mem_rready_i(1'b1), .mem_rlast_o(), .mem_rddata_o(read_data),
        .dfi_ras_no(ras_n), .dfi_cas_no(cas_n), .dfi_we_no(we_n),
        .dfi_odt_o(), .dfi_bank_o(bank), .dfi_addr_o(addr), .dfi_wstb_o(wstb), .dfi_wren_o(wren),
        .dfi_mask_o(enables), .dfi_data_o(wdata), .dfi_rden_o(rden),
        .dfi_rvld_i(valid), .dfi_last_i(last), .dfi_data_i(rdata)
    );

    ddr3_cfg #(.REFRESH_CYCLES(REFRESH_CYCLES)) init_refresh (
        .clock(app_clk), .reset(reset), .dfi_rst_no(rst_n), .dfi_cke_o(cke),
        .dfi_cs_no(cs_n), .dfi_odt_o(odt), .dfi_align_o(align), .dfi_calib_i(calibrated),
        .ctl_req_o(cfg_req), .ctl_run_o(cfg_run),
        // Count a runtime refresh only when the scheduler issues REF on DFI.
        .ctl_rdy_i(cfg_run ? (!ras_n && !cas_n && we_n) : cfg_ready),
        .ctl_cmd_o(cfg_cmd), .ctl_ref_o(refresh), .ctl_ba_o(cfg_bank), .ctl_adr_o(cfg_addr)
    );

endmodule
