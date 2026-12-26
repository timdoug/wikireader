// A PS/2 keyboard port for the guest, in the register layout of the Altera
// University Program PS/2 core that the altera_ps2 serio driver of Linux
// reads.
//
//   word 0, read    bits 31:16 the bytes waiting, bit 15 set while a byte
//                   waits, bits 7:0 the oldest byte; the read removes it
//   word 0, write   a command byte for the keyboard
//   word 1          bit 0 enables the interrupt request, and bit 8 reads
//                   the request
//
// rx_valid marks a byte from the keyboard on rx_byte. A byte that arrives
// while the queue is full is lost. request stays high while the enable is
// set and a byte waits. interrupt is high for the first clock of a request:
// the cause of a port input interrupt, whose flag a handler clears before
// reading the queue until it is empty.
//
// Commands are answered here and aren't sent to the keyboard. Each written
// byte is answered with an ACK (0xfa). The ID of a scan code set 2
// keyboard (0xab, 0x83) follows the ACK of a read ID command (0xf2), and a
// passed self-test (0xaa) follows the ACK of a reset (0xff). An echo
// (0xee) is answered with an echo alone.
module wikireader_ps2_port #(
    // The queue holds 2**DEPTH_BITS bytes. The read ID answer takes three.
    parameter integer DEPTH_BITS = 2
) (
    input  wire        clk, reset,
    input  wire        access, write,
    input  wire        word,
    input  wire [7:0]  wdata,
    output wire [31:0] rdata,
    input  wire        rx_valid,
    input  wire [7:0]  rx_byte,
    output wire        request,
    output wire        interrupt
);
    localparam integer DEPTH = 1 << DEPTH_BITS;
    reg [7:0] queue [0:DEPTH-1];
    reg [DEPTH_BITS-1:0] head, tail;
    reg [DEPTH_BITS:0] count;
    reg enable, requested;
    // Answer bytes still to enter the queue, the next one in bits 7:0.
    reg [23:0] answer;
    reg [1:0] answers;

    wire waiting = count != 0;
    wire full = count[DEPTH_BITS];
    wire pop = access && !write && !word && waiting;
    // A keyboard byte enters ahead of an answer byte.
    wire push_answer = !rx_valid && answers != 0 && !full;
    wire push = (rx_valid && !full) || push_answer;

    assign request = enable && waiting;
    assign interrupt = request && !requested;
    assign rdata = word ? {23'b0, request, 7'b0, enable} :
                          {{(15 - DEPTH_BITS){1'b0}}, count, waiting, 7'b0, queue[head]};

    always @(posedge clk) begin
        if (push)
            queue[tail] <= rx_valid ? rx_byte : answer[7:0];
    end

    always @(posedge clk) begin
        if (push)
            tail <= tail + 1'b1;
        if (pop)
            head <= head + 1'b1;
        count <= count + {{DEPTH_BITS{1'b0}}, push} - {{DEPTH_BITS{1'b0}}, pop};
        requested <= request;
        if (push_answer) begin
            answer <= {8'h00, answer[23:8]};
            answers <= answers - 1'b1;
        end
        if (access && write) begin
            if (word) begin
                enable <= wdata[0];
            end else begin
                case (wdata)
                    8'hf2: begin answer <= 24'h83abfa; answers <= 2'd3; end
                    8'hff: begin answer <= 24'h00aafa; answers <= 2'd2; end
                    8'hee: begin answer <= 24'h0000ee; answers <= 2'd1; end
                    default: begin answer <= 24'h0000fa; answers <= 2'd1; end
                endcase
            end
        end
        if (reset) begin
            head <= 0;
            tail <= 0;
            count <= 0;
            enable <= 0;
            requested <= 0;
            answers <= 0;
        end
    end
endmodule
