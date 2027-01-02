// Double-buffered monochrome scanout for both FPGA video outputs. A byte
// holds eight pixels, black first when bit 7 is set. Two full rows fit in
// the same block RAM as the original two 240-bit rows.
//
// The pixel side requests the next row at the start of this one. Row 0
// starts on the last blank line. The toggle crosses to the memory clock
// after the row number settles, as in the classic scanner. The four 32-byte
// reads use the existing display port and leave the CPU caches alone.
module wikireader_video_rows #(
    parameter integer RAM_BITS = 25,
    parameter integer HEIGHT = 768,
    parameter integer TOTAL = 806
) (
    input  wire        clk, reset, pclk, preset,
    input  wire [10:0] h, v,
    input  wire        store, black,
    input  wire [8:0]  store_addr, read_addr,
    input  wire [RAM_BITS-7:0] native_base, // enable and RAM offset in 128-byte rows
    output reg         native_req,
    output wire [RAM_BITS-5:0] native_line,
    output wire [2:0]  native_index,
    input  wire [1:0]  native_valid,
    input  wire [31:0] native_word,
    output reg         wide,
    output wire        pixel_black
);
    reg [1:0] mode_sync;
    reg toggle;
    reg [9:0] row;
    always @(posedge pclk) begin
        mode_sync <= {mode_sync[0], native_base[RAM_BITS-7]};
        if (h == 0 && v == 11'(TOTAL - 2))
            wide <= mode_sync[1];
        if (wide && h == 0 && (v == 11'(TOTAL - 1) || v < 11'(HEIGHT - 1))) begin
            toggle <= !toggle;
            row <= v == 11'(TOTAL - 1) ? 10'd0 : v[9:0] + 10'd1;
        end
        if (preset) begin
            wide <= 0;
            toggle <= 0;
            mode_sync <= 0;
        end
    end

    reg [2:0] sync;
    reg [RAM_BITS-8:0] address;
    reg [7:0] pos;
    reg busy;
    // Request clears the previous pair's valid flags on its trailing edge.
    // Both SDRAM's falling-edge read and DDR3's combinational read return
    // the indexed word by the next rising edge.
    wire copy = busy && !native_req && &native_valid;
    assign native_line = {address, pos[6:5], 1'b0};
    assign native_index = pos[4:2];
    always @(posedge clk) begin
        sync <= {sync[1:0], toggle};
        native_req <= 0;
        if (sync[2] != sync[1]) begin
            address <= native_base[RAM_BITS-8:0] + (RAM_BITS-7)'(row);
            pos <= {row[0], 7'b0};
            busy <= 1;
            native_req <= 1;
        end else if (copy) begin
            pos <= pos + 8'd1;
            if (&pos[6:0])
                busy <= 0;
            else if (&pos[4:0])
                native_req <= 1;
        end
        if (!native_base[RAM_BITS-7] || reset) begin
            busy <= 0;
            native_req <= 0;
        end
        if (reset)
            sync <= 0;
    end

    // Pack the classic scanner's serial dots in the same bit order as D1.
    reg [7:0] dots;
    wire [7:0] classic_addr = {store_addr[8], 2'b00, store_addr[7:3]};

    // SDRAM returns native_word on the falling edge. Select just the
    // halfword in that half cycle. The byte and mode selects then get a
    // full clock before the row RAM write. Delay both modes together so
    // copy still wins a simultaneous write during a mode change.
    reg [15:0] half_q;
    reg [7:0] addr_q;
    reg write_q, copy_q;
    always @(posedge clk) begin
        if (store)
            dots <= {dots[6:0], black};
        half_q <= pos[1] ? native_word[31:16] : native_word[15:0];
        addr_q <= copy ? pos : classic_addr;
        copy_q <= copy;
        write_q <= !reset && (copy || (store && &store_addr[2:0]));
    end
    wire [7:0] byte_data = addr_q[0] ? half_q[15:8] : half_q[7:0];
    (* ram_style = "block" *) reg [7:0] line [0:255];
    always @(posedge clk)
        if (write_q)
            line[addr_q] <= copy_q ? byte_data : dots;

    reg [7:0] data;
    reg [2:0] bit_index;
    always @(posedge pclk) begin
        data <= line[wide ? {v[0], h[9:3]} : {read_addr[8], 2'b00, read_addr[7:3]}];
        bit_index <= wide ? h[2:0] : read_addr[2:0];
    end
    assign pixel_black = data[~bit_index];
endmodule
