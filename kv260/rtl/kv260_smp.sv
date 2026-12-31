// Private, physically tagged L1s for the KV260 C33 cluster. There is
// exactly one ordering point for misses and writes (including ARM DMA).
// Writes go through to L2 and update every resident copy. The broadcast
// line is looked up through the second tag port in the clock after the
// admission of the store, and the lines are updated in the clock after
// that. A lookup of the slot in either clock is repeated, so the result
// doesn't depend on the block RAM read-during-write mode of the device.
module kv260_smp_cache #(
    parameter integer B = 13
) (
    input wire         clk,
    // active is high in the clock after a lookup, when the hit is valid.
    input wire         active,
    input wire [27:0]  lookup,
    output wire        hit,
    output reg         collision,
    output reg [127:0] data,
    input wire         fill,
    input wire [27:0]  fill_line,
    input wire [127:0] fill_data,
    input wire         check,
    input wire [27:0]  check_line,
    input wire [15:0]  lanes,
    input wire [127:0] update_data
);
    localparam integer TAG = 28-B;
    // An empty slot holds the tag of the top of the address space, which
    // is never cached memory, so a slot is without a valid bit.
    (* ram_style = "block" *) reg [TAG-1:0] tags [0:(1<<B)-1];
    // The lines are in UltraRAM.
    (* ram_style = "ultra" *) reg [127:0] lines [0:(1<<B)-1];
    initial
        for (integer j = 0; j < (1<<B); j = j+1)
            tags[j] = {TAG{1'b1}};

    reg [TAG-1:0] tag_q, check_q, wanted;
    reg [27:0] store_line;
    reg store = 0;
    wire update = store && check_q == store_line[27:B];
    wire [B-1:0] index = fill ? fill_line[B-1:0] : store_line[B-1:0];
    wire [B-1:0] tag_index = fill ? fill_line[B-1:0] : check_line[B-1:0];
    wire [127:0] write_data = fill ? fill_data : update_data;
    // The hit is on the path from the tag RAM to the stall of the core.
    // Compare the tag three bits to a lookup table, with the validity of
    // the lookup in a table of the same level, and combine them in one more.
    localparam integer G = (TAG + 2) / 3;
    wire [3*G-1:0] differ = (3*G)'(tag_q ^ wanted);
    (* keep = "true" *) wire [G-1:0] same;
    (* keep = "true" *) wire live = active && !collision;
    for (genvar g = 0; g < G; g = g+1) begin : group
        if (g == G-1 && 3*G != TAG)
            assign same[g] = differ[3*g +: 3] == 0 && active && !collision;
        else
            assign same[g] = differ[3*g +: 3] == 0;
    end
    assign hit = 3*G != TAG ? &same : &same && live;

    always @(posedge clk) begin
        wanted <= lookup[27:B];
        tag_q <= tags[lookup[B-1:0]];
        data <= lines[lookup[B-1:0]];
        // A lookup of a slot under a broadcast check is repeated too:
        // the update follows in the next clock.
        collision <= ((fill || update) && index == lookup[B-1:0]) ||
                     (check && !fill && check_line[B-1:0] == lookup[B-1:0]);
        store <= check;
        store_line <= check_line;
        if (fill)
            tags[tag_index] <= fill_line[27:B];
        else if (check)
            check_q <= tags[tag_index];
        for (integer b = 0; b < 16; b = b+1)
            if (fill || (update && lanes[b]))
                lines[index][8*b+:8] <= write_data[8*b+:8];
    end
`ifdef VERILATOR
    always @(posedge clk)
        if (fill && (store || check))
            $fatal(1, "L1 fill overlapped a broadcast");
`endif
endmodule

// Word registers at physical 0x00c00100. CPU0 keeps the ordinary ITC
// and timer. Every CPU also has a software interrupt and a one-shot
// microsecond timer. Software acknowledges each source explicitly.
module kv260_smp_control #(
    parameter integer N = 4,
    parameter integer CLOCK_HZ = 160000000
) (
    input wire clk, reset,
    input wire write,
    input wire [7:0] addr,
    input wire [31:0] wdata,
    output reg [31:0] rdata,
    output reg [N-1:0] enabled,
    output wire [N-1:0] ipi,
    output reg [N-1:0] timer
);
    localparam integer DIV = CLOCK_HZ / 1000000;
    reg [$clog2(DIV)-1:0] divider;
    wire tick = divider == $clog2(DIV)'(DIV-1);
    always @(posedge clk)
        divider <= reset || tick ? 0 : divider + 1'b1;

    reg [31:0] entry [0:N-1], pending [0:N-1], count [0:N-1];
    for (genvar cpu = 0; cpu < N; cpu = cpu+1) begin : local_irq
        wire sel = write && addr[3:2] == cpu;
        assign ipi[cpu] = |pending[cpu];
        always @(posedge clk) begin
            enabled[cpu] <= cpu == 0 || (!reset && |entry[cpu]);
            if (reset) begin
                entry[cpu] <= 0;
                pending[cpu] <= 0;
                count[cpu] <= 0;
                timer[cpu] <= 0;
            end else begin
                if (sel && addr[7:4] == 1)
                    entry[cpu] <= wdata;
                if (sel && addr[7:4] == 2)
                    pending[cpu] <= pending[cpu] | wdata;
                if (sel && addr[7:4] == 3)
                    pending[cpu] <= pending[cpu] & ~wdata;
                if (sel && addr[7:4] == 4) begin
                    count[cpu] <= wdata;
                    timer[cpu] <= 0;
                end else if (tick && |count[cpu]) begin
                    count[cpu] <= count[cpu] - 1'b1;
                    timer[cpu] <= count[cpu] == 1;
                end
            end
        end
    end
    always @* begin
        rdata = addr == 0 ? 32'h534d5000 | N : 0;
        for (integer i = 0; i < N; i = i+1)
            if (addr[3:2] == 2'(i))
                case (addr[7:4])
                    1: rdata = entry[i];
                    2: rdata = pending[i];
                    4: rdata = count[i];
                    default: ;
                endcase
    end
endmodule

// A load hit returns locally in one clock, even on a cycle with N
// simultaneous loads and N instruction fetches. Instruction misses fill
// in the background (fetch retries). A data miss remains outstanding
// until the reply.
//
// One CPU store a clock enters the store queue. That admission is the
// ordering point: every resident private copy is updated and the
// reservations of the other CPUs are broken. The queue drains to the
// shared port between reads. A read of a RAM line is issued ahead of the
// queued stores. The bytes of queued stores to the same line are laid
// over the line from memory, so the line holds every store admitted
// before the read was issued. A store admitted while a read is
// outstanding can't reach the line in flight, so a fill of the same line
// is dropped and the fetch or a later load misses again. I/O reads and
// the ARM window are held until the queue is empty. A load or fetch is
// completed from the fill register, and the line is installed in the
// first clock without a broadcast check or update, so the broadcast and
// the fill never share a RAM port.
module kv260_smp #(
    // CPUs, log2 of the lines of each private cache, and log2 of the
    // depth of the store queue. The tests use smaller ones.
    parameter integer N = 4,
    parameter integer IB = 13,
    parameter integer DB = 13,
    parameter integer QB = 4
) (
    input wire clk, reset,
    input wire [N-1:0] enabled,
    input wire [N-1:0] ci_req, ci_ext,
    input wire [N-1:0][31:0] ci_addr,
    output wire [N-1:0] ci_ready,
    output wire [N-1:0][15:0] ci_data, ci_upper,
    input wire [N-1:0] cd_req, cd_ext, cd_write, cd_copy, store_hint, store_soon,
    input wire [N-1:0][31:0] cd_addr, cd_wdata,
    input wire [N-1:0][1:0] cd_size,
    // A store of eight bytes to cached memory, with the high word in
    // cd_upper. It enters the queue in one clock.
    input wire [N-1:0] cd_double,
    input wire [N-1:0][31:0] cd_upper,
    // A store of vector lanes: a line of data and the bytes to write.
    // cd_line_in holds the requested bytes of the last read of size 3
    // starting at lane zero.
    input wire [N-1:0] cd_vector,
    input wire [N-1:0][127:0] cd_line_out,
    input wire [N-1:0][3:0] cd_line_offset,
    input wire [N-1:0][15:0] cd_lanes,
    output wire [N-1:0][127:0] cd_line_in,
    output wire [N-1:0] cd_busy, cd_ready,
    output wire [N-1:0][31:0] cd_data,

    output wire i_req,
    output wire [31:0] i_addr,
    input wire i_ready,
    input wire [15:0] i_data, i_upper,
    // d_behind is high with a store issued behind the outstanding read.
    output wire d_req, d_write, d_copy, d_behind,
    // The line of the read that the cluster issues next, from registers.
    output wire [27:0] d_read_line,
    output wire [31:0] d_addr, d_wdata,
    output wire [1:0] d_size,
    output wire [127:0] copy_data,
    output wire [15:0] copy_lanes,
    // d_io_ready is high with the reply to a load outside cached memory.
    input wire d_busy, d_ready, d_io_ready,
    input wire [31:0] d_data,
    input wire [127:0] result,

    // Stores from the ARM window. dma_store is high in a clock in which
    // a window store is possible, check in the clock of the store.
    input wire dma_store, check,
    input wire [27:0] check_line,
    // High while a forwarded access waits in the slot of the bridge.
    input wire io_slot,
    input wire [15:0] lanes,
    input wire [127:0] update_data,
    // The line at the head of the queue, valid with a store request.
    output wire [127:0] head_data,
    output wire [15:0] head_lanes,
    output wire settling, drained,
    output reg [N-1:0] snoop,
    output reg [27:0] snoop_line
);
    localparam integer C = $clog2(N);
    localparam integer DEPTH = 1 << QB;
    // Local code is read through a registered address, which keeps the
    // fetch address of every core away from the shared RAM. The word is
    // held in a register of the requesting CPU until the fetch is
    // repeated. Linux runs from local code only in the boot stub.
    reg [C-1:0] l_ptr, l_cpu, l_pick;
    reg l_sent;
    reg [31:1] l_pc;
    wire [N-1:0] lneed;
    wire [N-1:0][31:0] lpc;
    always @* begin
        l_pick = l_ptr;
        for (integer k = N-1; k >= 0; k = k-1)
            if (lneed[l_ptr + C'(k)])
                l_pick = l_ptr + C'(k);
    end
    assign i_req = lneed[l_pick];
    assign i_addr = lpc[l_pick];
    always @(posedge clk) begin
        l_sent <= !reset && i_req;
        l_cpu <= l_pick;
        l_pc <= i_addr[31:1];
        l_ptr <= reset ? 0 : i_req ? l_pick + 1'b1 : l_ptr;
    end

    reg [N-1:0] imiss, load, external;
    // A queued read of the line after an instruction miss. miss_addr
    // holds the address of that line while imiss is clear.
    reg [N-1:0] ahead;
    // A queued read of the data line after two misses in a row, and
    // the line of that read.
    reg [N-1:0] d_ahead;
    reg [N-1:0][27:0] d_next;
    reg [N-1:0][31:0] miss_addr, load_addr;
    reg [N-1:0][1:0] load_size;
    reg [N-1:0][127:0] saved;
    wire [N-1:0] data_miss, load_open, admit, fetch_want;

    // ------------------------------------------------------------------
    // Store admission
    // ------------------------------------------------------------------
    // The grant is registered and moves to the next CPU with a store
    // every clock. The grant stays with a lone storing CPU.
    reg [C-1:0] turn, turn_next;
    reg full, s_valid, s_copy, s_double, s_ext, s_vector;
    reg [127:0] s_line_out;
    reg [15:0] s_vlanes;
    reg [C-1:0] s_cpu;
    reg [31:0] s_addr, s_wdata, s_upper;
    reg [1:0] s_size;
    // The tags are checked for a broadcast in the clock after the
    // admission and the lines are updated in the clock after that, both
    // from registers. A line from memory stays in the fill register until
    // a clock without either. Admission pauses only while a line in the
    // fill register is held off.
    reg pending, landed, bq_valid, b2_valid;
    reg [15:0] b2_lanes;
    reg [127:0] b2_data;
    wire install;
    assign settling = pending;
    // An I/O store is the last entry of the queue until it has left the
    // slot of the bridge, and an I/O load is issued to an empty queue
    // that stays empty until the reply. The queue is then empty whenever
    // a forwarded access waits for the ARM, so the window is granted
    // while the ARM holds the mailbox.
    reg io_block;
    // A held CPU store is admitted between the beats of a window burst:
    // go is high for a clock in which the window stays off the port, up
    // to four times before the queue drains for the next beat.
    reg go;
    reg [2:0] slots;
    wire can_admit = !full && (!dma_store || go) && (!pending || install) && !io_block && !(s_valid && !s_ext);
    wire enq = |admit;
    // The grant moves to the next CPU with a store. Without one, it
    // moves ahead to a CPU with a store in decode, unless the CPU with
    // the grant has a store held or another store in decode.
    always @* begin
        turn_next = turn;
        if (!(store_hint[turn] && cd_busy[turn]) && !store_soon[turn])
            for (integer k = N-1; k > 0; k = k-1)
                if (store_soon[turn + C'(k)])
                    turn_next = turn + C'(k);
        for (integer k = N-1; k > 0; k = k-1)
            if (store_hint[turn + C'(k)])
                turn_next = turn + C'(k);
    end
    wire [15:0] s_bytes = s_double ? 16'hff : s_size == 0 ? 16'h1 : s_size == 1 ? 16'h3 : 16'hf;
    wire [15:0] s_lanes = s_vector ? s_vlanes : s_size == 3 ? 16'hffff : s_bytes << s_addr[3:0];
    // Rotate the word, so the high bytes of a store at any address are
    // in the lanes of the next word. A store of eight bytes is aligned.
    wire [31:0] s_rotated = 32'({s_wdata, s_wdata} >> {-s_addr[1:0], 3'b0});
    // s_upper repeats s_wdata except for a store of eight bytes.
    wire [31:0] s_rotated_upper = 32'({s_upper, s_upper} >> {-s_addr[1:0], 3'b0});
    wire [127:0] s_data = s_vector ? s_line_out : s_copy ? saved[s_cpu] : {2{s_rotated_upper, s_rotated}};
    wire b_check = enq || check;
    wire [31:0] turn_addr = cd_addr[turn];
    // One CPU per clock can store. Rotate its register after the grant
    // mux, before the queue and the broadcast both use the line.
    wire [127:0] turn_data = cd_line_out[turn];
    wire [3:0] turn_shift = -cd_line_offset[turn];
    wire [27:0] b_line = dma_store && !go ? check_line : turn_addr[31:4];
    wire [15:0] b_lanes = s_valid ? s_lanes : lanes;
    wire [127:0] b_data = s_valid ? s_data : update_data;

    // A queue entry holds a line and byte lanes. A RAM store is merged
    // into the open entry of the same line, so a run of pushes or a byte
    // loop goes to memory as one line store. An I/O store is given a
    // separate entry. The head is closed once it is presented to the
    // port. A closed entry is never reopened, so a line has one open
    // entry at most.
    reg [QB-1:0] q_wr, q_rd;
    reg [QB:0] q_count;
    reg [DEPTH-1:0] q_live, q_io, q_closed;
    reg [27:0] q_line [0:DEPTH-1];
    reg [3:0] q_low [0:DEPTH-1];
    reg [1:0] q_size [0:DEPTH-1];
    reg [15:0] q_lanes [0:DEPTH-1];
    reg [127:0] q_data [0:DEPTH-1];
    reg [3:0] quiet;
    wire q_empty = q_count == 0;
    wire empty = q_empty && !s_valid;
    assign drained = empty && !go;
    wire window_clock = dma_store && empty && !go;
    always @(posedge clk) begin
        if (reset || !dma_store || window_clock)
            slots <= 3'd4;
        else if (enq)
            slots <= slots - 1'b1;
        go <= !reset && dma_store && |(store_hint & cd_busy & ~load_open) && !io_block &&
              (window_clock || slots != 3'(enq));
    end
    wire [27:0] s_line = s_addr[31:4];
    wire [127:0] s_entry = s_ext ? s_data : {4{s_wdata}};
    reg [DEPTH-1:0] s_same, s_join;
    always @* for (integer k = 0; k < DEPTH; k = k+1) begin
        s_same[k] = q_live[k] && !q_io[k] && !q_closed[k] && s_ext && q_line[k] == s_line;
        s_join[k] = s_same[k] && !(d_write && q_rd == QB'(k));
    end
    wire joined = |s_join;
    wire push = s_valid && !joined;
    wire [31:0] h_addr = {q_line[q_rd], q_low[q_rd]};
    wire [1:0] h_size = q_size[q_rd];
    wire [127:0] h_data = q_data[q_rd];
    wire pop = d_req && !d_busy && d_write;
    reg [127:0] drain_data;
    reg [15:0] drain_lanes;
    for (genvar k = 0; k < DEPTH; k = k+1) begin : entry
        wire fresh = push && q_wr == k;
        wire gather = s_valid && s_join[k];
        always @(posedge clk) begin
            if (fresh) begin
                q_line[k] <= s_line;
                q_low[k] <= s_addr[3:0];
                q_size[k] <= s_size;
                q_lanes[k] <= s_lanes;
            end else if (gather)
                q_lanes[k] <= q_lanes[k] | s_lanes;
            for (integer b = 0; b < 16; b = b+1)
                if (fresh || (gather && s_lanes[b]))
                    q_data[k][8*b+:8] <= s_entry[8*b+:8];
            if (reset)
                q_live[k] <= 0;
            else if (fresh) begin
                q_live[k] <= 1;
                q_io[k] <= !s_ext;
                q_closed[k] <= 0;
            end else begin
                if (pop && q_rd == k)
                    q_live[k] <= 0;
                if (s_valid && s_same[k] && !s_join[k])
                    q_closed[k] <= 1;
            end
        end
    end
    always @(posedge clk) begin
        turn <= reset ? 0 : turn_next;
        s_valid <= enq && !reset;
        s_cpu <= turn;
        s_addr <= cd_addr[turn];
        s_wdata <= cd_wdata[turn];
        s_size <= cd_size[turn];
        s_double <= cd_double[turn];
        s_upper <= cd_double[turn] ? cd_upper[turn] : cd_wdata[turn];
        s_copy <= cd_copy[turn] && cd_size[turn] == 3;
        s_ext <= cd_ext[turn];
        s_vector <= cd_vector[turn];
        s_line_out <= 128'({turn_data, turn_data} >> {turn_shift, 3'b0});
        s_vlanes <= cd_lanes[turn];
        snoop <= reset ? 0 : enq ? ~(N'(1) << turn) : {N{check}};
        snoop_line <= b_line;
        bq_valid <= !reset && b_check;
        b2_valid <= !reset && bq_valid;
        b2_lanes <= b_lanes;
        b2_data <= b_data;
        if (pop) begin
            drain_data <= h_data;
            drain_lanes <= q_lanes[q_rd];
        end
        quiet <= reset || enq || q_empty ? 0 : quiet + 4'(!(&quiet));
        io_block <= !reset && ((s_valid && !s_ext) || |(q_live & q_io) || io_slot ||
                               |(load & ~external));
        if (reset) begin
            q_wr <= 0;
            q_rd <= 0;
            q_count <= 0;
            full <= 0;
        end else begin
            q_wr <= q_wr + QB'(push);
            q_rd <= q_rd + QB'(pop);
            q_count <= q_count + (QB+1)'(push) - (QB+1)'(pop);
            // Leave room for the store in the stage and one admitted now.
            full <= q_count + (QB+1)'(s_valid) >= (QB+1)'(DEPTH - 2);
        end
    end

    // ------------------------------------------------------------------
    // Shared port: queued stores first, then one read at a time
    // ------------------------------------------------------------------
    reg active, poison, f_poison, f_fetch, o_ahead, f_ahead;
    reg [C:0] sel, next, granted;
    reg [C-1:0] f_cpu;
    reg [27:0] rd_line, f_line;
    reg [127:0] f_data;
    wire [C-1:0] cpu = sel[C:1];
    wire fetch = sel[0];
    // A store is complete once the port takes it. Only a read is
    // outstanding on the port.
    wire filling = active;
    // The selection follows the misses found in this clock, so a miss
    // is issued on a free port in the clock after the lookup.
    wire [2*N-1:0] soon, spare;
    reg [N-1:0] dwant;
    // A read ahead is selected only in a clock without a miss.
    always @* begin
        next = sel;
        for (integer k = 2*N; k > 0; k = k-1)
            if (spare[sel + (C+1)'(k)] && !(filling && granted == sel + (C+1)'(k)))
                next = sel + (C+1)'(k);
        for (integer k = 2*N; k > 0; k = k-1)
            if (soon[sel + (C+1)'(k)] && !(filling && granted == sel + (C+1)'(k)))
                next = sel + (C+1)'(k);
    end
    // A read of a line is issued ahead of the stores to that line in the
    // queue and the stage. The bytes of those stores are laid over the
    // line from memory, the newest last. A line has an entry at the head
    // of the queue, an open one behind the head, or both. An I/O load is
    // held until the queue is empty.
    wire spec = !fetch && !dwant[cpu] && d_ahead[cpu];
    wire [31:0] read_addr = fetch ? miss_addr[cpu] : spec ? {d_next[cpu], 4'b0} : load_addr[cpu];
    wire [27:0] read_line = read_addr[31:4];
    reg [DEPTH-1:0] q_same;
    reg [15:0] behind_lanes, over_lanes;
    reg [127:0] behind_data, over_data;
    always @* begin
        behind_lanes = 0;
        behind_data = 0;
        for (integer k = 0; k < DEPTH; k = k+1) begin
            q_same[k] = q_live[k] && !q_io[k] && q_line[k] == read_line;
            if (q_same[k] && q_rd != QB'(k)) begin
                behind_lanes = behind_lanes | q_lanes[k];
                behind_data = behind_data | q_data[k];
            end
        end
    end
    wire staged = s_valid && s_ext && s_addr[31:4] == read_line;
    wire read_clear = fetch || spec || external[cpu] || (empty && io_block);
    wire read_want = enabled[cpu] && (fetch ? fetch_want[cpu] : dwant[cpu] || d_ahead[cpu]);
    // The next read is issued once the fill register is free.
    wire read_req = read_clear && read_want && (!pending || install);
    // Stores stay in the queue so that neighbours are merged. The queue
    // drains for an I/O load or the window, which read memory behind the
    // queue, for an I/O store, when half full or once admissions pause.
    // From three quarters full the drain goes ahead of reads.
    wire flush = dma_store || q_io[q_rd] || (read_want && !fetch && !spec && !external[cpu]) || &quiet;
    // So do the window, an I/O store and a drain that reads have held
    // off for fifteen clocks.
    wire half = q_count[QB:QB-1] != 0;
    wire most = q_count[QB] || &q_count[QB-1:QB-2];
    wire drain = !q_empty && (flush || half);
    reg [3:0] stale;
    always @(posedge clk)
        stale <= reset || !drain || pop ? 0 : stale + 4'(!(&stale));
    // A RAM store is issued behind an outstanding read as well. The
    // bytes of that store were laid over the read at the issue of the
    // read, and memory serves the two in order.
    assign d_behind = filling;
    assign d_read_line = read_line;
    assign d_write = drain && (filling || !read_req || most || dma_store || q_io[q_rd] || &stale);
    assign d_req = !reset && (filling ? drain && !q_io[q_rd] : d_write || read_req);
    assign d_addr = d_write ? h_addr : read_addr;
    assign d_size = d_write ? h_size : fetch || spec ? 2'd2 : load_size[cpu];
    assign d_wdata = h_data[31:0];
    assign d_copy = h_size == 3;
    assign head_data = h_data;
    assign head_lanes = q_lanes[q_rd];
    assign copy_data = drain_data;
    assign copy_lanes = drain_lanes;
    wire issue = d_req && !d_busy;
    wire reply = filling && d_ready;
    wire reply_fill = reply && (granted[0] || o_ahead || external[granted[C:1]]);
    assign install = pending && !bq_valid && !b2_valid && !f_poison;
    wire hit_rd = s_valid && s_addr[31:4] == rd_line;
    wire hit_f = s_valid && s_addr[31:4] == f_line;

    always @(posedge clk) begin
        landed <= !reset && reply_fill;
        pending <= !reset && (reply_fill || (pending && !install && !f_poison));
        if (reply) begin
            f_fetch <= granted[0];
            f_ahead <= o_ahead;
            f_cpu <= granted[C:1];
            f_line <= rd_line;
            for (integer b = 0; b < 16; b = b+1)
                f_data[8*b+:8] <= over_lanes[b] ? over_data[8*b+:8] : result[8*b+:8];
            f_poison <= poison || hit_rd;
        end else if (pending && hit_f)
            f_poison <= 1;
        if (issue && !d_write) begin
            rd_line <= d_addr[31:4];
            o_ahead <= spec;
            poison <= 0;
            over_lanes <= (q_same[q_rd] ? q_lanes[q_rd] : 16'b0) | behind_lanes |
                          (staged ? s_lanes : 16'b0);
            for (integer b = 0; b < 16; b = b+1)
                over_data[8*b+:8] <= staged && s_lanes[b] ? s_entry[8*b+:8] :
                                     behind_lanes[b] ? behind_data[8*b+:8] : h_data[8*b+:8];
        end else if (filling && hit_rd)
            poison <= 1;
        if (reset) begin
            sel <= 0;
            active <= 0;
        end else if (issue && !d_write) begin
            active <= 1;
            granted <= sel;
        end else if (!active || d_ready) begin
            active <= 0;
            sel <= next;
        end
    end

`ifdef VERILATOR
    // Simulation counters and a line trace for cache studies.
    reg [63:0] stats [0:25] /* verilator public_flat_rd */;
    wire [N-1:0] stat_pair_i, stat_pair_d;
    wire [N-1:0] stat_collide;
    wire [N-1:0] trace_i /* verilator public_flat_rd */;
    wire [N-1:0] trace_d /* verilator public_flat_rd */;
    wire [N-1:0][27:0] trace_i_line /* verilator public_flat_rd */;
    wire [N-1:0][27:0] trace_d_line /* verilator public_flat_rd */;
    wire trace_store /* verilator public_flat_rd */ = enq;
    wire [29:0] trace_store_line /* verilator public_flat_rd */ = {2'(turn), turn_addr[31:4]};
    wire [N-1:0] stat_store_wait = store_hint & cd_busy;
    wire [N-1:0] stat_d_wait;
    initial for (integer k = 0; k < 26; k = k+1) stats[k] = 0;
    reg [5:0] stat_age = 0;
    always @(posedge clk) if (!reset) begin
        if (issue && !d_write && $countones(q_same & ~(DEPTH'(1) << q_rd)) > 1)
            $fatal(1, "two gathering entries for one line");
        stats[0] <= stats[0] + 64'(enq);
        stats[1] <= stats[1] + 64'($countones(stat_store_wait));
        stats[2] <= stats[2] + (!can_admit ? 64'($countones(stat_store_wait)) : 0);
        stats[3] <= stats[3] + (can_admit ? 64'($countones(stat_store_wait)) : 0);
        stats[4] <= stats[4] + 64'(reply && granted[0]);
        stats[5] <= stats[5] + 64'(reply && !granted[0]);
        stats[6] <= stats[6] + 64'(filling && granted[0]);
        stats[7] <= stats[7] + 64'(filling && !granted[0]);
        stats[8] <= stats[8] + 64'($countones(imiss));
        stats[9] <= stats[9] + 64'($countones(stat_d_wait));
        stats[10] <= stats[10] + 64'($countones(stat_collide));
        // Store waits by cause: a full queue, a line held in the fill
        // register, a load of the same CPU, an admission from another
        // CPU. Then clocks with a store on the port, clocks with a
        // refused port request and clocks with a full queue.
        stats[11] <= stats[11] + (!can_admit && full ? 64'($countones(stat_store_wait)) : 0);
        stats[12] <= stats[12] + (!can_admit && !full && pending && !install ?
                                  64'($countones(stat_store_wait)) : 0);
        stats[13] <= stats[13] + (can_admit ? 64'($countones(stat_store_wait & load_open)) : 0);
        stats[14] <= stats[14] + (can_admit && enq ? 64'($countones(stat_store_wait & ~load_open)) : 0);
        stats[15] <= stats[15] + 64'(issue && d_write);
        stats[16] <= stats[16] + 64'(d_req && d_busy);
        stats[17] <= stats[17] + (!can_admit && dma_store ? 64'($countones(stat_store_wait)) : 0);
        stats[18] <= stats[18] + (!can_admit && !dma_store && (io_block || (s_valid && !s_ext)) ?
                                  64'($countones(stat_store_wait)) : 0);
        stats[19] <= stats[19] + 64'(dma_store);
        // Fills with the other half of the 32-byte block resident.
        stats[20] <= stats[20] + 64'($countones(stat_pair_i));
        stats[21] <= stats[21] + 64'($countones(stat_pair_d));
        // Reads for a load, and those with a store to the line in the queue.
        stats[22] <= stats[22] + 64'(issue && !d_write && !fetch && !spec);
        stats[23] <= stats[23] + 64'(issue && !d_write && !fetch && !spec &&
                                     (q_same[q_rd] || |behind_lanes || staged));
        // Misses that wait behind a read outstanding for four clocks or
        // more, and the clocks of such a read.
        stat_age <= !filling ? 0 : stat_age + 6'(!(&stat_age));
        stats[24] <= stats[24] + (filling && stat_age >= 4 ?
                                  64'($countones(soon & ~((2*N)'(1) << granted))) : 0);
        stats[25] <= stats[25] + 64'(filling && stat_age >= 4);
        if (push && q_count == (QB+1)'(DEPTH))
            $fatal(1, "store queue overflow");
        if (enq && check)
            $fatal(1, "CPU and window stores on one clock");
        if (reply_fill && pending && !install)
            $fatal(1, "a line from memory replaced one waiting for its installation");
    end
`endif
    for (genvar p = 0; p < N; p = p+1) begin : ports
        wire i_fill = install && f_fetch && f_cpu == p;
        wire d_fill = install && !f_fetch && f_cpu == p;
        wire i_hit, i_collision, d_hit, d_collision;
`ifdef VERILATOR
        wire [27:0] f_pair = f_line ^ 28'd1;
        assign stat_pair_i[p] = i_fill && icache.tags[f_pair[IB-1:0]] == f_pair[27:IB];
        assign stat_pair_d[p] = d_fill && dcache.tags[f_pair[DB-1:0]] == f_pair[27:DB];
`endif
        wire [127:0] i_line, d_line;
        reg lookup_i;
        reg [31:0] pc;
        reg lookup_d, merge, deferred;
        reg [1:0] replayed;
        reg [3:0] offset;
        // A lookup that read a slot on the clock of a write to that slot
        // is repeated, three times in a row at most. After that the line
        // is read from memory.
        wire replay = lookup_d && d_collision && !(&replayed);
        // A load is always taken. The lookup for a load taken while a
        // data fill is in the fill register follows the installation.
        wire d_settling = settling && !f_fetch && f_cpu == p;
        wire relook = replay || (deferred && !d_settling);
        kv260_smp_cache #(.B(IB)) icache (
            .clk(clk), .active(lookup_i), .lookup(ci_addr[p][31:4]), .hit(i_hit), .collision(i_collision), .data(i_line),
            .fill(i_fill), .fill_line(f_line), .fill_data(f_data),
            .check(bq_valid), .check_line(snoop_line), .lanes(b2_lanes), .update_data(b2_data)
        );
        kv260_smp_cache #(.B(DB)) dcache (
            .clk(clk), .active(lookup_d), .lookup(relook ? load_addr[p][31:4] : cd_addr[p][31:4]),
            .hit(d_hit), .collision(d_collision), .data(d_line),
            .fill(d_fill), .fill_line(f_line), .fill_data(f_data),
            .check(bq_valid), .check_line(snoop_line), .lanes(b2_lanes), .update_data(b2_data)
        );

        // The fill register also supplies the fetch of that line
        // directly, in the two clocks before a cache hit is possible.
        reg fwd;
        wire i_fwd = fwd && !f_poison;
        always @(posedge clk)
            fwd <= !reset && ci_req[p] && ci_ext[p] &&
                   ((reply && granted == {C'(p), 1'b1} && ci_addr[p][31:4] == rd_line) ||
                    (pending && f_fetch && f_cpu == p && ci_addr[p][31:4] == f_line));
        wire [31:0] word = i_fwd ? f_data[32*pc[3:2]+:32] : i_line[32*pc[3:2]+:32];
        // A held local word completes a fetch of the same address and is
        // used once. A fetch of any other address discards the word.
        reg lreq, lw_valid;
        reg [31:1] lw_addr;
        reg [15:0] lw_data, lw_upper;
        wire l_hit = lw_valid && lw_addr == pc[31:1];
        assign lneed[p] = lreq && !lw_valid;
        assign lpc[p] = pc;
        always @(posedge clk) begin
            lreq <= !reset && ci_req[p] && !ci_ext[p] && enabled[p];
            if (reset || lreq)
                lw_valid <= 0;
            if (l_sent && i_ready && l_cpu == p) begin
                lw_valid <= 1;
                lw_addr <= l_pc;
                lw_data <= i_data;
                lw_upper <= i_upper;
            end
        end
        // The replies from registers form one signal beside the tag comparison.
        (* keep = "true" *) wire i_other = lookup_i ? i_fwd : lreq && l_hit;
        assign ci_ready[p] = i_hit || i_other;
        assign ci_data[p] = lookup_i ? (pc[1] ? word[31:16] : word[15:0]) : lw_data;
        assign ci_upper[p] = lookup_i ? word[31:16] : lw_upper;
        wire i_settling = settling && f_fetch && f_cpu == p;
        assign fetch_want[p] = (imiss[p] || ahead[p]) && !i_settling;
        wire i_missed = lookup_i && !i_hit && !i_collision && !i_fwd;
        assign soon[2*p+1] = (imiss[p] || i_missed) && !i_fill;
        assign spare[2*p+1] = ahead[p] && !imiss[p] && !i_fill;
        assign spare[2*p] = d_ahead[p];
        // Code runs on into the next line. Once a missed line arrives,
        // the line after it in the same page is read ahead, and a fetch
        // from a line read ahead queues the one after that.
        reg [27:0] run;
        reg running;
        wire [27:0] miss_line = miss_addr[p][31:4];
        wire sent_ahead = issue && !d_write && sel == {C'(p), 1'b1} && !imiss[p];
        always @(posedge clk) begin
            pc <= ci_addr[p];
            lookup_i <= ci_req[p] && ci_ext[p] && !reset && enabled[p];
            if (reset || !enabled[p]) begin
                imiss[p] <= 0;
                ahead[p] <= 0;
                running <= 0;
            end else if (i_fill) begin
                // A pending miss stays queued when a line read ahead arrives.
                if (imiss[p] && f_line == miss_line) begin
                    imiss[p] <= 0;
                    miss_addr[p] <= {miss_line + 28'd1, 4'b0};
                    ahead[p] <= miss_line[7:0] != 8'hff;
                end
            // A retry concurrent with its own fill isn't a new miss.
            // Requeuing that line can starve the preceding line forever
            // when two CPUs fetch across line boundaries in lockstep.
            end else if (!imiss[p] && i_missed) begin
                imiss[p] <= 1;
                miss_addr[p] <= pc;
                ahead[p] <= 0;
            end else if (sent_ahead) begin
                ahead[p] <= 0;
                run <= miss_line;
                running <= 1;
            end else if (!imiss[p] && !ahead[p] && running && lookup_i && pc[31:4] == run) begin
                miss_addr[p] <= {run + 28'd1, 4'b0};
                ahead[p] <= run[7:0] != 8'hff;
                running <= 0;
            end
        end

        assign cd_line_in[p] = saved[p];
        wire hit = d_hit;
        // A load from memory is completed from the fill register, an I/O
        // load by the reply. A line read ahead completes a load that is
        // pending for that line, unless a store to the line was admitted
        // after the read was issued: that store can precede the load.
        reg match;
        wire arrived = landed && !f_fetch && f_cpu == p && (!f_ahead || match);
        wire done = arrived || (filling && d_io_ready && granted == {C'(p), 1'b0} && !o_ahead && !external[p]);
        // Data runs on into the next line. After misses on two lines in
        // a row the line after them in the same page is read ahead, and
        // a load from a line read ahead queues the one after that.
        reg [27:0] d_last, d_run;
        reg d_running;
        wire d_sent = issue && !d_write && sel == {C'(p), 1'b0} && spec;
        always @(posedge clk) begin
            match <= reply && o_ahead && !poison && !hit_rd && granted == {C'(p), 1'b0} &&
                     load[p] && external[p] && !lookup_d && !deferred &&
                     load_addr[p][31:4] == rd_line;
            if (reset || !enabled[p]) begin
                d_ahead[p] <= 0;
                d_running <= 0;
                d_last <= 0;
            end else if (d_fill && !f_ahead) begin
                d_last <= f_line;
                d_next[p] <= f_line + 28'd1;
                d_ahead[p] <= f_line == d_last + 28'd1 && f_line[7:0] != 8'hff;
            end else if (d_sent) begin
                d_ahead[p] <= 0;
                d_run <= d_next[p];
                d_running <= 1;
            end else if (!d_ahead[p] && d_running && load[p] && external[p] && load_addr[p][31:4] == d_run) begin
                d_last <= d_run;
                d_next[p] <= d_run + 28'd1;
                d_ahead[p] <= d_run[7:0] != 8'hff;
                d_running <= 0;
            end
        end
        wire st_done = s_valid && s_cpu == p;
        wire take = cd_req[p] && !cd_write[p] && (!load[p] || hit || done);
        wire defer = take && cd_ext[p] && (d_settling || (done && external[p]));
        // The shared port can't reply until after a missed lookup.
        // Select the data alongside the tag check to shorten the path
        // from the tag RAM back to the CPU bypass network.
        wire [127:0] line = lookup_d ? d_line : f_data;
        // Rotate both replies by the first address. A narrow vector
        // load within a line is ready immediately. For a split load or
        // copyu, replace only the bytes that wrapped on the first read.
        wire [127:0] rotated = 128'({line, line} >> {offset, 3'b0});
        wire [15:0] save_lanes = merge ? ~(16'hffff >> offset) : 16'hffff;
        wire [31:0] value = 32'(line >> {load_addr[p][3:0],3'b0});
        assign cd_data[p] = external[p] ? value : d_data;
        (* keep = "true" *) wire d_other = done || st_done;
        assign cd_ready[p] = hit || d_other;
        // A store can follow a hit immediately. It stalls only on the
        // grant, a full queue, a fill being installed or the window.
        assign load_open[p] = load[p] && !lookup_d;
        assign cd_busy[p] = cd_write[p] && (turn != p || load_open[p] || !can_admit);
        assign data_miss[p] = load[p] && !hit && !replay && !deferred && !arrived;
        assign admit[p] = cd_req[p] && cd_write[p] && !cd_busy[p] && (!load[p] || hit);
        assign soon[2*p] = data_miss[p] && !done;
        always @(posedge clk)
            dwant[p] <= !reset && enabled[p] && soon[2*p] && !(filling && granted == {C'(p), 1'b0});

        always @(posedge clk) begin
            if (reset || !enabled[p]) begin
                lookup_d <= 0;
                load[p] <= 0;
                replayed <= 0;
                deferred <= 0;
            end else begin
                lookup_d <= (take && cd_ext[p] && !defer) || relook;
                replayed <= replay ? replayed + 1'b1 : 2'b0;
                deferred <= defer || (deferred && d_settling);
                if (take) begin
                    load[p] <= 1;
                    external[p] <= cd_ext[p];
                    load_addr[p] <= cd_addr[p];
                    load_size[p] <= cd_size[p];
                    merge <= cd_copy[p];
                    if (!cd_copy[p])
                        offset <= cd_addr[p][3:0];
                end else if (hit || done)
                    load[p] <= 0;
                if (load[p] && (hit || done) && load_size[p] == 3)
                    for (integer b = 0; b < 16; b = b+1)
                        if (save_lanes[b])
                            saved[p][8*b+:8] <= rotated[8*b+:8];
            end
        end
`ifdef VERILATOR
        assign trace_i[p] = lookup_i;
        assign trace_i_line[p] = pc[31:4];
        assign trace_d[p] = lookup_d;
        assign trace_d_line[p] = load_addr[p][31:4];
        assign stat_d_wait[p] = load[p] && external[p] && !lookup_d;
        assign stat_collide[p] = lookup_d && d_collision;
        always @(posedge clk)
            if (!reset && enabled[p]) begin
                if (hit && done)
                    $fatal(1, "two data replies for CPU %d", p);
                if (st_done && (hit || done))
                    $fatal(1, "store and load replies for CPU %d", p);
                if (done && !load[p])
                    $fatal(1, "unexpected reply for CPU %d", p);
                if (reply && granted == {C'(p), 1'b0} && !o_ahead && !external[p] && !d_io_ready)
                    $fatal(1, "unmarked I/O reply for CPU %d", p);
            end
`endif
    end
endmodule
