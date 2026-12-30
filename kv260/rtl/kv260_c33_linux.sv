// The C33 Linux machine on the KV260's fabric (kv260/README.md, "The C33
// Linux machine"; kv260/MMU.md).
//
// The extended C33 core and the translation unit, with:
//
// - A0 RAM and the internal video RAM joined to area 0 at 0x00000000-
//   0x00004fff, and DSTRAM at 0x00084000-0x000847ff, in block RAM;
// - the S1C33E07 register blocks at 0x00300000 (kv260_linux_io.sv);
// - 0x00400000-0x004fffff forwarded to the ARM: the virtio-mmio devices and
//   the power register are served by the ARM-side daemon;
// - the boot ROM at 0x00c00000 (linux_boot.S);
// - up to 3 GiB of guest RAM at 0x10000000, through the first-level cache
//   (primer_ddr3_cache.sv) and the second-level cache (kv260_l2.sv) to the
//   PS DDR at ram_base or in mapped blocks. The size register sets how much: an access above
//   it reads as zero and a store there is dropped, so the core reaches only
//   the DDR the ARM set aside.
//
// The ARM reaches guest RAM through the window port, an AXI4 slave whose
// offset 0 is guest address 0x10000000. Window accesses take the
// first-level cache's data port between the core's, so the ARM reads and
// writes the same copy of guest RAM as the core.
//
// A forwarded access waits in a one-entry slot for the ARM. A store is
// answered at once and a load when the ARM writes the result; a later
// forwarded access waits for the slot to empty. A forwarded load holds the
// data port until the ARM answers it, so a window access made while one
// waits never completes. The ARM sets the hold bit of the control register
// before window accesses made outside the handling of a forwarded store:
// while the bit is set, a new forwarded access waits, and the ARM answers
// one already in the slot before it uses the window.
//
// The ARM's AXI4 register block, in the CPU clock domain:
//
//   0x0000  ID, "C33L"
//   0x0004  control: 0 run (core out of reset), 1 extended personality,
//           2 forward interrupt enable, 3 console interrupt enable,
//           4 stop interrupt enable, 5 hold forwarded accesses
//   0x0008  status: 0 sleeping, 1 unsupported instruction, 2 double fault,
//           3 console byte waiting, 4 forwarded access waiting, 5 console
//           input full, 6 console overflow
//   0x000c  entry point, read by the boot ROM
//   0x0010  device tree address, read by the boot ROM
//   0x0014  guest RAM physical address in the PS DDR, low word
//   0x0018  guest RAM physical address, high word
//   0x001c  interrupt lines: 0-3 port inputs 0-3, 4 key input 1
//   0x0020  console output: a read pops a byte, bit 8 set when one was waiting
//   0x0024  console input: a write sends a byte
//   0x0028  forwarded access: 31 waiting, 30 store, 29:28 size, 19:0
//           offset from 0x00400000
//   0x002c  forwarded store data
//   0x0030  forwarded access done: a write completes the access, and the
//           value written is the load result
//   0x0034  double fault record: return PC
//   0x0038  double fault record: PSR
//   0x003c  double fault record: address
//   0x0040  double fault record: 9:8 stage, 7:0 vector
//   0x0044  CPU clocks since run, low word
//   0x0048  nominal fabric frequency in Hz
//   0x004c  AXI error responses from the PS DDR
//   0x0050  guest RAM size in MiB, 16-3072 (2048 after reset)
//   0x0054  write-through range: offset in guest RAM of the first byte,
//           16-byte aligned (kv260_l2.sv)
//   0x0058  write-through range: offset of the byte after the last; the
//           range is empty after reset
//   0x005c  "MAP" in bits 31:8, bit 0 enables the block map. While
//           stopped, write 0 to start loading, 1 to enable a full map.
//   0x0060  append a 256 KiB block's DMA address bits 35:18 to the map.
//           A read returns the number of entries written (0-16384).
module kv260_c33_linux #(
    parameter integer CLOCK_HZ = 175000000,
    // The guest's MCLK, the 16-bit timers' rate.
    parameter integer TIMER_HZ = 60000000,
    parameter integer CACHE_INDEX_BITS = 13,
    parameter integer CORES = 1,
    parameter integer SMP_I_BITS = 11,
    parameter integer SMP_D_BITS = 10,
    parameter integer L2_SET_BITS = 13,
    // log2 of the depth of the store queue in the cluster.
    parameter integer SMP_QUEUE_BITS = 4,
    // Private cache lines in UltraRAM instead of block RAM.
    parameter integer SMP_I_ULTRA = 0,
    parameter integer SMP_D_ULTRA = 0,
    parameter integer ADDR_BITS = 49
) (
    input  wire                 clk,
    input  wire                 resetn,
    output wire                 irq,

    // The 32-bit control registers on the 128-bit ARM port.
    input  wire [15:0]          s_axi_awaddr,
    input  wire [7:0]           s_axi_awlen,
    input  wire [2:0]           s_axi_awsize,
    input  wire [1:0]           s_axi_awburst,
    input  wire                 s_axi_awvalid,
    output reg                  s_axi_awready,
    input  wire [127:0]         s_axi_wdata,
    input  wire [15:0]          s_axi_wstrb,
    input  wire                 s_axi_wlast,
    input  wire                 s_axi_wvalid,
    output wire                 s_axi_wready,
    output wire [1:0]           s_axi_bresp,
    output wire                 s_axi_bvalid,
    input  wire                 s_axi_bready,
    input  wire [15:0]          s_axi_araddr,
    input  wire [7:0]           s_axi_arlen,
    input  wire [2:0]           s_axi_arsize,
    input  wire [1:0]           s_axi_arburst,
    input  wire                 s_axi_arvalid,
    output reg                  s_axi_arready,
    output reg  [127:0]         s_axi_rdata,
    output wire [1:0]           s_axi_rresp,
    output wire                 s_axi_rlast,
    output wire                 s_axi_rvalid,
    input  wire                 s_axi_rready,

    // The guest RAM window, one 128-bit cache access per AXI beat.
    input  wire [31:0]          g_axi_awaddr,
    input  wire [7:0]           g_axi_awlen,
    input  wire [2:0]           g_axi_awsize,
    input  wire [1:0]           g_axi_awburst,
    input  wire                 g_axi_awvalid,
    output reg                  g_axi_awready,
    input  wire [127:0]         g_axi_wdata,
    input  wire [15:0]          g_axi_wstrb,
    input  wire                 g_axi_wlast,
    input  wire                 g_axi_wvalid,
    output wire                 g_axi_wready,
    output wire [1:0]           g_axi_bresp,
    output wire                 g_axi_bvalid,
    input  wire                 g_axi_bready,
    input  wire [31:0]          g_axi_araddr,
    input  wire [7:0]           g_axi_arlen,
    input  wire [2:0]           g_axi_arsize,
    input  wire [1:0]           g_axi_arburst,
    input  wire                 g_axi_arvalid,
    output reg                  g_axi_arready,
    output wire [127:0]         g_axi_rdata,
    output wire [1:0]           g_axi_rresp,
    output wire                 g_axi_rlast,
    output wire                 g_axi_rvalid,
    input  wire                 g_axi_rready,

    output wire [ADDR_BITS-1:0] m_axi_awaddr,
    output wire [7:0]           m_axi_awlen,
    output wire [2:0]           m_axi_awsize,
    output wire [1:0]           m_axi_awburst,
    output wire [3:0]           m_axi_awcache,
    output wire [2:0]           m_axi_awprot,
    output wire                 m_axi_awvalid,
    input  wire                 m_axi_awready,
    output wire [127:0]         m_axi_wdata,
    output wire [15:0]          m_axi_wstrb,
    output wire                 m_axi_wlast,
    output wire                 m_axi_wvalid,
    input  wire                 m_axi_wready,
    input  wire [1:0]           m_axi_bresp,
    input  wire                 m_axi_bvalid,
    output wire                 m_axi_bready,
    output wire [ADDR_BITS-1:0] m_axi_araddr,
    output wire [7:0]           m_axi_arlen,
    output wire [2:0]           m_axi_arsize,
    output wire [1:0]           m_axi_arburst,
    output wire [3:0]           m_axi_arcache,
    output wire [2:0]           m_axi_arprot,
    output wire                 m_axi_arvalid,
    input  wire                 m_axi_arready,
    input  wire [127:0]         m_axi_rdata,
    input  wire [1:0]           m_axi_rresp,
    input  wire                 m_axi_rlast,
    input  wire                 m_axi_rvalid,
    output wire                 m_axi_rready,

    output wire                 retire_valid,
    output wire [31:0]          retire_pc
);
    localparam [31:0] RAM_BASE = 32'h1000_0000;
    // Guest offsets can cross the 2 GiB boundary.
    localparam integer LINE_BITS = 28;
    reg [LINE_BITS-1:0] wt_first, wt_end;

    reg fabric_reset = 1;
    always @(posedge clk)
        fabric_reset <= !resetn;

    // ------------------------------------------------------------------
    // Registers written by the ARM
    // ------------------------------------------------------------------
    reg run, extended, forward_irq_enable, console_irq_enable, stop_irq_enable, fwd_hold;
    reg [31:0] entry, device_tree, run_clocks;
    reg [63:0] ram_base;
    reg [11:0] ram_mib;
    reg mapped;
    reg [14:0] map_count;
    wire map_write;
    wire [17:0] map_frame;
    reg [4:0] input_lines;
    // The core and the devices are held in reset while run is clear. The
    // caches and the data port stay out of reset, so the ARM loads the
    // kernel through the window before it sets run, and an answer to a
    // request from before a reset is taken and dropped.
    reg reset = 1;
    always @(posedge clk)
        reset <= fabric_reset || !run;

    // ------------------------------------------------------------------
    // Core and translation unit
    // ------------------------------------------------------------------
    // Physical ports after translation.
    wire i_req, i_ready;
    wire [31:0] i_addr;
    wire [15:0] i_rdata, i_upper;
    wire d_req, d_write, d_busy, d_store_busy, d_ready, d_behind;
    wire [27:0] d_read_line;
    wire [31:0] d_addr, d_wdata, d_rdata;
    wire [1:0] d_size;
    wire irq_valid, wake, sleeping, fault, double_fault;
    wire [7:0] irq_vector;
    wire [3:0] irq_level;
    wire [31:0] df_pc, df_psr, df_address;
    wire [7:0] df_vector;
    wire [1:0] df_stage;

    // ------------------------------------------------------------------
    // Address map
    // ------------------------------------------------------------------
    // Internal RAM: 0x0000-0x4fff are words 0-0x13ff, and DSTRAM's 2 KiB
    // at 0x84000 are words 0x1400-0x15ff. The result holds a mapped flag
    // and the word.
    function automatic [13:0] ram_slot(input [31:0] a);
        reg low, ds;
        begin
            low = a[31:12] < 20'h00005;
            ds = a[31:11] == 21'h000108;
            // DSTRAM has 4'b1000 in bits 14:11. Set bit 12 to place
            // it above A0. Only the enable needs the full decode.
            ram_slot = {low || ds, a[14:13], a[12] | a[19], a[11:2]};
        end
    endfunction
    // Compare the address directly with the exclusive upper limit.
    // Keep the addition on the rarely changing configuration path.
    // The carry covers configurations that reach the end of 32-bit
    // physical space.
    (* keep = "true" *) wire [12:0] ram_limit = {1'b0, ram_mib} + {1'b0, RAM_BASE[31:20]};
    function automatic is_external(input [31:0] a);
        is_external = a[31:28] != 0 && {1'b0, a[31:20]} < ram_limit;
    endfunction
    function automatic is_forwarded(input [31:0] a);
        is_forwarded = a[31:20] == 12'h004;
    endfunction
    function automatic is_rom(input [31:0] a);
        is_rom = a[31:6] == 26'h0030000;
    endfunction
    // CPU0 owns the legacy interrupt controller and trace port. Latch
    // stop status from any CPU and report the failing core's registers.
    wire [CORES-1:0] enabled, ipi, timer;
    wire [CORES-1:0] ci_req, ci_ext, ci_ready, store_hint, store_soon;
    wire [CORES-1:0][31:0] ci_addr;
    wire [CORES-1:0][15:0] ci_rdata, ci_upper;
    wire [CORES-1:0] cd_req, cd_ext, cd_write, cd_copy, cd_double, cd_busy, cd_ready;
    wire [CORES-1:0][31:0] cd_addr, cd_wdata, cd_upper, cd_rdata;
    wire [CORES-1:0] cd_vector;
    wire [CORES-1:0][127:0] cd_line_out, cd_line_in;
    wire [CORES-1:0][15:0] cd_lanes;
    wire [CORES-1:0][1:0] cd_size;
    wire [CORES-1:0] cpu_sleeping /* verilator public_flat_rd */;
    wire [CORES-1:0] cpu_fault, cpu_double_fault;
    wire [CORES-1:0] cpu_retire_valid /* verilator public_flat_rd */;
    wire [CORES-1:0] cpu_retire_pair /* verilator public_flat_rd */;
    wire [31:0] cpu_retire_pc [0:CORES-1] /* verilator public_flat_rd */;
    wire [CORES-1:0][31:0] cpu_df_pc, cpu_df_psr, cpu_df_address;
    wire [CORES-1:0][7:0] cpu_df_vector;
    wire [CORES-1:0][1:0] cpu_df_stage;
    wire [CORES-1:0] snoop;
    wire [27:0] snoop_line;
    wire smp_settling, smp_drained;
    wire w_valid, w_write, w_grant;
    assign sleeping = &(cpu_sleeping | ~enabled);
    assign fault = |cpu_fault;
    assign double_fault = |cpu_double_fault;
    assign retire_pc = cpu_retire_pc[0];
    assign retire_valid = cpu_retire_valid[0];
    reg [1:0] failed;
    always @* begin
        failed = 0;
        for (integer j = 1; j < CORES; j = j+1)
            if (cpu_double_fault[j])
                failed = 2'(j);
    end
    assign df_pc = cpu_df_pc[failed];
    assign df_psr = cpu_df_psr[failed];
    assign df_address = cpu_df_address[failed];
    assign df_vector = cpu_df_vector[failed];
    assign df_stage = cpu_df_stage[failed];

    for (genvar cpu = 0; cpu < CORES; cpu = cpu+1) begin : cpus
        wire c_i_req, c_i_ready, c_i_fault, c_i_user;
        wire [31:0] c_i_addr;
        wire [3:0] c_i_hint;
        wire [15:0] c_i_rdata, c_i_upper;
        wire [3:0] c_i_cause;
        wire c_d_req, c_d_write, c_d_busy, c_d_ready, c_d_user, c_d_probe, c_d_phys;
        wire c_d_fault, c_d_xlat_ok;
        wire [31:0] c_d_addr, c_d_wdata, c_d_rdata, c_d_paddr;
        wire [1:0] c_d_size, c_d_access;
        wire c_d_copy;
        wire [3:0] c_d_cause;
        wire [5:0] c_d_hint;
        wire xlat_on, tlb_flush, walk_abort, fault_clear, fetch_restart;
        wire [31:0] ptbr;
        wire local_irq = ipi[cpu] || timer[cpu];
        wire held = reset || !enabled[cpu];
        // The store grant moves to a CPU a clock ahead of a store that
        // is in decode.
        wire c_d_soon;
        assign store_hint[cpu] = c_d_req && c_d_write;
        assign store_soon[cpu] = c_d_soon;
        assign cd_copy[cpu] = c_d_copy;
        assign ci_ext[cpu] = is_external(ci_addr[cpu]);
        assign cd_ext[cpu] = is_external(cd_addr[cpu]);
        // External RAM spans up to 3 GiB starting at 0x10000000. Keep
        // internal RAM and all peripherals on the ordinary word interface.
        c33_core #(.WIDE_FETCH(1), .BRANCH_HISTORY(1), .EARLY_TARGET(1),
                   .PAIR_COMPARE(1), .PAIR_BRANCH(1), .PAIR_MOVE(1), .DUAL_ALU(1),
                   .FAST_MULTIPLY(1), .CHAIN_COPY(CORES == 1 ? 1 : 0),
                   .CPU_ID(16'(cpu)),
                   .RESET_VECTOR(cpu == 0 ? 32'h00c0_0000 : 32'h00c0_0110 + 4*cpu),
                   .LINE_STORE_BANKS(16'h1ffe), .DOUBLE_STORE(CORES == 1 ? 0 : 1),
                   .VECTOR(CORES == 1 ? 0 : 1)) core (
            .clk(clk), .reset(held),
            .i_req(c_i_req), .i_addr(c_i_addr), .i_ready(c_i_ready), .i_rdata(c_i_rdata),
            .i_upper(c_i_upper),
            .d_req(c_d_req), .d_write(c_d_write), .d_addr(c_d_addr), .d_size(c_d_size),
            .d_copy(c_d_copy), .d_wdata(c_d_wdata),
            .d_vector(cd_vector[cpu]), .d_line_out(cd_line_out[cpu]), .d_lanes(cd_lanes[cpu]),
            .d_line_in(cd_line_in[cpu]),
            .d_wide(cd_double[cpu]), .d_upper(cd_upper[cpu]), .d_busy(c_d_busy), .d_ready(c_d_ready), .d_rdata(c_d_rdata),
            .irq_valid(local_irq || (cpu == 0 && irq_valid)),
            .irq_vector(local_irq ? (ipi[cpu] ? 8'hf0 : 8'hf1) : irq_vector),
            .irq_level(local_irq ? 4'd7 : irq_level), .irq_ack(),
            .nmi(1'b0), .wake(cpu == 0 && wake), .sleeping(cpu_sleeping[cpu]), .fault(cpu_fault[cpu]),
            .retire_valid(cpu_retire_valid[cpu]), .retire_pc(cpu_retire_pc[cpu]),
            .retire_pair(cpu_retire_pair[cpu]), .retire_prefix(),
            .retire_insn(),
            .extended(extended), .i_fault(c_i_fault), .i_cause(c_i_cause), .i_user(c_i_user), .i_hint(c_i_hint),
            .d_access(c_d_access), .d_hint(c_d_hint), .d_soon(c_d_soon), .d_user(c_d_user), .d_probe(c_d_probe), .d_phys(c_d_phys),
            .d_fault(c_d_fault), .d_cause(c_d_cause), .d_xlat_ok(c_d_xlat_ok), .d_paddr(c_d_paddr),
            .mem_idle(1'b1), .xlat_on(xlat_on), .ptbr_value(ptbr), .tlb_flush(tlb_flush),
            .walk_abort(walk_abort), .fault_clear(fault_clear), .fetch_restart(fetch_restart),
            .double_fault(cpu_double_fault[cpu]), .df_pc(cpu_df_pc[cpu]), .df_psr(cpu_df_psr[cpu]), .df_address(cpu_df_address[cpu]),
            .df_vector(cpu_df_vector[cpu]), .df_stage(cpu_df_stage[cpu]),
            .d_early(1'b0), .snoop({snoop[cpu], snoop_line})
        );

        c33_mmu #(.TLB_ENTRIES(64)) mmu (
            .clk(clk), .reset(held),
            .xlat_on(xlat_on), .ptbr(ptbr), .tlb_flush(tlb_flush), .walk_abort(walk_abort),
            .fault_clear(fault_clear), .fetch_restart(fetch_restart),
            .i_req(c_i_req), .i_addr(c_i_addr), .i_user(c_i_user), .i_hint(c_i_hint), .i_ready(c_i_ready),
            .i_rdata(c_i_rdata), .i_upper(c_i_upper), .i_fault(c_i_fault), .i_cause(c_i_cause),
            .d_req(c_d_req), .d_write(c_d_write), .d_addr(c_d_addr), .d_size(c_d_size),
            .d_wdata(c_d_wdata), .d_access(c_d_access), .d_hint(c_d_hint), .d_user(c_d_user), .d_probe(c_d_probe),
            .d_phys(c_d_phys), .d_busy(c_d_busy), .d_ready(c_d_ready), .d_rdata(c_d_rdata),
            .d_fault(c_d_fault), .d_cause(c_d_cause), .d_xlat_ok(c_d_xlat_ok), .d_paddr(c_d_paddr),
            .m_i_req(ci_req[cpu]), .m_i_addr(ci_addr[cpu]), .m_i_ready(ci_ready[cpu]), .m_i_rdata(ci_rdata[cpu]),
            .m_i_upper(ci_upper[cpu]),
            .m_d_req(cd_req[cpu]), .m_d_write(cd_write[cpu]), .m_d_addr(cd_addr[cpu]), .m_d_size(cd_size[cpu]),
            .m_d_wdata(cd_wdata[cpu]), .m_d_busy(cd_busy[cpu]), .m_d_ready(cd_ready[cpu]), .m_d_rdata(cd_rdata[cpu])
        );
    end

    // The boot ROM: the reset vector, the entry point and device tree
    // registers, and the code of linux_boot.S.
    function automatic [31:0] rom_word(input [3:0] index);
        case (index)
            4'd0: rom_word = 32'h00c00010;
            4'd1: rom_word = entry;
            4'd2: rom_word = device_tree;
            4'd4: rom_word = 32'hd7fbda01;  // xld.w %r6, 0xd00dfeed
            4'd5: rom_word = 32'hc0186ed6;  //   xld.w %r4, 0x00c00000
            4'd6: rom_word = 32'h6c04c000;
            4'd7: rom_word = 32'h3047c008;  // xld.w %r7, [%r4 + 8]
            4'd8: rom_word = 32'h3045c004;  // xld.w %r5, [%r4 + 4]
            4'd9: rom_word = 32'h00000685;  // jp %r5
            default: rom_word = 0;
        endcase
    endfunction

    // ------------------------------------------------------------------
    // First- and second-level caches
    // ------------------------------------------------------------------
    wire ext_i_req, ext_i_ready, ext_d_valid, ext_d_busy, ext_d_store_busy, ext_d_ready;
    wire ext_store_ready;
    // High once the second-level cache has completed every request.
    wire ext_settled;
    wire [31:0] ext_i_addr, ext_d_addr;
    wire [15:0] ext_i_rdata, ext_i_upper;
    wire [31:0] ext_d_rdata;
    reg [127:0] g_wdata;
    reg [15:0] g_strb;
    wire [127:0] window_result;
    wire app_cmd_ready, app_wr_ready, app_rd_valid, app_cmd_en, app_wr_en;
    wire [2:0] app_cmd;
    wire [LINE_BITS-1:0] app_line;
    wire [127:0] app_wdata, app_rdata, stream_data;
    wire [LINE_BITS-1:0] stream_line;
    wire stream_hit, stream_taken;
    wire [15:0] app_mask;
    reg p_write;
    reg [31:0] p_addr, p_wdata;
    reg [1:0] p_size;
    wire [127:0] line_data;
    wire [15:0] line_lanes;
    wire check_store = ext_d_valid && p_write;
    wire [127:0] head_data, win_data;
    wire [15:0] head_lanes, win_lanes;
    if (CORES == 1) begin : single
        assign snoop = 0;
        assign snoop_line = 0;
        assign smp_settling = 0;
        assign smp_drained = 1;
        assign i_req = ci_req[0];
        assign i_addr = ci_addr[0];
        assign ci_ready[0] = i_ready;
        assign ci_rdata[0] = i_rdata;
        assign ci_upper[0] = i_upper;
        assign d_req = cd_req[0];
        assign d_addr = cd_addr[0];
        assign d_write = cd_write[0];
        assign d_size = cd_size[0];
        assign d_wdata = cd_wdata[0];
        assign cd_busy[0] = d_busy;
        assign cd_ready[0] = d_ready;
        assign cd_rdata[0] = d_rdata;
        assign cd_line_in[0] = 0;

        assign d_behind = 0;
        assign d_read_line = 0;
        assign line_data = g_wdata;
        assign line_lanes = g_strb;
        assign head_data = 0;
        assign head_lanes = 0;
    end else begin : multi
        // Stores from the cluster arrive as lines with byte lanes, on
        // the same interface as DMA. For both, the payload is held from
        // the clock after the request is taken until the store is in the
        // shared cache.
        wire d_copy;
        wire [127:0] copy_data;
        wire [15:0] copy_lanes;
        reg dma;
        always @(posedge clk)
            if (check_store)
                dma <= w_grant;
        assign line_data = dma ? g_wdata : copy_data;
        assign line_lanes = dma ? g_strb : copy_lanes;

        kv260_smp #(.N(CORES), .IB(SMP_I_BITS), .DB(SMP_D_BITS), .QB(SMP_QUEUE_BITS),
                    .I_LINES(SMP_I_ULTRA ? "ultra" : "block"),
                    .D_LINES(SMP_D_ULTRA ? "ultra" : "block")) cluster (
            .clk(clk), .reset(reset), .enabled(enabled),
            .ci_req(ci_req), .ci_ext(ci_ext), .ci_addr(ci_addr),
            .ci_ready(ci_ready), .ci_data(ci_rdata), .ci_upper(ci_upper),
            .cd_req(cd_req), .cd_ext(cd_ext), .cd_addr(cd_addr),
            .cd_write(cd_write), .cd_copy(cd_copy), .store_hint(store_hint), .store_soon(store_soon),
            .cd_size(cd_size), .cd_wdata(cd_wdata), .cd_double(cd_double), .cd_upper(cd_upper),
            .cd_vector(cd_vector), .cd_line_out(cd_line_out), .cd_lanes(cd_lanes), .cd_line_in(cd_line_in),
            .cd_busy(cd_busy), .cd_ready(cd_ready), .cd_data(cd_rdata),
            .i_req(i_req), .i_addr(i_addr), .i_ready(i_ready), .i_data(i_rdata), .i_upper(i_upper),
            .d_req(d_req), .d_addr(d_addr), .d_write(d_write), .d_copy(d_copy), .d_behind(d_behind), .d_read_line(d_read_line),
            .d_size(d_size), .d_wdata(d_wdata), .copy_data(copy_data), .copy_lanes(copy_lanes),
            .d_busy(d_busy), .d_ready(d_ready), .d_io_ready(d_io_ready),
            .d_data(d_rdata), .result(window_result),
            .dma_store(w_valid), .check(check_store && w_grant), .check_line(p_addr[31:4]),
            .io_slot(queued),
            .lanes(line_lanes), .update_data(line_data),
            .head_data(head_data), .head_lanes(head_lanes),
            .settling(smp_settling), .drained(smp_drained), .snoop(snoop), .snoop_line(snoop_line)
        );
    end

    if (CORES == 1) begin : shared
        assign ext_settled = 1;
        primer_ddr3_cache #(.INDEX_BITS(CACHE_INDEX_BITS),
                            .EXTRA_READ_PORT(1), .ASSOCIATIVE_FETCH(1),
                            .STREAM_BUFFER(1), .APP_READY_VALID(1),
                            .SAME_CLOCK(1), .DATA_PREFETCH(1), .LINE_BITS(LINE_BITS)) l1 (
            .reset_n(!fabric_reset), .cpu_clk(clk),
            .i_req(ext_i_req), .i_addr(ext_i_addr), .i_ready(ext_i_ready), .i_rdata(ext_i_rdata),
            .i_upper(ext_i_upper),
            .d_valid(ext_d_valid), .d_write(p_write), .d_addr(ext_d_addr), .d_size(p_size),
            .d_window(w_grant), .window_data(line_data), .window_lanes(line_lanes),
            .window_result(window_result),
            .d_copy(cd_copy[0]), .d_wdata(p_wdata),
            .d_busy(ext_d_busy), .d_store_busy(ext_d_store_busy),
            .d_store_ready(ext_store_ready), .d_ready(ext_d_ready), .d_rdata(ext_d_rdata),
            .v_req(1'b0), .v_line({LINE_BITS{1'b0}}), .v_base(), .v_valid(), .v_index(3'b0), .v_word(),
            .app_clk(clk), .app_calibrated(1'b1),
            .stream_taken(stream_taken), .stream_line(stream_line), .stream_hit(stream_hit), .stream_data(stream_data),
            .app_cmd_ready(app_cmd_ready), .app_wr_ready(app_wr_ready), .app_cmd_en(app_cmd_en),
            .app_wr_en(app_wr_en), .app_cmd(app_cmd), .app_addr(), .app_line(app_line),
            .app_wdata(app_wdata), .app_mask(app_mask), .app_rd_valid(app_rd_valid),
            .app_rdata(app_rdata)
        );
    end else begin : bridge
        // The cluster and the window are connected to the second-level
        // cache directly: line reads, and stores as lines with byte
        // lanes. Requests wait in a queue of sixteen, so the port is
        // refused on the count alone and the stores of the cluster
        // leave the store queue while that cache fetches a line. The
        // cache takes one request a clock while its lookups hit. A store
        // is complete for the port once it is in the queue: the cache
        // serves requests in order. A read of the cluster for an empty
        // queue is presented to the cache in the clock of the request,
        // with the line taken from the registers of the cluster, and the
        // reply to a hit comes in the next clock.
        localparam integer FB = 4;
        reg [FB:0] count;
        reg [FB-1:0] head, tail;
        (* ram_style = "distributed" *) reg [LINE_BITS+144:0] slots [0:(1<<FB)-1];
        wire h_write;
        wire [15:0] h_lanes;
        wire [LINE_BITS-1:0] h_line;
        wire have = count != 0;
        wire taken = have && app_cmd_ready;
        wire direct = !have && ext_d_valid && !p_write && !w_grant;
        wire queue = ext_d_valid && !(direct && app_cmd_ready);
        wire [31:0] direct_addr = {d_read_line, 4'b0} - RAM_BASE;
        assign {h_write, h_line, h_lanes, app_wdata} = slots[head];
        assign app_line = have ? h_line : direct_addr[LINE_BITS+3:4];
        assign app_cmd_en = have || direct;
        assign app_wr_en = have && h_write;
        assign app_cmd = {2'b0, !(have && h_write)};
        assign app_mask = ~h_lanes;
        always @(posedge clk) begin
            if (queue)
                slots[tail] <= {p_write, ext_d_addr[LINE_BITS+3:4],
                                w_grant ? win_lanes : head_lanes, w_grant ? win_data : head_data};
            if (fabric_reset) begin
                count <= 0;
                head <= 0;
                tail <= 0;
            end else begin
                count <= count + (FB+1)'(queue) - (FB+1)'(taken);
                head <= head + FB'(taken);
                tail <= tail + FB'(queue);
            end
        end
`ifdef VERILATOR
        always @(posedge clk)
            if (!fabric_reset && ext_d_valid && count[FB])
                $fatal(1, "request for a full second-level cache bridge");
            else if (!fabric_reset && direct && direct_addr != {ext_d_addr[31:4], 4'b0})
                $fatal(1, "the line of a direct read differs from the request");
`endif
        assign ext_d_busy = count[FB];
        assign ext_d_store_busy = count[FB];
        assign ext_settled = !have && app_cmd_ready;
        assign ext_d_ready = app_rd_valid;
        assign ext_store_ready = 0;
        assign ext_d_rdata = 0;
        assign ext_i_ready = 0;
        assign ext_i_rdata = 0;
        assign ext_i_upper = 0;
        assign window_result = app_rdata;
        assign stream_taken = 0;
        assign stream_line = 0;
    end

    wire [31:0] axi_errors;
    wire [31:0] l2_misses /* verilator public_flat_rd */;
    wire [31:0] l2_writebacks /* verilator public_flat_rd */;
    wire [31:0] l2_reads /* verilator public_flat_rd */;
    wire [31:0] l2_writes /* verilator public_flat_rd */;
    kv260_l2 #(.ADDR_BITS(ADDR_BITS), .LINE_BITS(LINE_BITS), .SET_BITS(L2_SET_BITS), .PIPE_STORES(1), .CHAIN(CORES > 1), .READ_AHEAD(1), .STREAM_BUFFER(1)) l2 (
        .clk(clk), .reset(fabric_reset), .ram_base(ram_base),
        .mapped(mapped), .map_write(map_write), .map_index(map_count[13:0]), .map_frame(map_frame),
        .wt_first(wt_first), .wt_end(wt_end),
        .stream_taken(stream_taken), .stream_line(stream_line), .stream_hit(stream_hit), .stream_data(stream_data),
        .app_cmd_ready(app_cmd_ready), .app_wr_ready(app_wr_ready),
        .app_cmd_en(app_cmd_en), .app_wr_en(app_wr_en), .app_cmd(app_cmd),
        .app_line(app_line), .app_wdata(app_wdata), .app_mask(app_mask),
        .app_rd_valid(app_rd_valid), .app_rdata(app_rdata),
        .m_axi_awaddr(m_axi_awaddr), .m_axi_awlen(m_axi_awlen), .m_axi_awsize(m_axi_awsize),
        .m_axi_awburst(m_axi_awburst), .m_axi_awcache(m_axi_awcache), .m_axi_awprot(m_axi_awprot),
        .m_axi_awvalid(m_axi_awvalid), .m_axi_awready(m_axi_awready),
        .m_axi_wdata(m_axi_wdata), .m_axi_wstrb(m_axi_wstrb), .m_axi_wlast(m_axi_wlast),
        .m_axi_wvalid(m_axi_wvalid), .m_axi_wready(m_axi_wready),
        .m_axi_bresp(m_axi_bresp), .m_axi_bvalid(m_axi_bvalid), .m_axi_bready(m_axi_bready),
        .m_axi_araddr(m_axi_araddr), .m_axi_arlen(m_axi_arlen), .m_axi_arsize(m_axi_arsize),
        .m_axi_arburst(m_axi_arburst), .m_axi_arcache(m_axi_arcache), .m_axi_arprot(m_axi_arprot),
        .m_axi_arvalid(m_axi_arvalid), .m_axi_arready(m_axi_arready),
        .m_axi_rdata(m_axi_rdata), .m_axi_rresp(m_axi_rresp), .m_axi_rlast(m_axi_rlast),
        .m_axi_rvalid(m_axi_rvalid), .m_axi_rready(m_axi_rready),
        .errors(axi_errors), .misses(l2_misses), .writebacks(l2_writebacks),
        .reads(l2_reads), .writes(l2_writes)
    );

    // ------------------------------------------------------------------
    // Data port
    // ------------------------------------------------------------------
    // The window takes the port ahead of the core. One request is
    // outstanding at a time, and each is answered by exactly one of the
    // ready strobes.
    wire [31:0] w_addr;
    reg pend, pend_window, ram_store, ram_load, io_strobe, io_ready, fwd_store_ready;
    reg fwd_busy, fwd_store, fwd_load_ready;
    reg [1:0] fwd_size;
    reg [19:0] fwd_offset;
    reg [31:0] fwd_wdata, fwd_rdata;
    wire any_ready = ram_store || io_ready || ext_d_ready || fwd_store_ready || fwd_load_ready;
    // Accept a forwarded access independently of the ARM mailbox.
    // Route it one cycle later. A blocked core access must leave the
    // window available while the ARM holds the mailbox for a RAM copy.
    reg queued, queued_window, queued_store;
    reg [1:0] queued_size;
    reg [19:0] queued_offset;
    reg [31:0] queued_wdata;
`ifdef VERILATOR
    if (CORES > 1) begin : port_trace
        wire [31:0] port_debug /* verilator public_flat_rd */ =
            {5'(multi.cluster.q_count), bridge.have, app_rd_valid, app_cmd_ready, app_cmd_en,
             multi.cluster.can_admit, 4'(multi.cluster.dwant), 4'(multi.cluster.imiss),
             3'(multi.cluster.owner), 3'(multi.cluster.sel), multi.cluster.bq_valid, multi.cluster.b2_valid,
             multi.cluster.pending, multi.cluster.filling, d_ready, d_write, d_busy, d_req};
        // The state of the bridge, the port and the second-level cache
        // for a report of a stalled machine.
        wire [31:0] port_state /* verilator public_flat_rd */ =
            {4'(l2.state), 2'(bridge.count[4:3]), l2.req_write, l2.use_ways, l2.wt_send, l2.tag_stale,
             pend, pend_window, queued, fwd_busy, w_valid, w_grant, w_write, smp_drained, smp_settling,
             multi.cluster.io_block, multi.cluster.full, multi.cluster.s_valid, 4'(multi.cluster.load),
             4'(multi.cluster.external), app_rd_valid, app_cmd_ready};
    end
`endif
    wire dispatch = queued && !fwd_busy && !fwd_hold && !pend;
    wire window_outstanding = (pend && pend_window) || (queued && queued_window);
    // Queue the next window access on the previous reply edge.
    // A forwarded request must leave the queue first. p_accept
    // still waits for the previous request to complete.
    // The secondary tag port can't check a DMA write on the same
    // clock that installs a CPU fill. Resume DMA on the next clock.
    // Store admission in the cluster stops while a window request is
    // pending. The window request is held until the stores admitted
    // before have drained.
    // The window and a cluster request that was held in the last clock
    // alternate on the port. The registered request keeps the cluster
    // port logic out of the window grant. The port stays with the window
    // while a forwarded access waits in the slot.
    reg yield, d_waited;
    wire d_turn = CORES > 1 && yield && d_waited && !queued;
    assign w_grant = w_valid && smp_drained && !(queued && queued_window) && !dispatch && !d_turn &&
                     !(CORES > 1 && w_write && ((pend && !pend_window) || smp_settling));
    // The port stays with a window store while a line is in the fill
    // register, or a run of cluster reads could hold the store off
    // indefinitely.
    wire w_next = CORES > 1 && w_valid && w_write && smp_drained && smp_settling;
    wire p_req = w_grant || (d_req && !window_outstanding && !queued && !w_next);
    always @* begin
        p_write = w_grant ? w_write : d_write;
        p_addr = w_grant ? w_addr : d_addr;
        p_size = w_grant ? 2'd2 : d_size;
        p_wdata = d_wdata;
    end
    wire [13:0] p_slot = ram_slot(p_addr);
    wire p_ram = p_slot[13];
    wire p_external = is_external(p_addr);
    wire p_forwarded = is_forwarded(p_addr);
    // A core request is held on exactly the condition d_busy reports, so
    // an access the core repeats was never performed. The external port's
    // busy flags hold every core access, not only external ones, which
    // keeps d_busy independent of the address.
    // A posted RAM store uses the data port on the reply edge.
    // Keep loads off it then. A following store can still be queued.
    reg io_write;
    wire b_write = ram_store;
    wire ext_held = p_write ? ext_d_store_busy : ext_d_busy || b_write;
    wire p_held = ((p_external || !w_grant) && ext_held) ||
                  (w_grant && p_forwarded && queued);
    // A store of the cluster behind the read of the cluster is taken
    // while that read is outstanding.
    wire p_behind = d_behind && !w_grant;
    wire p_accept = p_req && !p_held && (!pend || any_ready || p_behind);
    wire store_reply = ram_store || io_ready || ext_store_ready || fwd_store_ready;
    wire port_held = queued || w_grant || window_outstanding ||
                     (CORES > 1 && pend && !store_reply && !d_behind) || w_next;
    assign d_store_busy = ext_d_store_busy || port_held;
    assign d_busy = (d_write ? ext_d_store_busy : ext_d_busy || b_write) || port_held;
    assign d_ready = any_ready && !pend_window;
    // The reply to a cluster load outside cached memory. The hit of the
    // second-level cache is kept out of the path to the cores.
    wire d_io_ready = (io_ready || fwd_load_ready) && !pend_window;
    wire window_ready = any_ready && pend_window;
    // An external request can't be a forwarded I/O access. Its
    // ready test always uses the cache, even for the ARM window.
    assign ext_d_valid = p_req && !ext_held && (!pend || any_ready || p_behind) && p_external;
`ifdef VERILATOR
    always @(posedge clk) if (!fabric_reset) begin
        if (ext_d_valid !== (p_accept && p_external))
            $fatal(1, "inconsistent external request at %x", p_addr);
        if (CORES > 1 && (d_req && !d_busy) !== (p_accept && !w_grant))
            $fatal(1, "cluster and memory disagree on acceptance at %x", p_addr);
    end
`endif
    assign ext_d_addr = p_addr - RAM_BASE;

    // The I/O blocks take a registered request in the cycle after it is
    // accepted and their answer is registered again.
    reg [31:0] io_addr, io_wdata, io_data;
    reg [1:0] io_size;
    wire [31:0] io_rdata, b_word;
    wire io_selected = io_addr[31:16] == 16'h0030;
    wire smp_selected = io_addr[31:8] == 24'h00c001;
    wire [31:0] smp_data;
    if (CORES == 1) begin : legacy
        assign enabled = 1;
        assign timer = 0;
        assign ipi = 0;
        assign smp_data = 0;
    end else begin : smp
        if (CORES != 2 && CORES != 4)
            initial $fatal(1, "CORES must be 1, 2 or 4");
        kv260_smp_control #(.N(CORES), .CLOCK_HZ(CLOCK_HZ)) control (
            .clk(clk), .reset(reset), .write(io_strobe && smp_selected && io_write),
            .addr(io_addr[7:0]), .wdata(io_wdata), .rdata(smp_data),
            .enabled(enabled), .ipi(ipi), .timer(timer)
        );
    end
    // Local RAM shares the registered I/O result. This keeps the
    // cascaded RAM output and byte selector off the CPU bypass path.
    // External hits still forward directly from the data cache.
    assign d_rdata = io_ready ? io_data : fwd_load_ready ? fwd_rdata : ext_d_rdata;
    wire fwd_done;
    wire [31:0] fwd_result;
    always @(posedge clk) begin
        io_write <= p_write;
        io_addr <= p_addr;
        io_size <= p_size;
        io_wdata <= p_wdata;
        // The register blocks return the addressed byte or halfword in the
        // low bits; a ROM word is shifted to the addressed byte.
        io_data <= ram_load ? b_word >> {io_addr[1:0], 3'b0} :
                   io_selected ? io_rdata : smp_selected ? smp_data :
                   is_rom(io_addr) ? rom_word(io_addr[5:2]) >> {io_addr[1:0], 3'b0} : 32'b0;
        fwd_load_ready <= 0;
        d_waited <= !fabric_reset && d_req && d_busy;
        if (fabric_reset) begin
            yield <= 0;
            pend <= 0;
            pend_window <= 0;
            ram_store <= 0;
            ram_load <= 0;
            io_strobe <= 0;
            io_ready <= 0;
            fwd_busy <= 0;
            queued <= 0;
            fwd_store_ready <= 0;
        end else begin
            if (any_ready)
                pend <= 0;
            if (w_grant && p_accept)
                yield <= 1;
            else if (p_accept)
                yield <= 0;
            // Capture speculatively. The late address decode drives
            // only the valid bits, never the data or the core stall.
            if (!queued) begin
                queued_window <= w_grant;
                queued_store <= p_write;
                queued_size <= p_size;
                queued_offset <= p_addr[19:0];
                queued_wdata <= p_wdata;
            end
            // A store to cached memory from the cluster or the window
            // is complete once the bridge holds it.
            if (p_accept && !(CORES > 1 && p_external && p_write)) begin
                pend <= !p_forwarded;
                pend_window <= w_grant;
                if (p_forwarded)
                    queued <= 1;
            end
            ram_store <= p_accept && p_ram && p_write;
            ram_load <= p_accept && p_ram && !p_write;
            io_strobe <= p_accept && !p_ram && !p_external && !p_forwarded;
            io_ready <= io_strobe || ram_load;
            fwd_store_ready <= dispatch && queued_store;
            if (dispatch) begin
                queued <= 0;
                pend <= 1;
                pend_window <= queued_window;
                fwd_busy <= 1;
                fwd_store <= queued_store;
                fwd_size <= queued_size;
                fwd_offset <= queued_offset;
                fwd_wdata <= queued_wdata;
            end
            if (fwd_done && fwd_busy) begin
                fwd_busy <= 0;
                fwd_load_ready <= !fwd_store;
                fwd_rdata <= fwd_result;
            end
        end
    end

`ifdef VERILATOR
    reg [55:0] expected_queue;
    reg [54:0] expected_mailbox;
    always @(posedge clk) begin
        if (p_accept && p_forwarded)
            expected_queue <= {w_grant, p_write, p_size, p_addr[19:0], p_wdata};
        if (dispatch)
            expected_mailbox <= expected_queue[54:0];
        if (!fabric_reset) begin
            if (queued && (p_accept && (p_forwarded || !w_grant) || d_ready ||
                           expected_queue !== {queued_window, queued_store, queued_size,
                                               queued_offset, queued_wdata}))
                $fatal(1, "forwarded queue lost an access");
            if (dispatch && (p_accept || any_ready || fwd_hold || fwd_busy))
                $fatal(1, "forwarded dispatch conflict");
            if (fwd_busy && expected_mailbox !== {fwd_store, fwd_size, fwd_offset, fwd_wdata})
                $fatal(1, "forwarded access changed");
        end
    end
`endif

    wire [4:0] input_events;
    reg console_pop, console_push;
    reg [7:0] push_data;
    wire console_valid, console_overflow, console_full;
    wire [7:0] console_data;
    kv260_linux_io #(.CLOCK_HZ(CLOCK_HZ), .TIMER_HZ(TIMER_HZ)) io (
        .clk(clk), .reset(reset), .access(io_strobe && io_selected), .write(io_write),
        .addr(io_addr[15:0]), .size(io_size), .wdata(io_wdata), .rdata(io_rdata),
        .console_push(console_push), .console_pop(console_pop), .console_wdata(push_data),
        .console_rdata(console_data), .console_full(console_full), .console_valid(console_valid),
        .console_overflow(console_overflow),
        .input_events(input_events),
        .irq_valid(irq_valid), .wake(wake), .irq_vector(irq_vector), .irq_level(irq_level)
    );

    // ------------------------------------------------------------------
    // Fetch port
    // ------------------------------------------------------------------
    wire [13:0] i_slot = ram_slot(i_addr);
    wire [13:0] saved_slot = ram_slot(io_addr);
    wire i_collision = b_write && i_slot[12:0] == saved_slot[12:0];
    wire [31:0] a_word;
    // Qualify the internal decode after the address is registered.
    // This lets the MMU check the page alongside physical decoding.
    reg i_active, i_ram, i_ext, i_rom, i_none, i_half;
    reg [3:0] i_rom_index;
    // The cluster routes every external instruction fill through the
    // shared data port. Its ROM port never needs this cache lookup.
    assign ext_i_req = CORES == 1 && i_req && is_external(i_addr);
    assign ext_i_addr = CORES == 1 ? i_addr - RAM_BASE : 0;
    assign i_ready = ext_i_ready || (i_active && (i_ram || i_rom || i_none));
    wire [31:0] i_rom_word = rom_word(i_rom_index);
    assign i_upper = i_ram ? a_word[31:16] :
                     i_ext ? ext_i_upper :
                     i_rom ? i_rom_word[31:16] : 16'b0;
    assign i_rdata = i_ram ? (i_half ? a_word[31:16] : a_word[15:0]) :
                     i_ext ? ext_i_rdata :
                     i_rom ? (i_half ? i_rom_word[31:16] : i_rom_word[15:0]) : 16'b0;
    always @(posedge clk) begin
        i_half <= i_addr[1];
        i_rom_index <= i_addr[5:2];
        i_active <= i_req && !reset;
        i_ram <= i_slot[13] && !i_collision;
        i_ext <= CORES == 1 && is_external(i_addr);
        i_rom <= is_rom(i_addr);
        i_none <= !i_slot[13] && (CORES > 1 || !is_external(i_addr)) && !is_rom(i_addr);
    end

    // ------------------------------------------------------------------
    // Internal RAM: a fetch port and a data port
    // ------------------------------------------------------------------
    wire [12:0] b_slot = b_write ? saved_slot[12:0] : p_slot[12:0];
    wire [3:0] b_lanes = (io_size == 0 ? 4'b0001 : io_size == 1 ? 4'b0011 : 4'b1111) << io_addr[1:0];
    wire [31:0] b_wdata = io_wdata << {io_addr[1:0], 3'b0};
    reg [31:0] ram [0:5631];
    reg [31:0] a_q, b_q;
    integer lane;
    always @(posedge clk) begin
        a_q <= ram[i_slot[12:0]];
        b_q <= ram[b_slot];
        for (lane = 0; lane < 4; lane = lane + 1)
            if (b_write && b_lanes[lane])
                ram[b_slot][8*lane +: 8] <= b_wdata[8*lane +: 8];
    end
    assign a_word = a_q;
    assign b_word = b_q;

    // ------------------------------------------------------------------
    // Guest RAM window
    // ------------------------------------------------------------------
    // One burst at a time. The bytes of each beat share a line, including
    // partial stores. WSTRB selects the lanes and the reader extracts
    // its own bytes from the full line. Hold data until the L1 reply.
    localparam [2:0] G_IDLE = 0, G_WRITE = 1, G_WRITE_WAIT = 2, G_RESP = 3,
                     G_READ_WAIT = 4, G_READ_SEND = 5;
    reg [2:0] g_state;
    reg [31:0] g_addr;
    reg [7:0] g_left;
    reg [4:0] g_stride;
    reg [11:0] g_mask;
    wire [11:0] g_incremented = g_addr[11:0] + {7'b0, g_stride};
    wire [11:0] g_next = (g_addr[11:0] & ~g_mask) | (g_incremented & g_mask);
    // FIXED holds every bit, INCR advances the page offset, and WRAP
    // changes only the beat index (length minus one, scaled by size).
    function automatic [11:0] burst_mask(input [1:0] burst, input [7:0] len, input [2:0] size);
        case (burst)
            2'b01: burst_mask = 12'hfff;
            2'b10: burst_mask = {4'b0, len} << size;
            default: burst_mask = 0;
        endcase
    endfunction
    // The burst uses one direction at a time. Share the FIFO pointers
    // and beat counts. g_left tracks cache requests, g_bus_left tracks
    // W or R handshakes. Both count down from LEN to zero.
    reg [7:0] g_bus_left;
    reg g_bad_last, g_complete;
    reg [1:0] g_get, g_put, g_used;
    reg [127:0] g_wbeats [0:3], g_rbeats [0:3];
    reg [15:0] g_lanes [0:3];
    reg [3:0] g_enabled;
    wire g_empty = g_put == g_get;
    wire g_reading = g_state == G_READ_WAIT || g_state == G_READ_SEND;
    // Reserve space when issuing a read, including the request in
    // flight. Keep one entry free so equal pointers always mean empty.
    // Neither PS backpressure nor the cache hit path crosses the FIFO.
    assign g_axi_rvalid = g_reading && !g_empty;
    assign g_axi_rdata = g_rbeats[g_get];
    assign g_axi_rlast = g_bus_left == 0;
    assign g_axi_rresp = 2'b00;
    assign g_axi_wready = g_state == G_WRITE && !g_complete && !(&g_used);
    assign g_axi_bvalid = g_state == G_RESP;
    assign g_axi_bresp = {g_bad_last, 1'b0};

    assign w_write = g_state == G_WRITE;
    assign win_data = g_wbeats[g_get];
    assign win_lanes = g_lanes[g_get];
    assign w_addr = RAM_BASE + {g_addr[31:4], 4'b0};
    assign w_valid = (g_state == G_READ_WAIT && !(&g_used)) ||
                     (w_write && !g_empty && g_enabled[g_get]);
    // When the window wins, only its address and direction matter.
    // Keep the CPU request (including the SC reservation check) off
    // the burst counters and the write FIFO's 128-bit output enable.
    wire g_held = (is_external(w_addr) && (w_write ? ext_d_store_busy : ext_d_busy || b_write)) ||
                  (is_forwarded(w_addr) && queued);
    wire g_accept = w_grant && !g_held && (!pend || any_ready);
    wire g_skip = w_write && !g_empty && !g_enabled[g_get];
    wire g_advance = g_accept || g_skip;
    wire g_push = g_axi_wready && g_axi_wvalid;
    wire g_pop = g_axi_rvalid && g_axi_rready;
    wire g_arrival = g_reading && window_ready;
    wire g_reserve = g_push || (g_accept && !w_write);
    wire g_release = g_pop || (g_advance && w_write);

    always @(posedge clk) begin
        if (g_push) begin
            g_wbeats[g_put] <= g_axi_wdata;
            g_lanes[g_put] <= g_axi_wstrb;
            g_enabled[g_put] <= |g_axi_wstrb;
        end
        // The cache uses the payload on its response edge. A skipped
        // beat never overwrites a previous store waiting for a miss.
        if (g_accept && w_write) begin
            g_wdata <= g_wbeats[g_get];
            g_strb <= g_lanes[g_get];
        end
        if (g_arrival)
            g_rbeats[g_put] <= ext_d_ready ? window_result : 0;

        g_axi_awready <= 0;
        g_axi_arready <= 0;
        if (fabric_reset) begin
            g_state <= G_IDLE;
            g_get <= 0;
            g_put <= 0;
            g_used <= 0;
        end else begin
            if (g_push || g_arrival)
                g_put <= g_put + 2'd1;
            if (g_release)
                g_get <= g_get + 2'd1;
            if (g_reserve != g_release)
                g_used <= g_reserve ? g_used + 2'd1 : g_used - 2'd1;
            if (g_push || g_pop)
                g_bus_left <= g_bus_left - 1'b1;
            if (g_push) begin
                g_complete <= g_bus_left == 0;
                if (g_axi_wlast != (g_bus_left == 0))
                    g_bad_last <= 1;
            end
            case (g_state)
                G_IDLE: if (g_axi_awvalid) begin
                    g_axi_awready <= 1;
                    g_addr <= g_axi_awaddr;
                    g_bad_last <= 0;
                    g_complete <= 0;
                    g_bus_left <= g_axi_awlen;
                    g_left <= g_axi_awlen;
                    g_stride <= 5'd1 << g_axi_awsize;
                    g_mask <= burst_mask(g_axi_awburst, g_axi_awlen, g_axi_awsize);
                    g_state <= G_WRITE;
                end else if (g_axi_arvalid) begin
                    g_axi_arready <= 1;
                    g_addr <= g_axi_araddr;
                    g_bus_left <= g_axi_arlen;
                    g_left <= g_axi_arlen;
                    g_stride <= 5'd1 << g_axi_arsize;
                    g_mask <= burst_mask(g_axi_arburst, g_axi_arlen, g_axi_arsize);
                    g_state <= G_READ_WAIT;
                end
                G_WRITE, G_READ_WAIT: if (g_advance) begin
                    if (g_left == 0)
                        g_state <= w_write ? G_WRITE_WAIT : G_READ_SEND;
                    else begin
                        g_left <= g_left - 1'b1;
                        g_addr[11:0] <= g_next;
                    end
                end
                // The response to a burst of stores follows the last store
                // into the cache.
                G_WRITE_WAIT: if ((!window_outstanding || window_ready) && ext_settled)
                    g_state <= G_RESP;
                G_RESP: if (g_axi_bready) g_state <= G_IDLE;
                G_READ_SEND: if (g_pop && g_axi_rlast)
                    g_state <= G_IDLE;
                default: g_state <= G_IDLE;
            endcase
        end
    end

`ifdef VERILATOR
    wire [1:0] g_occupancy = g_put - g_get;
    always @(posedge clk)
        if (!fabric_reset && g_accept !== (p_accept && w_grant))
            $fatal(1, "inconsistent window request at %08x", w_addr);
    always @(posedge clk)
        if (!fabric_reset && ((g_reserve && &g_used) || (g_release && g_used == 0) ||
            g_occupancy != g_used - {1'b0, g_reading && window_outstanding} ||
            (g_arrival && g_get == g_put + 2'd1) ||
            (g_pop && g_axi_rlast && g_used != 1) ||
            (g_state == G_IDLE && (g_used != 0 || !g_empty || window_outstanding))))
            $fatal(1, "bad window queue at %08x", g_addr);
`endif

    // ------------------------------------------------------------------
    // Interrupt lines from the ARM: a cause flag is set on a rising edge.
    // ------------------------------------------------------------------
    reg [4:0] last_lines;
    always @(posedge clk)
        last_lines <= reset ? 5'b0 : input_lines;
    assign input_events = input_lines & ~last_lines;

    // ------------------------------------------------------------------
    // AXI4 register block
    // ------------------------------------------------------------------
    reg stopped_fault, stopped_double;
    always @(posedge clk) begin
        if (reset) begin
            stopped_fault <= 0;
            stopped_double <= 0;
        end else begin
            if (fault)
                stopped_fault <= 1;
            if (double_fault)
                stopped_double <= 1;
        end
    end
    wire [31:0] status = {25'b0, console_overflow, console_full, fwd_busy, console_valid,
                          stopped_double, stopped_fault, sleeping};
    assign irq = (forward_irq_enable && fwd_busy) || (console_irq_enable && console_valid) ||
                 (stop_irq_enable && (stopped_fault || stopped_double));

    // The ARM bus carries four registers per beat. Serve the addressed
    // words in order, once each. Narrow accesses only touch their own
    // word, so reading a status bit cannot pop the console beside it.
    localparam [2:0] R_IDLE = 0, R_WRITE = 1, R_RESP = 2, R_READ = 3,
                     R_SEND = 4, R_STORE = 5;
    reg [2:0] r_state;
    reg [15:0] r_addr;
    reg [7:0] r_left;
    reg [4:0] r_stride;
    reg [11:0] r_mask;
    reg [1:0] r_lane;
    reg [127:0] r_data;
    reg [15:0] r_strobes;
    reg bad_last;
    wire [4:0] r_bytes = r_stride - 1'b1;
    wire [11:0] r_incremented = (r_addr[11:0] + {7'b0, r_stride}) & ~{7'b0, r_bytes};
    wire [11:0] r_next = (r_addr[11:0] & ~r_mask) | (r_incremented & r_mask);
    wire [13:0] r_index = {r_addr[15:4], r_lane};
    wire word_last = r_lane == (r_addr[3:2] | r_bytes[3:2]);
    wire r_last = r_left == 0;
    assign s_axi_wready = r_state == R_WRITE;
    assign s_axi_bresp = {bad_last, 1'b0};
    assign s_axi_bvalid = r_state == R_RESP;
    assign s_axi_rresp = 2'b00;
    assign s_axi_rlast = r_last;
    assign s_axi_rvalid = r_state == R_SEND;
    wire [31:0] w_data = r_data[32*r_lane +: 32];
    wire [3:0] w_strobe = r_strobes[4*r_lane +: 4];
    assign map_write = r_state == R_STORE && r_index == 14'h0018 && &w_strobe &&
                       !run && !mapped && !map_count[14];
    assign map_frame = w_data[17:0];
    function automatic [31:0] reg_write(input [31:0] old_value);
        for (int lane = 0; lane < 4; lane++)
            reg_write[8*lane +: 8] = w_strobe[lane] ? w_data[8*lane +: 8] : old_value[8*lane +: 8];
    endfunction
    reg fwd_done_q;
    reg [31:0] fwd_result_q;
    assign fwd_done = fwd_done_q;
    assign fwd_result = fwd_result_q;
    always @(posedge clk) begin
        s_axi_awready <= 0;
        s_axi_arready <= 0;
        console_pop <= 0;
        console_push <= 0;
        fwd_done_q <= 0;
        if (reset)
            run_clocks <= 0;
        else
            run_clocks <= run_clocks + 1'b1;
        if (fabric_reset) begin
            run <= 0;
            extended <= 0;
            forward_irq_enable <= 0;
            console_irq_enable <= 0;
            stop_irq_enable <= 0;
            fwd_hold <= 0;
            entry <= 0;
            device_tree <= 0;
            ram_base <= 0;
            ram_mib <= 12'd2048;
            map_count <= 0;
            mapped <= 0;
            wt_first <= 0;
            wt_end <= 0;
            input_lines <= 0;
            r_state <= R_IDLE;
            bad_last <= 0;
        end else case (r_state)
            R_IDLE: begin
                bad_last <= 0;
                if (s_axi_awvalid) begin
                    s_axi_awready <= 1;
                    r_addr <= s_axi_awaddr;
                    r_lane <= s_axi_awaddr[3:2];
                    r_left <= s_axi_awlen;
                    r_stride <= 5'd1 << s_axi_awsize;
                    r_mask <= burst_mask(s_axi_awburst, s_axi_awlen, s_axi_awsize);
                    r_state <= R_WRITE;
                end else if (s_axi_arvalid) begin
                    s_axi_arready <= 1;
                    r_addr <= s_axi_araddr;
                    r_lane <= s_axi_araddr[3:2];
                    r_left <= s_axi_arlen;
                    r_stride <= 5'd1 << s_axi_arsize;
                    r_mask <= burst_mask(s_axi_arburst, s_axi_arlen, s_axi_arsize);
                    r_state <= R_READ;
                end
            end
            R_WRITE: if (s_axi_wvalid) begin
                if (s_axi_wlast != r_last)
                    bad_last <= 1;
                r_data <= s_axi_wdata;
                r_strobes <= s_axi_wstrb;
                r_state <= R_STORE;
            end
            R_STORE: begin
                if (!word_last)
                    r_lane <= r_lane + 1'b1;
                else if (r_last)
                    r_state <= R_RESP;
                else begin
                    r_addr[11:0] <= r_next;
                    r_lane <= r_next[3:2];
                    r_left <= r_left - 1'b1;
                    r_state <= R_WRITE;
                end
                case (r_index)
                    14'h0001: if (w_strobe[0])
                        {fwd_hold, stop_irq_enable, console_irq_enable,
                         forward_irq_enable, extended, run} <= w_data[5:0];
                    14'h0003: entry <= reg_write(entry);
                    14'h0004: device_tree <= reg_write(device_tree);
                    14'h0005: ram_base[31:0] <= reg_write(ram_base[31:0]);
                    14'h0006: ram_base[63:32] <= reg_write(ram_base[63:32]);
                    14'h0007: if (w_strobe[0]) input_lines <= w_data[4:0];
                    14'h0009: if (w_strobe[0]) begin
                        push_data <= w_data[7:0];
                        console_push <= 1;
                    end
                    14'h000c: if (|w_strobe) begin
                        fwd_done_q <= 1;
                        fwd_result_q <= reg_write(0);
                    end
                    14'h0014: ram_mib <= 12'(reg_write({20'b0, ram_mib}));
                    14'h0015: wt_first <= LINE_BITS'(reg_write({wt_first, 4'b0}) >> 4);
                    14'h0016: wt_end <= LINE_BITS'(reg_write({wt_end, 4'b0}) >> 4);
                    14'h0017: if (!run && w_strobe[0]) begin
                        mapped <= w_data[0] && map_count[14];
                        if (!w_data[0])
                            map_count <= 0;
                    end
                    14'h0018: if (map_write) map_count <= map_count + 1'b1;
                    default: begin end
                endcase
            end
            R_RESP: if (s_axi_bready) r_state <= R_IDLE;
            // Sample each register and trigger its read side effect once
            // per beat, even when RREADY stays low.
            R_READ: begin
                if (word_last)
                    r_state <= R_SEND;
                else
                    r_lane <= r_lane + 1'b1;
                case (r_index)
                    14'h0000: s_axi_rdata[32*r_lane +: 32] <= 32'h4c333343;  // "C33L"
                    14'h0001: s_axi_rdata[32*r_lane +: 32] <= {26'b0, fwd_hold, stop_irq_enable,
                                              console_irq_enable, forward_irq_enable,
                                              extended, run};
                    14'h0002: s_axi_rdata[32*r_lane +: 32] <= status;
                    14'h0003: s_axi_rdata[32*r_lane +: 32] <= entry;
                    14'h0004: s_axi_rdata[32*r_lane +: 32] <= device_tree;
                    14'h0005: s_axi_rdata[32*r_lane +: 32] <= ram_base[31:0];
                    14'h0006: s_axi_rdata[32*r_lane +: 32] <= ram_base[63:32];
                    14'h0007: s_axi_rdata[32*r_lane +: 32] <= {27'b0, input_lines};
                    14'h0008: begin
                        s_axi_rdata[32*r_lane +: 32] <= {23'b0, console_valid, console_data};
                        console_pop <= console_valid;
                    end
                    14'h000a: s_axi_rdata[32*r_lane +: 32] <= {fwd_busy, fwd_store, fwd_size, 8'b0, fwd_offset};
                    14'h000b: s_axi_rdata[32*r_lane +: 32] <= fwd_wdata;
                    14'h000d: s_axi_rdata[32*r_lane +: 32] <= df_pc;
                    14'h000e: s_axi_rdata[32*r_lane +: 32] <= df_psr;
                    14'h000f: s_axi_rdata[32*r_lane +: 32] <= df_address;
                    14'h0010: s_axi_rdata[32*r_lane +: 32] <= {22'b0, df_stage, df_vector};
                    14'h0011: s_axi_rdata[32*r_lane +: 32] <= run_clocks;
                    14'h0012: s_axi_rdata[32*r_lane +: 32] <= CLOCK_HZ;
                    14'h0013: s_axi_rdata[32*r_lane +: 32] <= axi_errors;
                    14'h0014: s_axi_rdata[32*r_lane +: 32] <= {20'b0, ram_mib};
                    14'h0015: s_axi_rdata[32*r_lane +: 32] <= {wt_first, 4'b0};
                    14'h0016: s_axi_rdata[32*r_lane +: 32] <= {wt_end, 4'b0};
                    14'h0017: s_axi_rdata[32*r_lane +: 32] <= {24'h4d4150, 7'b0, mapped};
                    14'h0018: s_axi_rdata[32*r_lane +: 32] <= {17'b0, map_count};
                    default: s_axi_rdata[32*r_lane +: 32] <= 0;
                endcase
            end
            R_SEND: if (s_axi_rready) begin
                if (r_last)
                    r_state <= R_IDLE;
                else begin
                    r_addr[11:0] <= r_next;
                    r_left <= r_left - 1'b1;
                    r_lane <= r_next[3:2];
                    r_state <= R_READ;
                end
            end
            default: r_state <= R_IDLE;
        endcase
    end
endmodule
