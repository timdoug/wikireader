// The cache's DDR3 application port on an AXI4 master, for the Zynq
// UltraScale+ S_AXI_HP ports into the PS DDR.
//
// Each command moves one 16-byte cache line in a single 128-bit beat. The
// guest RAM is a physically contiguous buffer at ram_base, which the ARM
// sets before releasing the CPU. A write is posted. A read is issued only
// after every outstanding write has its response, because AXI orders reads
// and writes independently and a read must return the data of the cache's
// earlier stores.
module kv260_app_axi #(
    parameter integer ADDR_BITS = 49
) (
    input  wire                 clk, reset,
    input  wire [63:0]          ram_base,

    // Application port from primer_ddr3_cache.
    output wire                 app_cmd_ready, app_wr_ready,
    input  wire                 app_cmd_en, app_wr_en,
    input  wire [2:0]           app_cmd,
    input  wire [27:0]          app_addr,
    input  wire [127:0]         app_wdata,
    input  wire [15:0]          app_mask,
    output reg                  app_rd_valid,
    output reg  [127:0]         app_rdata,

    output reg  [ADDR_BITS-1:0] m_axi_awaddr,
    output wire [7:0]           m_axi_awlen,
    output wire [2:0]           m_axi_awsize,
    output wire [1:0]           m_axi_awburst,
    output wire [3:0]           m_axi_awcache,
    output wire [2:0]           m_axi_awprot,
    output reg                  m_axi_awvalid,
    input  wire                 m_axi_awready,
    output reg  [127:0]         m_axi_wdata,
    output reg  [15:0]          m_axi_wstrb,
    output wire                 m_axi_wlast,
    output reg                  m_axi_wvalid,
    input  wire                 m_axi_wready,
    input  wire [1:0]           m_axi_bresp,
    input  wire                 m_axi_bvalid,
    output wire                 m_axi_bready,
    output reg  [ADDR_BITS-1:0] m_axi_araddr,
    output wire [7:0]           m_axi_arlen,
    output wire [2:0]           m_axi_arsize,
    output wire [1:0]           m_axi_arburst,
    output wire [3:0]           m_axi_arcache,
    output wire [2:0]           m_axi_arprot,
    output reg                  m_axi_arvalid,
    input  wire                 m_axi_arready,
    input  wire [127:0]         m_axi_rdata,
    input  wire [1:0]           m_axi_rresp,
    input  wire                 m_axi_rlast,
    input  wire                 m_axi_rvalid,
    output wire                 m_axi_rready,

    output reg  [31:0]          errors
);
    assign m_axi_awlen = 0;
    assign m_axi_arlen = 0;
    assign m_axi_awsize = 3'd4;
    assign m_axi_arsize = 3'd4;
    assign m_axi_awburst = 2'b01;
    assign m_axi_arburst = 2'b01;
    assign m_axi_awcache = 4'b0011;
    assign m_axi_arcache = 4'b0011;
    assign m_axi_awprot = 3'b010;
    assign m_axi_arprot = 3'b010;
    assign m_axi_wlast = 1'b1;
    assign m_axi_bready = 1'b1;
    assign m_axi_rready = 1'b1;

    // The cache addresses x16 DDR3 columns: the line number sits above
    // three column bits, with the 16 MiB half in a bank bit.
    wire [20:0] line = {app_addr[24], app_addr[22:3]};
    wire [63:0] address = ram_base + {39'b0, line, 4'b0};

    reg read_wanted, read_waiting;
    reg [7:0] writes_out;
    wire idle = !m_axi_awvalid && !m_axi_wvalid && !read_wanted && !read_waiting;
    assign app_cmd_ready = idle;
    assign app_wr_ready = idle;
    wire write_done = m_axi_bvalid;

    always @(posedge clk) begin
        app_rd_valid <= 0;
        if (reset) begin
            m_axi_awvalid <= 0;
            m_axi_wvalid <= 0;
            m_axi_arvalid <= 0;
            read_wanted <= 0;
            read_waiting <= 0;
            writes_out <= 0;
            errors <= 0;
        end else begin
            if (m_axi_awvalid && m_axi_awready)
                m_axi_awvalid <= 0;
            if (m_axi_wvalid && m_axi_wready)
                m_axi_wvalid <= 0;
            writes_out <= writes_out + (app_cmd_en && app_cmd == 3'b000) - write_done;
            if (app_cmd_en) begin
                if (app_cmd == 3'b000) begin
                    m_axi_awaddr <= address[ADDR_BITS-1:0];
                    m_axi_awvalid <= 1;
                    m_axi_wdata <= app_wdata;
                    m_axi_wstrb <= ~app_mask;
                    m_axi_wvalid <= 1;
                end else begin
                    m_axi_araddr <= address[ADDR_BITS-1:0];
                    read_wanted <= 1;
                end
            end
            if (read_wanted && !m_axi_arvalid && writes_out == 0 && !write_done) begin
                m_axi_arvalid <= 1;
            end
            if (m_axi_arvalid && m_axi_arready) begin
                m_axi_arvalid <= 0;
                read_wanted <= 0;
                read_waiting <= 1;
            end
            if (read_waiting && m_axi_rvalid) begin
                app_rd_valid <= 1;
                app_rdata <= m_axi_rdata;
                read_waiting <= 0;
            end
            if ((m_axi_bvalid && m_axi_bresp[1]) || (m_axi_rvalid && m_axi_rresp[1]))
                errors <= errors + 1'b1;
        end
    end
endmodule
