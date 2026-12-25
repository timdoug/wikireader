// Force collisions that are invisible to the architectural lockstep test.
// Count physical table reads, including any spurious walk after a hit.
module mmu_tlb_test #(parameter TLB_ENTRIES = 32);
    // Pages 1 and TLB_ENTRIES collide under XOR indexing in both
    // the simulator's 32-entry banks and the KV260's 64-entry banks.
    localparam [31:0] OTHER = TLB_ENTRIES << 12;
    localparam [31:0] OTHER_MEGA = ((TLB_ENTRIES + 2) << 22) + 'h3000;
    reg clk = 0, reset = 1;
    always #5 clk = !clk;

    reg [31:0] ptbr = 32'h1001;
    reg tlb_flush = 0, walk_abort = 0;
    reg i_req = 0, d_req = 0;
    reg [31:0] i_addr = 0, d_addr = 0;
    reg [1:0] d_access = 1;
    // Use a different slot than the VPN bits would select, even on a
    // miss. A walk must fill the slot that requested it.
    reg [5:0] hint_xor = 6'h19;
    reg [3:0] fetch_hint_xor = 0;
    wire m_i_req, i_fault, d_fault, d_busy, d_xlat_ok, m_d_req, m_d_write;
    wire [31:0] m_i_addr, m_d_addr, d_paddr;
    reg [31:0] m_d_rdata;
    reg m_d_ready = 0;
    c33_mmu #(.TLB_ENTRIES(TLB_ENTRIES)) dut (
        .clk(clk), .reset(reset), .ptbr(ptbr), .xlat_on(1'b1),
        .tlb_flush(tlb_flush), .walk_abort(walk_abort),
        .fault_clear(1'b0), .fetch_restart(1'b0),
        .i_req(i_req), .i_addr(i_addr), .i_user(1'b1), .i_fault(i_fault),
        .i_hint(i_addr[15:12] ^ fetch_hint_xor),
        .m_i_req(m_i_req), .m_i_addr(m_i_addr), .m_i_ready(1'b1),
        .m_i_rdata(16'b0), .m_i_upper(16'b0),
        .d_req(d_req), .d_addr(d_addr), .d_probe(d_req), .d_access(d_access),
        .d_hint(d_addr[17:12] ^ hint_xor),
        .d_user(1'b1), .d_phys(1'b0), .d_write(1'b0), .d_wdata(32'b0), .d_size(2'd2),
        .d_fault(d_fault), .d_xlat_ok(d_xlat_ok), .d_busy(d_busy), .d_paddr(d_paddr),
        .m_d_req(m_d_req), .m_d_addr(m_d_addr), .m_d_write(m_d_write),
        .m_d_busy(1'b0), .m_d_ready(m_d_ready), .m_d_rdata(m_d_rdata)
    );

    reg [31:0] ptes [1024:4095];
    integer reads = 0, before_abort;
    always @(posedge clk) begin
        m_d_ready <= m_d_req;
        if (m_d_req) begin
            if (m_d_write || m_d_addr < 'h1000 || m_d_addr >= 'h4000 || |m_d_addr[1:0])
                $fatal(1, "Unexpected table access at %h", m_d_addr);
            m_d_rdata <= ptes[m_d_addr[13:2]];
            reads <= reads + 1;
        end
    end

    localparam [1:0] FETCH = 0, LOAD = 1, STORE = 2;
    task automatic translate(input [1:0] kind, input [31:0] va, pa, input integer expected);
        integer initial_reads;
        begin
            initial_reads = reads;
            if (kind == FETCH) begin
                i_addr = va;
                i_req = 1;
                do @(posedge clk); while (!m_i_req && !i_fault);
                if (i_fault || m_i_addr !== pa)
                    $fatal(1, "Fetch at %h translated to %h, expected %h", va, m_i_addr, pa);
                @(negedge clk);
                i_req = 0;
            end else begin
                d_access = kind;
                d_addr = va;
                d_req = 1;
                do @(posedge clk); while (d_busy && !d_fault);
                if (d_fault || !d_xlat_ok || d_paddr !== pa)
                    $fatal(1, "Probe at %h translated to %h, expected %h", va, d_paddr, pa);
                @(negedge clk);
                d_req = 0;
            end
            repeat (8) @(negedge clk);
            if (reads - initial_reads != expected)
                $fatal(1, "Access %d at %h took %0d table reads, expected %0d",
                       kind, va, reads - initial_reads, expected);
        end
    endtask

    initial begin
        #10000 $fatal(1, "Translation timed out");
    end
    initial begin
        ptes[1024] = (2 << 10) | 1;
        ptes[1025] = (3 << 10) | 'h21; // Global table pointer
        ptes[1026] = ('h10000 << 10) | 'hdf;
        ptes[1024 + TLB_ENTRIES + 2] = ('h20000 << 10) | 'hdf;
        ptes[2049] = ('h50001 << 10) | 'hdf;
        ptes[2048 + TLB_ENTRIES] = ('h60002 << 10) | 'hdf;
        ptes[2081] = ('h70003 << 10) | 'hdf;
        ptes[3075] = ('h80004 << 10) | 'hdf;
        repeat (3) @(negedge clk);
        reset = 0;

        // The colliding pages have distinct micro-TLB slots.
        // All three ports can keep using an evicted translation.
        translate(LOAD,  'h01004, 'h50001004, 2);
        translate(STORE, 'h01008, 'h50001008, 0);
        translate(FETCH, 'h0100c, 'h5000100c, 0);
        translate(LOAD,  OTHER, 'h60002000, 2);
        // Predict page 1 when fetching OTHER. The old page 1 entry
        // must miss, and the retry must find OTHER in the main TLB.
        i_addr = OTHER + 4;
        fetch_hint_xor = 1;
        i_req = 1;
        @(posedge clk);
        if (m_i_req || i_fault) $fatal(1, "Fetch accepted the wrong page");
        @(negedge clk);
        i_req = 0;
        fetch_hint_xor = 0;
        @(negedge clk);
        translate(FETCH, OTHER + 4, 'h60002004, 0);
        translate(LOAD,  'h01004, 'h50001004, 0);
        translate(STORE, 'h01008, 'h50001008, 0);
        translate(FETCH, 'h0100c, 'h5000100c, 0);
        // VPN 33 differs in the high bit of the load hint.
        translate(LOAD,  'h21000, 'h70003000, 2);
        translate(LOAD,  'h01004, 'h50001004, 0);
        // Force a collision in just the load micro-TLB.
        hint_xor = 6'h39;
        translate(LOAD,  'h21000, 'h70003000, 0);
        hint_xor = 6'h19;
        translate(STORE, 'h01008, 'h50001008, 0);
        translate(LOAD,  'h01004, 'h50001004, 2);
        translate(LOAD,  OTHER, 'h60002000, 0);

        // Change the hint for VPN 1 so it collides with OTHER.
        // The two pages also share their main TLB slot.
        hint_xor = 6'h19 ^ OTHER[17:12] ^ 6'd1;
        translate(LOAD,  'h01004, 'h50001004, 0); // Main TLB hit
        hint_xor = 6'h19;
        translate(LOAD,  OTHER, 'h60002000, 2);

        // Two megapages collide in their own bank. An offset in a
        // different 4 KiB page must still select the right physical page.
        translate(LOAD,  'h00800010, 'h10000010, 1);
        translate(FETCH, 'h00bff00a, 'h103ff00a, 0);
        translate(LOAD,  OTHER_MEGA, 'h20003000, 1);
        translate(FETCH, 'h0080f00a, 'h1000f00a, 0);
        translate(LOAD,  'h00403000, 'h80004000, 2);

        // A new address space keeps global translations but mustn't
        // hit the previous ASID's private page in either level.
        walk_abort = 1;
        @(negedge clk);
        walk_abort = 0;
        ptbr = 'h1002;
        ptes[2049] = ('h90001 << 10) | 'hdf;
        translate(LOAD,  'h00403000, 'h80004000, 0);
        translate(FETCH, 'h0100c, 'h9000100c, 2);
        translate(STORE, 'h01008, 'h90001008, 0);
        tlb_flush = 1;
        @(negedge clk);
        tlb_flush = 0;
        ptes[3075] = ('ha0004 << 10) | 'hdf;
        translate(LOAD, 'h00403000, 'ha0004000, 2);
        translate(LOAD, OTHER_MEGA, 'h20003000, 1);

        // A fetch can miss one clock before a PTBR write. The shared
        // lookup then finishes on the abort edge. Never walk the old
        // root and install the result with the incoming ASID.
        ptes[3072] = ('h30000 << 10) | 'hdf;
        before_abort = reads;
        i_addr = 'h0100c;
        i_req = 1;
        @(negedge clk);
        i_req = 0;
        walk_abort = 1;
        @(negedge clk);
        walk_abort = 0;
        ptbr = 'h3003;
        repeat (10) @(negedge clk);
        if (reads != before_abort)
            $fatal(1, "A walk started on the PTBR write");
        translate(FETCH, 'h0100c, 'h3000100c, 1);

        // A miss presented on a flush mustn't start a walk the
        // following cycle. Reissue it alongside a cold data probe.
        before_abort = reads;
        ptbr = 'h1004;
        i_addr = OTHER;
        i_req = 1;
        tlb_flush = 1;
        @(negedge clk);
        tlb_flush = 0;
        i_req = 0;
        repeat (10) @(negedge clk);
        if (reads != before_abort)
            $fatal(1, "A discarded miss started a walk after invalidation");
        fork
            translate(LOAD, 'h01004, 'h90001004, 4);
            translate(FETCH, OTHER, 'h60002000, 4);
        join
        translate(LOAD, 'h01004, 'h90001004, 0);
        translate(FETCH, OTHER, 'h60002000, 0);
        // A data miss now reaches the shared arrays one cycle later
        // too. Abort on that edge. The new root maps this region with
        // a megapage, while the outgoing root used 4 KiB translations.
        before_abort = reads;
        d_addr = 'h21004;
        d_req = 1;
        @(negedge clk);
        d_req = 0;
        walk_abort = 1;
        @(negedge clk);
        walk_abort = 0;
        ptbr = 'h3005;
        repeat (10) @(negedge clk);
        if (reads != before_abort)
            $fatal(1, "A data walk started on the PTBR write");
        translate(LOAD, 'h21004, 'h30021004, 1);

        // Change the root and discard a simultaneous data miss. Even
        // the shared TLB must be cold when the probe retries.
        before_abort = reads;
        d_req = 1;
        d_addr = 'h00403000;
        tlb_flush = 1;
        @(negedge clk);
        tlb_flush = 0;
        d_req = 0;
        ptbr = 'h1006;
        repeat (10) @(negedge clk);
        if (reads != before_abort)
            $fatal(1, "A discarded data miss started a walk after invalidation");
        translate(STORE, 'h00403000, 'ha0004000, 2);
        $display("TLB collisions, retained translations, ASIDs and invalidation matched (%0d entries)", TLB_ENTRIES);
        $finish;
    end
endmodule
