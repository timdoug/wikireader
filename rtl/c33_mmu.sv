// Address translation for the extended C33 core (kv260/MMU.md, section 5).
//
// The unit sits between the instruction and data ports of the core and the
// first-level cache, and passes both through unchanged while translation is
// off. Each port compares the tag and permissions from one micro-TLB
// entry on the address path. A miss checks the shared TLB's 4 KiB and
// 4 MiB banks in parallel. The walker reads the page tables through
// the data port on a shared miss. A data miss holds d_busy until the
// translation is complete. The core repeats a missed fetch until it
// succeeds or the walker records a fault. A fetch fault only raises
// an exception when the instruction reaches execute.
//
// The direct-mapped micro-TLBs hold 16 fetch, 64 load and 64 store
// entries. They can outlive a shared eviction. PTBR and MMUCR writes
// clear all three sets of valid bits. A tlbi also clears both shared
// banks. TLB_ENTRIES is the size of each bank, a power of two from
// 2 through 512.
module c33_mmu #(
    parameter TLB_ENTRIES = 32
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
    input  wire [3:0]  i_hint,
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
    input  wire [5:0]  d_hint,         // slot index, independent of d_req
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
    output wire [31:0] d_paddr,        // translated accesses only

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

    wire [7:0] asid = ptbr[7:0];

    // A fetch that misses the fetch micro-TLB leaves its page here, and
    // the TLB is searched for it in the next cycle.
    reg if_pending;
    reg [19:0] if_vpn;

    // A root leaf translates the whole 4 MiB region. The low ten
    // bits of the physical page number then come from the request.
    function automatic match_vpn(input [19:0] tag, input [19:0] vpn, input mega);
        match_vpn = tag[19:10] == vpn[19:10] && (mega || tag[9:0] == vpn[9:0]);
    endfunction

    function automatic [31:0] translate(input [19:0] ppn, input [31:0] va, input mega);
        translate = {ppn[19:10], mega ? va[21:12] : ppn[9:0], va[11:0]};
    endfunction

    // Each bank indexes its own page size. Store tags, ASIDs, PPNs
    // and permissions together in dual-read distributed RAM. Only
    // the valid bits need a parallel clear on tlbi.
    typedef struct packed {
        logic [19:IW] tag;
        logic [7:0] asid;
        logic [19:0] ppn;
        logic [7:0] flags;
    } page_t;
    typedef struct packed {
        logic [19:10+IW] tag;
        logic [7:0] asid;
        logic [19:10] ppn;
        logic [7:0] flags;
    } mega_t;
    if (TLB_ENTRIES != (1 << IW) || IW < 1 || IW > 9)
        initial $error("TLB_ENTRIES must be a power of two from 2 to 512");
    page_t pages [0:TLB_ENTRIES-1];
    mega_t megas [0:TLB_ENTRIES-1];
    reg [TLB_ENTRIES-1:0] page_live, mega_live;

    // Fold in the next VPN bits so pages a bank's span apart needn't
    // alias. The stored tag contains those bits, so a matching tag and
    // index still identify every bit of the VPN.
    function automatic [IW-1:0] page_index(input [19:0] vpn);
        page_index = vpn[IW-1:0] ^ vpn[2*IW-1:IW];
    endfunction

    // A data micro-TLB miss, searched in the shared arrays on the
    // next clock. Keep the full address adder and request gating off
    // both the shared lookup and the micro-TLB RAM write enables.
    reg df_pending;
    reg [19:0] df_vpn;
    reg [6:0] df_slot;
    wire [1:0] hit;
    wire [28:0] entries [0:1];
    for (genvar port = 0; port < 2; port = port + 1) begin : lookup
        wire [19:0] vpn = port == 0 ? if_vpn : df_vpn;
        wire [IW-1:0] pi = page_index(vpn);
        wire [IW-1:0] mi = vpn[10+:IW];
        wire page_t p = pages[pi];
        wire mega_t m = megas[mi];
        wire ph = page_live[pi] && p.tag == vpn[19:IW] && (p.flags[5] || p.asid == asid);
        wire mh = mega_live[mi] && m.tag == vpn[19:10+IW] && (m.flags[5] || m.asid == asid);
        assign hit[port] = ph || mh;
        assign entries[port] = ph ? {1'b0, p.ppn, p.flags} : {1'b1, m.ppn, 10'b0, m.flags};
    end
    wire i_hit = hit[0];
    wire d_hit = hit[1];
    wire [28:0] i_entry = entries[0];
    wire [28:0] d_entry = entries[1];

    // A failed walk, kept for the port that asked for it.
    reg ifault_valid, dfault_valid;
    reg [19:0] ifault_vpn, dfault_vpn;
    reg [3:0] ifault_cause, dfault_cause;

    // ------------------------------------------------------------------
    // Data port
    // ------------------------------------------------------------------
    // A failed walk is recorded only for a page the TLB doesn't hold: a fill
    // of the recorded page clears the record. So a page is either in the
    // TLB or recorded, and on each port the micro-TLB and the record decide
    // alone.
    // Give load and store streams separate slots. A read-modify-write
    // uses the store half. The hint only selects a candidate. Check the
    // complete VPN and remember the requesting slot across a walk.
    reg [127:0] u_live;
    reg [48:0] u_entry [0:127];
    wire u_store = d_access[1];
    wire [6:0] u_index = {u_store, d_hint};
    wire u_valid = u_live[u_index];
    wire [19:0] u_vpn, u_ppn;
    wire u_mega;
    wire [7:0] u_flags;
    assign {u_vpn, u_mega, u_ppn, u_flags} = u_entry[u_index];
    wire d_translate = xlat_on && !d_phys;
    wire u_hit = u_valid && match_vpn(u_vpn, d_addr[31:12], u_mega);
    wire [3:0] d_check = check(u_flags, d_access, d_user);
    wire d_recorded = dfault_valid && dfault_vpn == d_addr[31:12];
    assign d_xlat_ok = !d_translate || (u_hit && d_check == 0);
    assign d_fault = d_translate && (u_hit ? d_check != 0 : d_recorded);
    assign d_cause = u_hit ? d_check : dfault_cause;
    assign d_paddr = translate(u_ppn, d_addr, u_mega);
    // The TLB entry for a requested page the micro-TLB lacks.
    // Every access, including a translation-only probe, presents d_req.
    // Keep the SC physical-address comparison off the RAM write enable.
    wire u_fill = df_pending && d_hit;

    localparam [2:0] W_IDLE = 0, W_ROOT = 1, W_ROOT_WAIT = 2, W_LEAF = 3, W_LEAF_WAIT = 4,
                     W_COMMIT = 5;
    reg [2:0] walk;
    reg walk_data, walk_fill_ok, walk_record_ok, walk_global;
    reg [6:0] walk_slot;
    // Capture both possible miss addresses while idle. The match on
    // the data port then selects one registered bit, without driving
    // every bit of the page-table address on the same cycle.
    reg [19:0] walk_d_vpn, walk_i_vpn;
    // The walk reads the root first. A valid table entry supplies
    // the base for the second read in exactly the same bit positions.
    reg [31:0] pte;
    wire [19:0] walk_table = pte[29:10];
    wire [19:0] walk_vpn = walk_data ? walk_d_vpn : walk_i_vpn;
    wire [9:0] walk_index = walk == W_ROOT ? walk_vpn[19:10] : walk_vpn[9:0];
    wire [31:0] walk_addr = {walk_table, walk_index, 2'b0};
    wire walking = walk != W_IDLE;

    // Core requests go out while the walker is idle. The walker reads only
    // once the last core request has been answered, so the answers on the
    // shared port arrive in request order.
    reg core_out;
    wire core_send = d_req && d_xlat_ok && !d_probe && !walking;
    wire walk_send = (walk == W_ROOT || walk == W_LEAF) && !core_out;
    assign m_d_req = core_send || walk_send;
    assign m_d_write = walk_send ? 1'b0 : d_write;
    assign m_d_addr = walk_send ? walk_addr : d_translate ? d_paddr : d_addr;
    assign m_d_size = walk_send ? 2'd2 : d_size;
    assign m_d_wdata = d_wdata;
    // Probes share the port's backpressure even though core_send
    // suppresses their memory access. This keeps the SC reservation
    // comparison off the stall path to the register file.
    // Check the permissions alongside the two parts of the VPN.
    // Keep the late address comparison out of the fault priority
    // encoder and combine it with backpressure in the last LUT.
    // Group three-bit comparisons into individual LUTs. Both
    // halves of the VPN check can then complete one LUT later.
    (* keep = "true" *) wire [3:0] same_high, same_low;
    for (genvar i = 0; i < 3; i = i + 1) begin : compare_vpn
        assign same_high[i] = d_addr[22+3*i +: 3] == u_vpn[10+3*i +: 3];
        assign same_low[i] = d_addr[12+3*i +: 3] == u_vpn[3*i +: 3];
    end
    assign same_high[3] = d_addr[31] == u_vpn[19];
    assign same_low[3] = d_addr[21] == u_vpn[9];
    (* keep = "true" *) wire u_upper = &same_high;
    (* keep = "true" *) wire u_lower = u_mega || &same_low;
    (* keep = "true" *) wire u_allowed = u_valid && d_check == 0;
    (* keep = "true" *) wire blocked = walking || m_d_busy || (d_translate && !u_allowed);
    assign d_busy = blocked || (d_translate && !(u_upper && u_lower));
`ifdef VERILATOR
    always @(posedge clk)
        if (!reset && d_busy != (!d_xlat_ok || walking || m_d_busy))
            $fatal(1, "wrong MMU backpressure at %08x", d_addr);
`endif
    assign d_ready = m_d_ready && core_out;
    assign d_rdata = m_d_rdata;
    wire core_accepted = core_send && !m_d_busy && (!core_out || m_d_ready);

    // ------------------------------------------------------------------
    // Instruction port
    // ------------------------------------------------------------------
    reg [15:0] iu_live;
    reg [48:0] iu_entry [0:15];
    wire [3:0] iu_index = i_hint;
    wire iu_valid = iu_live[iu_index];
    wire [19:0] iu_vpn, iu_ppn;
    wire [7:0] iu_flags;
    wire iu_mega;
    assign {iu_vpn, iu_mega, iu_ppn, iu_flags} = iu_entry[iu_index];
    wire iu_hit = iu_valid && match_vpn(iu_vpn, i_addr[31:12], iu_mega);
    wire [3:0] i_check = check(iu_flags, ACC_FETCH, i_user);
    wire i_recorded = ifault_valid && ifault_vpn == i_addr[31:12];
    // Check the instruction page and permissions in parallel.
    (* keep = "true" *) wire iu_upper = iu_vpn[19:10] == i_addr[31:22];
    (* keep = "true" *) wire iu_lower = iu_mega || iu_vpn[9:0] == i_addr[21:12];
    (* keep = "true" *) wire iu_allowed = iu_valid && i_check == 0;
    wire i_pass = !xlat_on || (iu_upper && iu_lower && iu_allowed);
`ifdef VERILATOR
    always @(posedge clk)
        if (!reset && xlat_on && i_pass != (iu_hit && i_check == 0))
            $fatal(1, "incorrect instruction page check at %08x", i_addr);
`endif
    wire i_bad = xlat_on && (iu_hit ? i_check != 0 : i_recorded);
    assign m_i_req = i_req && i_pass;
    assign m_i_addr = xlat_on ? translate(iu_ppn, i_addr, iu_mega) : i_addr;
    // The core drops the request it makes in a cycle that answers its
    // previous fetch as not ready, and requests the unanswered address
    // again in the cycle after. A miss is searched for in that middle
    // cycle, so the entry is in the micro-TLB when the fetch is repeated,
    // and the dropped request is not searched for, so it can't replace the
    // entry. i_out is set for a request the core keeps.
    reg i_out;
    wire i_unanswered = i_out && !i_ready;
    wire i_miss = i_req && xlat_on && !iu_hit && !i_unanswered;
    wire iu_fill = if_pending && i_hit;
    reg i_sent, i_faulted;
    reg [3:0] i_fault_cause;
    assign i_ready = i_sent ? m_i_ready : i_faulted;
    // The core turns a fault into a faulting nop in its fetch queue.
    // Keep the cache data independent of the translation handshake.
    assign i_rdata = m_i_rdata;
    assign i_upper = m_i_upper;
    assign i_fault = !i_sent && i_faulted;
    assign i_cause = i_fault_cause;

    wire cancel_data = tlb_flush || walk_abort || fault_clear;
    wire d_wants_walk = df_pending && !d_hit && !cancel_data;
    always @(posedge clk) begin
        df_pending <= !reset && !cancel_data && !walking && !df_pending &&
                      d_req && d_translate && !u_hit && !d_recorded;
        df_slot <= u_index;
        df_vpn <= d_addr[31:12];
    end
    wire i_wants_walk = if_pending && xlat_on && !i_hit &&
                        !(ifault_valid && ifault_vpn == if_vpn);
    // An abort also covers the edge that would start the walk.
    // Otherwise it can capture the outgoing PTBR here and use the
    // incoming ASID when it installs the translation.
    wire start_walk = (d_wants_walk || i_wants_walk) && !tlb_flush && !walk_abort;

`ifdef VERILATOR
    // Count a walk once, at dispatch. A stalled request can remain
    // asserted throughout the walk.
    wire [3:0] profile_tlb /* verilator public_flat_rd */ =
        {iu_fill, u_fill, walking, !walking && start_walk};
`endif

    // A root entry: a leaf (megapage), a pointer to a second-level table,
    // or a fault. A second-level entry: a leaf or a fault.
    // Only the decision to follow a table pointer needs to be made
    // directly from the RAM output. Register the final response before
    // checking it and driving the tag array's write enables.
    wire root_table = m_d_rdata[31:30] == 0 && m_d_rdata[7:6] == 0 &&
                      m_d_rdata[4:0] == 5'b00001;
    reg root_response;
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

    // Both levels feed one synchronous write port. Keep the two reads
    // asynchronous so the micro-TLBs capture the result on the lookup edge.
    wire [3:0] walk_cause = root_response ? root_cause : leaf_cause;
    wire [19:0] walk_ppn = pte[29:10];
    wire [7:0] walk_flags = pte[7:0] | (!root_response && walk_global ? PTE_G : 8'h00);
    wire walk_done = walk == W_COMMIT;
    wire tlb_fill = walk_done && walk_fill_ok && walk_cause == 0;

    wire [IW-1:0] walk_pi = page_index(walk_vpn);
    wire [IW-1:0] walk_mi = walk_vpn[10+:IW];
    wire page_t walk_page = {walk_vpn[19:IW], asid, walk_ppn, walk_flags};
    always @(posedge clk) begin
        if (tlb_fill && root_response)
            megas[walk_mi] <= {walk_vpn[19:10+IW], asid, walk_ppn[19:10], walk_flags};
        if (tlb_fill && !root_response)
            pages[walk_pi] <= walk_page;
        if (reset || tlb_flush) begin
            page_live <= 0;
            mega_live <= 0;
        end else if (tlb_fill) begin
            if (root_response)
                mega_live[walk_mi] <= 1;
            else
                page_live[walk_pi] <= 1;
        end
    end

    // Forward a successful walk to the requesting micro-TLB in the
    // commit cycle. Each port has one write, so a simultaneous shared
    // hit can retry while the walk result takes priority.
    wire u_put = tlb_fill ? walk_data : u_fill;
    wire [6:0] u_slot = tlb_fill ? walk_slot : df_slot;
    wire [48:0] u_new = tlb_fill ?
        {walk_vpn, root_response, walk_ppn, walk_flags} : {df_vpn, d_entry};
    wire iu_put = tlb_fill ? !walk_data : iu_fill;
    wire [3:0] iu_slot = tlb_fill ? walk_vpn[3:0] : if_vpn[3:0];
    wire [48:0] iu_new = tlb_fill ?
        {walk_vpn, root_response, walk_ppn, walk_flags} : {if_vpn, i_entry};
    always @(posedge clk)
        if (!reset && iu_put)
            iu_entry[iu_slot] <= iu_new;
    always @(posedge clk)
        if (!reset && u_put)
            u_entry[u_slot] <= u_new;

    always @(posedge clk) begin
        if (reset) begin
            u_live <= 0;
            walk_slot <= 0;
            iu_live <= 0;
            walk <= W_IDLE;
            walk_data <= 0;
            walk_fill_ok <= 0;
            walk_record_ok <= 0;
            walk_global <= 0;
            pte <= 0;
            root_response <= 0;
            walk_d_vpn <= 0;
            walk_i_vpn <= 0;
            core_out <= 0;
            ifault_valid <= 0;
            dfault_valid <= 0;
            ifault_vpn <= 0;
            dfault_vpn <= 0;
            ifault_cause <= 0;
            dfault_cause <= 0;
            i_out <= 0;
            if_pending <= 0;
            if_vpn <= 0;
            i_sent <= 0;
            i_faulted <= 0;
            i_fault_cause <= 0;
        end else begin
            i_out <= i_req && !i_unanswered;
            if_pending <= i_miss && !tlb_flush && !walk_abort;
            if_vpn <= i_addr[31:12];
            i_sent <= m_i_req;
            i_faulted <= i_req && i_bad;
            i_fault_cause <= iu_hit ? i_check : ifault_cause;

            if (u_put)
                u_live[u_slot] <= 1;
            if (iu_put)
                iu_live[iu_slot] <= 1;

            if (core_accepted)
                core_out <= 1;
            else if (m_d_ready)
                core_out <= 0;

            case (walk)
                W_IDLE: begin
                    walk_data <= d_wants_walk;
                    walk_slot <= df_slot;
                    walk_d_vpn <= df_vpn;
                    walk_i_vpn <= if_vpn;
                    pte <= {2'b0, ptbr[31:12], 10'b0};
                    if (start_walk) begin
                        walk <= W_ROOT;
                        walk_fill_ok <= 1;
                        walk_record_ok <= 1;
                    end
                end
                W_ROOT: if (walk_send && !m_d_busy) walk <= W_ROOT_WAIT;
                W_LEAF: if (walk_send && !m_d_busy) walk <= W_LEAF_WAIT;
                W_ROOT_WAIT, W_LEAF_WAIT: if (m_d_ready) begin
                    // Capture every response. Only the next state needs
                    // the table-pointer test on the RAM output path.
                    pte <= m_d_rdata;
                    root_response <= walk == W_ROOT_WAIT;
                    if (walk == W_ROOT_WAIT)
                        walk_global <= m_d_rdata[5];
                    walk <= walk == W_ROOT_WAIT && root_table ? W_LEAF : W_COMMIT;
                end
                default: walk <= W_IDLE;
            endcase

            if (walk_done && walk_cause != 0 && walk_record_ok) begin
                if (walk_data) begin
                    dfault_valid <= 1;
                    dfault_vpn <= walk_vpn;
                    dfault_cause <= walk_cause;
                end else begin
                    ifault_valid <= 1;
                    ifault_vpn <= walk_vpn;
                    ifault_cause <= walk_cause;
                end
            end
            if (tlb_fill) begin
                if (dfault_valid && match_vpn(dfault_vpn, walk_vpn, root_response))
                    dfault_valid <= 0;
                if (ifault_valid && match_vpn(ifault_vpn, walk_vpn, root_response))
                    ifault_valid <= 0;
            end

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
            if (tlb_flush || walk_abort) begin
                u_live <= 0;
                iu_live <= 0;
            end
            if (tlb_flush || walk_abort || fault_clear) begin
                ifault_valid <= 0;
                dfault_valid <= 0;
            end
            if (fetch_restart)
                ifault_valid <= 0;
        end
    end
endmodule
