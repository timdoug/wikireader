// One outstanding C33 access on the Gowin x16, 1:4, BL8 application port.
module primer_ddr3_bridge (
    input  wire         reset_n,
    input  wire         cpu_clk,
    input  wire         cpu_valid, cpu_write,
    input  wire [24:0]  cpu_addr,
    input  wire [1:0]   cpu_size,
    input  wire [31:0]  cpu_wdata,
    output wire         cpu_ready,
    output wire [31:0]  cpu_rdata,

    input  wire         app_clk, app_calibrated,
    input  wire         app_cmd_ready, app_wr_ready,
    output wire         app_cmd_en, app_wr_en,
    output wire [2:0]   app_cmd,
    output wire [27:0]  app_addr,
    output wire [127:0] app_wdata,
    output wire [15:0]  app_mask,
    input  wire         app_rd_valid,
    input  wire [127:0] app_rdata
);
    reg cpu_busy, request, response;
    (* async_reg = "true" *) reg [1:0] request_sync, response_sync;
    (* async_reg = "true" *) reg [1:0] cpu_reset_pipe, app_reset_pipe;
    reg [24:0] mailbox_addr;
    reg [1:0] mailbox_size;
    reg mailbox_write;
    reg [31:0] mailbox_wdata, mailbox_rdata;
    wire cpu_reset = cpu_reset_pipe[1], app_reset = app_reset_pipe[1];

    always @(posedge cpu_clk or negedge reset_n)
        if (!reset_n) cpu_reset_pipe <= 2'b11;
        else cpu_reset_pipe <= {cpu_reset_pipe[0], 1'b0};

    always @(posedge app_clk or negedge reset_n)
        if (!reset_n) app_reset_pipe <= 2'b11;
        else app_reset_pipe <= {app_reset_pipe[0], 1'b0};

    // The source leaves each payload stable through the opposite domain's
    // two synchronizer stages and until the receiver consumes it.
    assign cpu_ready = cpu_busy && (response_sync[1] == request) && !cpu_reset;
    assign cpu_rdata = mailbox_rdata;

    always @(posedge cpu_clk) begin
        if (cpu_reset) begin
            request <= 0;
            response_sync <= 0;
            cpu_busy <= 0;
        end else begin
            response_sync <= {response_sync[0], response};
            if (cpu_ready)
                cpu_busy <= 0;
            else if (cpu_valid && !cpu_busy) begin
                mailbox_addr <= cpu_addr;
                mailbox_size <= cpu_size;
                mailbox_write <= cpu_write;
                mailbox_wdata <= cpu_wdata;
                request <= !request;
                cpu_busy <= 1;
            end
        end
    end

    localparam WAIT_REQUEST = 2'd0, SEND_COMMAND = 2'd1, WAIT_READ = 2'd2;
    reg [1:0] state;
    reg [24:0] address;
    reg writing;
    reg [1:0] size;
    reg [31:0] writing_data;
    wire [6:0] bit_shift = {address[3:0], 3'b000};
    wire [15:0] byte_enable = size == 0 ? 16'h0001 : size == 1 ? 16'h0003 : 16'h000f;
    wire [31:0] shifted_read = 32'(app_rdata >> bit_shift);
    wire [31:0] read_mask = size == 0 ? 32'hff : size == 1 ? 32'hffff : 32'hffffffff;

    // The IP takes rank, bank, row, and x16 column fields. The 1 Gbit chip
    // has 13 row bits. Put each 16 MiB half in its own bank and keep A13 low.
    // The three low column bits align each BL8 burst.
    assign app_addr = {3'b0, address[24], 1'b0, address[23:4], 3'b0};
    assign app_cmd = writing ? 3'b000 : 3'b001;
    assign app_cmd_en = state == SEND_COMMAND && app_calibrated && app_cmd_ready &&
                        (!writing || app_wr_ready) && !app_reset;
    assign app_wr_en = app_cmd_en && writing;
    assign app_wdata = {96'b0, writing_data} << bit_shift;
    assign app_mask = ~(byte_enable << address[3:0]);

    always @(posedge app_clk) begin
        if (app_reset) begin
            request_sync <= 0;
            response <= 0;
            state <= WAIT_REQUEST;
        end else begin
            request_sync <= {request_sync[0], request};
            case (state)
                WAIT_REQUEST: if (request_sync[1] != response) begin
                    address <= mailbox_addr;
                    size <= mailbox_size;
                    writing <= mailbox_write;
                    writing_data <= mailbox_wdata;
                    state <= SEND_COMMAND;
                end
                SEND_COMMAND: if (app_cmd_en) begin
                    if (writing) begin
                        response <= request_sync[1];
                        state <= WAIT_REQUEST;
                    end else
                        state <= WAIT_READ;
                end
                WAIT_READ: if (app_rd_valid) begin
                    mailbox_rdata <= shifted_read & read_mask;
                    response <= request_sync[1];
                    state <= WAIT_REQUEST;
                end
                default: state <= WAIT_REQUEST;
            endcase
        end
    end
endmodule
