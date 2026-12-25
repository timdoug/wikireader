// Fit harness for c33_core alone: every core input comes from a register in
// a shift chain fed by one pin, and every output except the retirement trace
// is registered and folded into one pin, so all core paths are timed
// register to register.
module core_fit (
    input  wire clk,
    input  wire reset,
    input  wire sin,
    output reg  sout
);
    localparam N = 66;
    reg [N-1:0] in_q;
    always @(posedge clk) in_q <= {in_q[N-2:0], sin};

    wire        i_req, d_req, d_write, irq_ack, sleeping, fault;
    wire [31:0] i_addr, d_addr, d_wdata;
    wire [1:0]  d_size;
    wire        retire_valid;
    wire [31:0] retire_pc;
    wire [15:0] retire_insn;

    c33_core core (
        .clk(clk), .reset(reset),
        .i_req(i_req), .i_addr(i_addr), .i_hint(), .i_ready(in_q[0]), .i_rdata(in_q[16:1]),
        .d_req(d_req), .d_write(d_write), .d_addr(d_addr), .d_size(d_size),
        .d_wdata(d_wdata), .d_busy(in_q[17]), .d_ready(in_q[18]), .d_rdata(in_q[50:19]),
        .irq_valid(in_q[51]), .irq_vector(in_q[59:52]), .irq_level(in_q[63:60]),
        .irq_ack(irq_ack), .nmi(in_q[64]), .wake(in_q[65]),
        .sleeping(sleeping), .fault(fault),
        .retire_valid(retire_valid), .retire_pc(retire_pc), .retire_insn(retire_insn),
        .snoop(29'b0), .d_early(1'b0),
        .extended(1'b0), .i_fault(1'b0), .i_cause(4'd0), .d_fault(1'b0), .d_cause(4'd0),
        .d_xlat_ok(1'b1), .d_paddr(32'd0), .mem_idle(1'b1)
    );

    reg [103:0] out_q;
    always @(posedge clk) begin
        out_q <= {i_req, i_addr, d_req, d_write, d_addr, d_size, d_wdata, irq_ack, sleeping, fault};
        sout <= ^out_q;
    end
endmodule
