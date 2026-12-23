// Address translation for the extended C33 core (kv260/MMU.md, section 5).
//
// The unit sits between the instruction and data ports of the core and the
// first-level cache, and passes both through unchanged while translation is
// off. With translation on, the address on each port is looked up in one
// fully associative TLB of 4 KiB and 4 MiB pages. A data miss holds
// d_busy while the walker reads the Sv32 tables through the data port, so
// the core commits the step only after the translation is complete. A
// fetch that misses is answered as not ready, and the core requests it
// again until the walk completes. A failed walk is recorded per port: an
// access to the page of the data record sets d_fault, and a fetch from the
// page of the fetch record returns a faulting word, which raises a page
// fault only in execute.
//
// Fetches, loads and stores have one micro-TLB entry each. The core's
// issue and fault decisions and the physical address depend on one page
// compare and the selected entry. An access to another page holds d_busy,
// or answers the fetch as not ready, for a cycle while the shared entry
// is copied into the micro-TLB. A tlbi or a PTBR or MMUCR write clears
// all three. A successful walk replaces the requesting entry and clears
// the others.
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
    reg              tlb_global [0:TLB_ENTRIES-1];
    reg              tlb_mega  [0:TLB_ENTRIES-1];
    reg [28:0]       tlb_entry [0:TLB_ENTRIES-1];
    reg [7:0]        tlb_asid  [0:TLB_ENTRIES-1];
    reg [IW-1:0]     tlb_next;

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

    // Compare tags in parallel, but select only an index on each port.
    // The page number and permissions can then live in dual-read LUT RAM
    // instead of passing through two full-width priority muxes.
    reg i_hit, d_hit;
    reg [IW-1:0] i_index, d_index;
    integer e;
    always @* begin
        i_hit = 0;
        d_hit = 0;
        i_index = 0;
        d_index = 0;
        for (e = 0; e < TLB_ENTRIES; e = e + 1) begin
            if (tlb_valid[e] && (tlb_global[e] || tlb_asid[e] == asid)) begin
                if (match_vpn(tlb_vpn[e], if_vpn, tlb_mega[e])) begin
                    i_hit = 1;
                    i_index = e[IW-1:0];
                end
                if (match_vpn(tlb_vpn[e], d_addr[31:12], tlb_mega[e])) begin
                    d_hit = 1;
                    d_index = e[IW-1:0];
                end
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
    // A failed walk is recorded only for a page the TLB doesn't hold: a fill
    // of the recorded page clears the record. So a page is either in the
    // TLB or recorded, and on each port the micro-TLB and the record decide
    // alone.
    // Loads and stores often follow different pages in lockstep. Pick
    // the entry from the access type before the address adder finishes.
    reg [1:0] u_live;
    reg [48:0] u_entry [0:1];
    wire u_store = d_access[1];
    wire u_valid = u_live[u_store];
    wire [19:0] u_vpn, u_ppn;
    wire u_mega;
    wire [7:0] u_flags;
    assign {u_vpn, u_mega, u_ppn, u_flags} = u_entry[u_store];
    wire d_translate = xlat_on && !d_phys;
    wire u_hit = u_valid && match_vpn(u_vpn, d_addr[31:12], u_mega);
    wire [3:0] d_check = check(u_flags, d_access, d_user);
    wire d_recorded = dfault_valid && dfault_vpn == d_addr[31:12];
    assign d_xlat_ok = !d_translate || (u_hit && d_check == 0);
    assign d_fault = d_translate && (u_hit ? d_check != 0 : d_recorded);
    assign d_cause = u_hit ? d_check : dfault_cause;
    assign d_paddr = d_translate ? translate(u_ppn, d_addr, u_mega) : d_addr;
    // The TLB entry for a requested page the micro-TLB lacks.
    wire u_fill = (d_req || d_probe) && d_translate && !u_hit && d_hit;

    localparam [2:0] W_IDLE = 0, W_ROOT = 1, W_ROOT_WAIT = 2, W_LEAF = 3, W_LEAF_WAIT = 4,
                     W_COMMIT = 5;
    reg [2:0] walk;
    reg walk_data, walk_store, walk_fill_ok, walk_record_ok, walk_global;
    // Capture both possible miss addresses while idle. The match on
    // the data port then selects one registered bit, without driving
    // every bit of the page-table address on the same cycle.
    reg [19:0] walk_d_vpn, walk_i_vpn, walk_table;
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
    reg iu_valid, iu_mega;
    reg [19:0] iu_vpn, iu_ppn;
    reg [7:0] iu_flags;
    wire iu_hit = iu_valid && match_vpn(iu_vpn, i_addr[31:12], iu_mega);
    wire [3:0] i_check = check(iu_flags, ACC_FETCH, i_user);
    wire i_recorded = ifault_valid && ifault_vpn == i_addr[31:12];
    wire i_pass = !xlat_on || (iu_hit && i_check == 0);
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
    assign i_rdata = i_sent ? m_i_rdata : 16'h0000;
    assign i_upper = i_sent ? m_i_upper : 16'h0000;
    assign i_fault = !i_sent && i_faulted;
    assign i_cause = i_fault_cause;

    wire d_wants_walk = d_req && d_translate && !d_hit && !d_recorded;
    wire i_wants_walk = if_pending && xlat_on && !i_hit &&
                        !(ifault_valid && ifault_vpn == if_vpn);

`ifdef VERILATOR
    // Count a walk once, at dispatch. A stalled request can remain
    // asserted throughout the walk.
    wire [3:0] profile_tlb /* verilator public_flat_rd */ =
        {iu_fill, u_fill, walking, !walking && (d_wants_walk || i_wants_walk)};
`endif

    // A root entry: a leaf (megapage), a pointer to a second-level table,
    // or a fault. A second-level entry: a leaf or a fault.
    // Only the decision to follow a table pointer needs to be made
    // directly from the RAM output. Register the final response before
    // checking it and driving the tag array's write enables.
    wire root_table = m_d_rdata[31:30] == 0 && m_d_rdata[7:6] == 0 &&
                      m_d_rdata[4:0] == 5'b00001;
    reg [31:0] pte;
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

    always @(posedge clk)
        if (!reset && tlb_fill)
            tlb_entry[tlb_next] <= {root_response, walk_ppn, walk_flags};

    wire [28:0] i_entry = tlb_entry[i_index];
    wire [28:0] d_entry = tlb_entry[d_index];

    // A walk result supersedes any shared hit. Give the two data
    // entries one write port so they can share distributed RAM.
    wire u_put = tlb_fill ? walk_data : u_fill;
    wire u_slot = tlb_fill ? walk_store : u_store;
    wire [48:0] u_new = tlb_fill ?
        {walk_vpn, root_response, walk_ppn, walk_flags} : {d_addr[31:12], d_entry};
    always @(posedge clk)
        if (!reset && u_put)
            u_entry[u_slot] <= u_new;

    integer k;
    always @(posedge clk) begin
        if (reset) begin
            for (k = 0; k < TLB_ENTRIES; k = k + 1)
                tlb_valid[k] <= 0;
            tlb_next <= 0;
            u_live <= 0;
            walk_store <= 0;
            iu_valid <= 0;
            iu_vpn <= 0;
            iu_mega <= 0;
            iu_ppn <= 0;
            iu_flags <= 0;
            walk <= W_IDLE;
            walk_data <= 0;
            walk_fill_ok <= 0;
            walk_record_ok <= 0;
            walk_global <= 0;
            pte <= 0;
            root_response <= 0;
            walk_d_vpn <= 0;
            walk_i_vpn <= 0;
            walk_table <= 0;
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
            if_pending <= i_miss;
            if_vpn <= i_addr[31:12];
            i_sent <= m_i_req;
            i_faulted <= i_req && i_bad;
            i_fault_cause <= iu_hit ? i_check : ifault_cause;

            if (u_fill)
                u_live[u_store] <= 1;
            if (iu_fill) begin
                iu_valid <= 1;
                iu_vpn <= if_vpn;
                {iu_mega, iu_ppn, iu_flags} <= i_entry;
            end

            if (core_accepted)
                core_out <= 1;
            else if (m_d_ready)
                core_out <= 0;

            case (walk)
                W_IDLE: begin
                    walk_data <= d_wants_walk;
                    walk_store <= u_store;
                    walk_d_vpn <= d_addr[31:12];
                    walk_i_vpn <= if_vpn;
                    walk_table <= ptbr[31:12];
                    if (d_wants_walk || i_wants_walk) begin
                        walk <= W_ROOT;
                        walk_fill_ok <= 1;
                        walk_record_ok <= 1;
                    end
                end
                W_ROOT: if (walk_send && !m_d_busy) walk <= W_ROOT_WAIT;
                W_LEAF: if (walk_send && !m_d_busy) walk <= W_LEAF_WAIT;
                W_ROOT_WAIT, W_LEAF_WAIT: if (m_d_ready) begin
                    if (walk == W_ROOT_WAIT && root_table) begin
                        walk <= W_LEAF;
                        walk_global <= m_d_rdata[5];
                        walk_table <= m_d_rdata[29:10];
                    end else begin
                        pte <= m_d_rdata;
                        root_response <= walk == W_ROOT_WAIT;
                        walk <= W_COMMIT;
                    end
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
                // Forward the entry to the requesting port. The commit
                // cycle takes the place of its shared TLB lookup.
                u_live <= walk_data ? (walk_store ? 2'b10 : 2'b01) : 2'b00;
                iu_valid <= !walk_data;
                if (!walk_data) begin
                    iu_vpn <= walk_vpn;
                    {iu_mega, iu_ppn, iu_flags} <= {root_response, walk_ppn, walk_flags};
                end
                tlb_valid[tlb_next] <= 1;
                tlb_vpn[tlb_next] <= walk_vpn;
                tlb_mega[tlb_next] <= root_response;
                tlb_global[tlb_next] <= walk_flags[5];
                tlb_asid[tlb_next] <= asid;
                tlb_next <= tlb_next + 1'b1;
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
            if (tlb_flush)
                for (k = 0; k < TLB_ENTRIES; k = k + 1)
                    tlb_valid[k] <= 0;
            if (tlb_flush || walk_abort) begin
                u_live <= 0;
                iu_valid <= 0;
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
