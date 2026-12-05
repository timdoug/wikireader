// Address translation for the extended C33 core (kv260/MMU.md, section 5).
//
// The unit sits between the instruction and data ports of the core and the
// first-level cache, and passes both through unchanged while translation is
// off. With translation on, the address on each port is looked up in one
// fully associative TLB of 4 KiB pages. A data access that misses holds
// d_busy while the walker reads the Sv32 tables through the data port, so
// the core commits the step only after the translation is complete. A
// fetch that misses is answered as not ready, and the core requests it
// again until the walk completes. A failed walk is recorded per port: an
// access to the page of the data record sets d_fault, and a fetch from the
// page of the fetch record returns a faulting word, which raises a page
// fault only in execute.
module c33_mmu #(
    parameter TLB_ENTRIES = 16
) (
    input  wire        clk,
    input  wire        reset,

    // Translation state from the core.
    input  wire        xlat_on,        // extended mode, MMUCR.E and not debug mode
    input  wire [31:0] ptbr,           // root table address and ASID
    input  wire        tlb_flush,      // tlbi: every entry, and a walk in progress
    input  wire        walk_abort,     // PTBR or MMUCR written: a walk in progress
    input  wire        fault_clear,    // exception entry or reti
    input  wire        fetch_restart,  // the queued fetches were discarded

    // Core instruction port.
    input  wire        i_req,
    input  wire [31:0] i_addr,
    input  wire        i_user,
    output wire        i_ready,
    output wire [15:0] i_rdata,
    output wire [15:0] i_upper,
    output wire        i_fault,
    output wire [3:0]  i_cause,

    // Core data port. d_fault, d_cause, d_xlat_ok and d_paddr depend only
    // on the address and the access, never on d_req.
    input  wire        d_req,
    input  wire        d_write,
    input  wire [31:0] d_addr,
    input  wire [1:0]  d_size,
    input  wire [31:0] d_wdata,
    input  wire [1:0]  d_access,       // 0 fetch, 1 load, 2 store, 3 read-modify-write
    input  wire        d_user,
    input  wire        d_probe,        // translate and check without an access
    input  wire        d_phys,         // a physical access: vectors, the debug area
    output wire        d_busy,
    output wire        d_ready,
    output wire [31:0] d_rdata,
    output wire        d_fault,
    output wire [3:0]  d_cause,
    output wire        d_xlat_ok,
    output wire [31:0] d_paddr,

    // Memory ports, with the same protocol as the core ports.
    output wire        m_i_req,
    output wire [31:0] m_i_addr,
    input  wire        m_i_ready,
    input  wire [15:0] m_i_rdata,
    input  wire [15:0] m_i_upper,

    output wire        m_d_req,
    output wire        m_d_write,
    output wire [31:0] m_d_addr,
    output wire [1:0]  m_d_size,
    output wire [31:0] m_d_wdata,
    input  wire        m_d_busy,
    input  wire        m_d_ready,
    input  wire [31:0] m_d_rdata
);
    // PTE flags: V 0, R 1, W 2, X 3, U 4, G 5, A 6, D 7.
    localparam [7:0] PTE_G = 8'h20;
    localparam [3:0] CAUSE_ROOT = 1, CAUSE_LEAF = 2, CAUSE_PERMISSION = 3, CAUSE_USER = 4,
                     CAUSE_ACCESSED = 5, CAUSE_DIRTY = 6, CAUSE_MEGAPAGE = 7, CAUSE_PHYSICAL = 9;
    localparam [1:0] ACC_FETCH = 0, ACC_LOAD = 1;
    localparam integer IW = $clog2(TLB_ENTRIES);

    // The order in which section 5.3's checks report their causes.
    function automatic [3:0] check(input [7:0] flags, input [1:0] access, input user);
        if (user && !flags[4])
            check = CAUSE_USER;
        else if (!user && access == ACC_FETCH && flags[4])
            check = CAUSE_USER;
        else if (access == ACC_FETCH ? !flags[3] : access == ACC_LOAD ? !flags[1] : !flags[2])
            check = CAUSE_PERMISSION;
        else if (!flags[6])
            check = CAUSE_ACCESSED;
        else if (access[1] && !flags[7])
            check = CAUSE_DIRTY;
        else
            check = 0;
    endfunction

    reg              tlb_valid [0:TLB_ENTRIES-1];
    reg [19:0]       tlb_vpn   [0:TLB_ENTRIES-1];
    reg [19:0]       tlb_ppn   [0:TLB_ENTRIES-1];
    reg [7:0]        tlb_flags [0:TLB_ENTRIES-1];
    reg [7:0]        tlb_asid  [0:TLB_ENTRIES-1];
    reg [IW-1:0]     tlb_next;

    wire [7:0] asid = ptbr[7:0];

    reg i_hit, d_hit;
    reg [19:0] i_ppn, d_ppn;
    reg [7:0] i_flags, d_flags;
    integer e;
    always @* begin
        i_hit = 0;
        d_hit = 0;
        i_ppn = 0;
        d_ppn = 0;
        i_flags = 0;
        d_flags = 0;
        for (e = 0; e < TLB_ENTRIES; e = e + 1) begin
            if (tlb_valid[e] && tlb_vpn[e] == i_addr[31:12] &&
                (tlb_flags[e][5] || tlb_asid[e] == asid)) begin
                i_hit = 1;
                i_ppn = tlb_ppn[e];
                i_flags = tlb_flags[e];
            end
            if (tlb_valid[e] && tlb_vpn[e] == d_addr[31:12] &&
                (tlb_flags[e][5] || tlb_asid[e] == asid)) begin
                d_hit = 1;
                d_ppn = tlb_ppn[e];
                d_flags = tlb_flags[e];
            end
        end
    end

    // A failed walk, kept for the port that asked for it.
    reg ifault_valid, dfault_valid;
    reg [19:0] ifault_vpn, dfault_vpn;
    reg [3:0] ifault_cause, dfault_cause;

    // ------------------------------------------------------------------
    // Data port
    // ------------------------------------------------------------------
    wire d_translate = xlat_on && !d_phys;
    wire [3:0] d_check = check(d_flags, d_access, d_user);
    wire d_recorded = dfault_valid && dfault_vpn == d_addr[31:12];
    assign d_xlat_ok = !d_translate || (d_hit && d_check == 0);
    assign d_fault = d_translate && (d_hit ? d_check != 0 : d_recorded);
    assign d_cause = d_hit ? d_check : dfault_cause;
    assign d_paddr = d_translate ? {d_ppn, d_addr[11:0]} : d_addr;

    localparam [2:0] W_IDLE = 0, W_ROOT = 1, W_ROOT_WAIT = 2, W_LEAF = 3, W_LEAF_WAIT = 4;
    reg [2:0] walk;
    reg walk_data, walk_fill_ok, walk_record_ok, walk_global;
    reg [31:0] walk_va;
    reg [31:0] walk_addr;
    wire walking = walk != W_IDLE;

    // Core requests go out while the walker is idle. The walker reads only
    // once the last core request has been answered, so the answers on the
    // shared port arrive in request order.
    reg core_out;
    wire core_send = d_req && d_xlat_ok && !d_probe && !walking;
    wire walk_send = (walk == W_ROOT || walk == W_LEAF) && !core_out;
    assign m_d_req = core_send || walk_send;
    assign m_d_write = walk_send ? 1'b0 : d_write;
    assign m_d_addr = walk_send ? walk_addr : d_paddr;
    assign m_d_size = walk_send ? 2'd2 : d_size;
    assign m_d_wdata = d_wdata;
    assign d_busy = !d_xlat_ok || (!d_probe && (walking || m_d_busy));
    assign d_ready = m_d_ready && core_out;
    assign d_rdata = m_d_rdata;
    wire core_accepted = core_send && !m_d_busy && (!core_out || m_d_ready);

    // ------------------------------------------------------------------
    // Instruction port
    // ------------------------------------------------------------------
    wire [3:0] i_check = check(i_flags, ACC_FETCH, i_user);
    wire i_recorded = ifault_valid && ifault_vpn == i_addr[31:12];
    wire i_pass = !xlat_on || (i_hit && i_check == 0);
    wire i_bad = xlat_on && (i_hit ? i_check != 0 : i_recorded);
    assign m_i_req = i_req && i_pass;
    assign m_i_addr = xlat_on ? {i_ppn, i_addr[11:0]} : i_addr;
    reg i_sent, i_faulted;
    reg [3:0] i_fault_cause;
    assign i_ready = i_sent ? m_i_ready : i_faulted;
    assign i_rdata = i_sent ? m_i_rdata : 16'h0000;
    assign i_upper = i_sent ? m_i_upper : 16'h0000;
    assign i_fault = !i_sent && i_faulted;
    assign i_cause = i_fault_cause;

    wire d_wants_walk = d_req && d_translate && !d_hit && !d_recorded;
    wire i_wants_walk = i_req && xlat_on && !i_hit && !i_recorded;

    // A root entry: a leaf (megapage), a pointer to a second-level table,
    // or a fault. A second-level entry: a leaf or a fault.
    wire [31:0] pte = m_d_rdata;
    wire pte_leaf = pte[1] || pte[2] || pte[3];
    wire pte_wonly = pte[2] && !pte[1];
    reg [3:0] root_cause, leaf_cause;
    always @* begin
        if (!pte[0])
            root_cause = CAUSE_ROOT;
        else if (pte_leaf)
            root_cause = pte[31:30] != 0 ? CAUSE_PHYSICAL :
                         pte[19:10] != 0 ? CAUSE_MEGAPAGE :
                         pte_wonly ? CAUSE_PERMISSION : 4'd0;
        else
            root_cause = (pte[7] || pte[6] || pte[4]) ? CAUSE_PERMISSION :
                         pte[31:30] != 0 ? CAUSE_PHYSICAL : 4'd0;
        if (!pte[0])
            leaf_cause = CAUSE_LEAF;
        else if (!pte_leaf || pte_wonly)
            leaf_cause = CAUSE_PERMISSION;
        else
            leaf_cause = pte[31:30] != 0 ? CAUSE_PHYSICAL : 4'd0;
    end

    task automatic finish_walk(input [3:0] cause, input [19:0] ppn, input [7:0] flags);
        begin
            walk <= W_IDLE;
            if (cause != 0) begin
                if (walk_record_ok && walk_data) begin
                    dfault_valid <= 1;
                    dfault_vpn <= walk_va[31:12];
                    dfault_cause <= cause;
                end else if (walk_record_ok) begin
                    ifault_valid <= 1;
                    ifault_vpn <= walk_va[31:12];
                    ifault_cause <= cause;
                end
            end else if (walk_fill_ok) begin
                tlb_valid[tlb_next] <= 1;
                tlb_vpn[tlb_next] <= walk_va[31:12];
                tlb_ppn[tlb_next] <= ppn;
                tlb_flags[tlb_next] <= flags;
                tlb_asid[tlb_next] <= asid;
                tlb_next <= tlb_next + 1'b1;
            end
        end
    endtask

    integer k;
    always @(posedge clk) begin
        if (reset) begin
            for (k = 0; k < TLB_ENTRIES; k = k + 1)
                tlb_valid[k] <= 0;
            tlb_next <= 0;
            walk <= W_IDLE;
            walk_data <= 0;
            walk_fill_ok <= 0;
            walk_record_ok <= 0;
            walk_global <= 0;
            walk_va <= 0;
            walk_addr <= 0;
            core_out <= 0;
            ifault_valid <= 0;
            dfault_valid <= 0;
            ifault_vpn <= 0;
            dfault_vpn <= 0;
            ifault_cause <= 0;
            dfault_cause <= 0;
            i_sent <= 0;
            i_faulted <= 0;
            i_fault_cause <= 0;
        end else begin
            i_sent <= m_i_req;
            i_faulted <= i_req && i_bad;
            i_fault_cause <= i_hit ? i_check : ifault_cause;

            if (core_accepted)
                core_out <= 1;
            else if (m_d_ready)
                core_out <= 0;

            case (walk)
                W_IDLE: if (d_wants_walk || i_wants_walk) begin
                    walk <= W_ROOT;
                    walk_data <= d_wants_walk;
                    walk_va <= d_wants_walk ? d_addr : i_addr;
                    walk_addr <= {ptbr[31:12], 12'b0} +
                                 {20'b0, d_wants_walk ? d_addr[31:22] : i_addr[31:22], 2'b0};
                    walk_fill_ok <= 1;
                    walk_record_ok <= 1;
                end
                W_ROOT: if (walk_send && !m_d_busy) walk <= W_ROOT_WAIT;
                W_LEAF: if (walk_send && !m_d_busy) walk <= W_LEAF_WAIT;
                W_ROOT_WAIT: if (m_d_ready) begin
                    if (root_cause != 0)
                        finish_walk(root_cause, 20'b0, 8'b0);
                    else if (pte_leaf)
                        finish_walk(0, {pte[29:20], walk_va[21:12]}, pte[7:0]);
                    else begin
                        walk <= W_LEAF;
                        walk_global <= pte[5];
                        walk_addr <= {pte[29:10], 12'b0} + {20'b0, walk_va[21:12], 2'b0};
                    end
                end
                W_LEAF_WAIT: if (m_d_ready)
                    finish_walk(leaf_cause, pte[29:10], pte[7:0] | (walk_global ? PTE_G : 8'h00));
                default: walk <= W_IDLE;
            endcase

            // A tlbi or a new table abandons the walk: the reads finish, and
            // the result is dropped. Exception entry and reti keep the
            // translations but clear the failed-walk records, because the
            // handler may have repaired those entries. A walk that ends in
            // this cycle is undone by the clears below, which follow the fill.
            if ((tlb_flush || walk_abort) && walk != W_IDLE) begin
                walk_fill_ok <= 0;
                walk_record_ok <= 0;
            end
            if (fault_clear && walk != W_IDLE)
                walk_record_ok <= 0;
            if (fetch_restart && walk != W_IDLE && !walk_data)
                walk_record_ok <= 0;
            if (tlb_flush)
                for (k = 0; k < TLB_ENTRIES; k = k + 1)
                    tlb_valid[k] <= 0;
            if (tlb_flush || walk_abort || fault_clear) begin
                ifault_valid <= 0;
                dfault_valid <= 0;
            end
            if (fetch_restart)
                ifault_valid <= 0;
        end
    end
endmodule
