// S1C33E07 port register file and board pins used by flash, SD and the menu.
module wikireader_gpio #(
    parameter integer BUTTON_SAMPLE_BITS = 17,
    // Read registers back from a RAM outside the block, as in
    // wikireader_lcdc.
    parameter SHARED_STORAGE = 0,
    // The fabric can align the read with its other byte-addressed words.
    parameter WORD_READ = 0,
    // The fabric already shifted wdata into the addressed byte lanes.
    parameter WORD_WRITE = 0
) (
    input wire clk, reset, write,
    input wire [6:0] addr,
    input wire [1:0] size,
    input wire [31:0] wdata,
    output wire [31:0] rdata,
    output wire [3:0] storage_lanes,
    output wire [31:0] storage_wdata,
    input wire [31:0] storage_word,
    input wire [2:0] buttons,
    output wire flash_cs_n, sd_cs_n, sd_buffer,
    output wire key_event,
    // P63 driven high: the power-off request of Grifo, Linux and NuttX,
    // which cuts the supply on the WikiReader board.
    output wire power_off
);
    reg [7:0] port_regs [0:87];
    (* async_reg = "true" *) reg [2:0] buttons_meta, buttons_sync;
    reg [2:0] buttons_sample, buttons_stable;
    reg [BUTTON_SAMPLE_BITS-1:0] sample_count;
    reg key_was_matching;
    wire [7:0] port6 = {port_regs[12][7:3],
                       (buttons_stable & ~port_regs[13][2:0]) |
                       (port_regs[12][2:0] & port_regs[13][2:0])};
    wire key_matches = ((port6 ^ port_regs[7'h52]) & port_regs[7'h54]) == 0;
    assign key_event = port_regs[7'h50][2:0] == 3'd4 && key_was_matching && !key_matches;

    always @(posedge clk) begin
        if (reset) begin
            buttons_meta <= 0;
            buttons_sync <= 0;
            buttons_sample <= 0;
            buttons_stable <= 0;
            sample_count <= 0;
            key_was_matching <= 1;
        end else begin
            buttons_meta <= buttons;
            buttons_sync <= buttons_meta;
            sample_count <= sample_count + 1'b1;
            if (&sample_count) begin
                buttons_sample <= buttons_sync;
                if (buttons_sample == buttons_sync)
                    buttons_stable <= buttons_sync;
            end
            key_was_matching <= key_matches;
        end
    end

    function automatic [7:0] mask(input [6:0] a);
        if (a <= 7'h13) begin
            case (a)
                7'h06, 7'h07: mask = 8'h7f;
                7'h0e: mask = 8'h1f;
                7'h0f: mask = 0;
                7'h10, 7'h11: mask = 8'h3f;
                default: mask = 8'hff;
            endcase
        end else if (a >= 7'h20 && a <= 7'h33) begin
            case (a)
                7'h27: mask = 8'h3f;
                7'h2f: mask = 8'h03;
                7'h31: mask = 8'h0f;
                default: mask = 8'hff;
            endcase
        end else if (a >= 7'h40 && a <= 7'h47) begin
            mask = 8'hff;
        end else begin
            case (a)
                7'h50: mask = 8'h77;
                7'h52, 7'h54: mask = 8'h1f;
                7'h53, 7'h55: mask = 8'h0f;
                default: mask = 0;
            endcase
        end
    endfunction

    // Flip-flops hold the bytes that drive pins or the key comparison;
    // every byte is read back from the register RAM, and port 6 shows its
    // pins.
    function automatic [8*128-1:0] initial_bytes(input integer unused);
        integer n;
        for (n = 0; n < 128; n = n + 1)
            initial_bytes[8*n +: 8] = n == 10 ? 8'h05 : n == 12 ? 8'h38 :
                                      n == 42 ? 8'h80 : n == 66 || n == 67 ||
                                      n == 70 || n == 71 ? 8'hff : 8'h00;
    endfunction
    function automatic in_logic(input integer n);
        in_logic = n == 6 || n == 10 || n == 12 || n == 13 ||
                   n == 80 || n == 82 || n == 84;
    endfunction

    wire [6:0] base = {addr[6:2], 2'b0};
    wire [3:0] lanes = (size == 0 ? 4'b0001 : size == 1 ? 4'b0011 : 4'b1111) << addr[1:0];
    wire [31:0] data = (WORD_WRITE ? wdata : wdata << {addr[1:0], 3'b0}) &
                       {mask(base + 7'd3), mask(base + 7'd2), mask(base + 7'd1), mask(base)};
    wire [31:0] stored_word;
    assign storage_lanes = SHARED_STORAGE ? {4{write}} & lanes : 4'b0;
    assign storage_wdata = data;
    generate if (SHARED_STORAGE) begin : shared
        assign stored_word = storage_word;
    end else begin : local_ram
        wikireader_reg_ram #(.ADDR_BITS(5), .INITIAL(initial_bytes(0))) storage (
            .clk(clk), .reset(reset), .lanes({4{write}} & lanes),
            .waddr(addr[6:2]), .raddr(addr[6:2]), .wdata(data), .rdata(stored_word)
        );
    end endgenerate
    wire [31:0] word = {stored_word[31:8], base == 7'h0c ? port6 : stored_word[7:0]};
    assign rdata = WORD_READ ? word : word >> {addr[1:0], 3'b0};
    assign flash_cs_n = port_regs[10][2];
    assign sd_cs_n = port_regs[10][0];
    assign sd_buffer = ~port_regs[6][2] & port_regs[6][3];
    assign power_off = port_regs[13][3] && port_regs[12][3];

    genvar i;
    generate for (i = 0; i < 88; i = i + 1) begin : bytes
        localparam [7:0] INITIAL = i == 10 ? 8'h05 : i == 12 ? 8'h38 : 8'h00;
        if (in_logic(i)) begin : held
            always @(posedge clk) begin
                if (reset)
                    port_regs[i] <= INITIAL;
                else if (write && addr[6:2] == i[6:2] && lanes[i%4])
                    port_regs[i] <= data[(i%4)*8 +: 8];
            end
        end
    end endgenerate
endmodule
